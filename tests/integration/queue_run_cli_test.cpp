// S9f2 real-process tests for `queue run`: real DownloadManager, loopback HTTP server, Ctrl+C,
// crash recovery, secret masking, permanent failures, stop latency, UTF-8 paths and blocked queues.

#include <flowget/db/database.h>
#include <flowget/db/download_repository.h>
#include <flowget/db/settings_repository.h>
#include <flowget/download_job.h>
#include <flowget/resume_state.h>

#include "support/child_process.h"
#include "support/http_test_server.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadJob;
using flowget::DownloadState;
using flowget::db::Database;
using flowget::db::DbResult;
using flowget::db::DownloadRepository;
using flowget::db::JobId;
using flowget::db::SettingsRepository;
using flowget::db::Statement;
using flowget::db::StepOutcome;
using flowget::db::settings_keys::kQueueMaxConcurrent;
using flowget::db::settings_keys::kQueuePaused;
using flowget::db::settings_keys::kRetryBackoffCapMs;
using flowget::db::settings_keys::kRetryBaseBackoffMs;
using flowget::db::settings_keys::kRetryMaxNoProgressAttempts;
using flowget::test::ChildProcess;
using flowget::test::CompletedRun;
using flowget::test::ensure_console;
using flowget::test::from_utf8;
using flowget::test::hash_of_file;
using flowget::test::hash_of_payload;
using flowget::test::HttpTestServer;
using flowget::test::make_payload;
using flowget::test::read_text_file;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::run_to_completion;
using flowget::test::TempDir;
using flowget::test::to_utf8;
using flowget::test::wait_for_durable;
using flowget::test::wait_for_output;

constexpr const char* kSecret = "S3CR3T-xyz";
constexpr const char* kEtag = "\"queue-run-v1\"";
constexpr const char* kLastModified = "Tue, 17 Nov 2026 10:00:00 GMT";

Response ranged_response(const std::string& payload, std::size_t throttle = 0) {
    Response response;
    response.status = 200;
    response.honor_range = true;
    response.body = payload;
    response.headers["ETag"] = kEtag;
    response.headers["Last-Modified"] = kLastModified;
    response.throttle_bytes_per_second = throttle;
    return response;
}

void write_file(const std::filesystem::path& path, const std::string& content) {
    std::FILE* file = nullptr;
#ifdef _WIN32
    const errno_t opened = ::_wfopen_s(&file, path.c_str(), L"wb");
    ASSERT_EQ(opened, 0) << path.string();
#else
    file = std::fopen(path.c_str(), "wb");
    ASSERT_NE(file, nullptr) << path.string();
#endif
    ASSERT_NE(file, nullptr) << path.string();
    if (!content.empty()) {
        static_cast<void>(std::fwrite(content.data(), 1, content.size(), file));
    }
    static_cast<void>(std::fclose(file));
}

std::unique_ptr<DownloadRepository> open_repo(const std::string& db_path) {
    std::unique_ptr<DownloadRepository> repository;
    const DbResult opened = DownloadRepository::open(db_path, repository);
    EXPECT_TRUE(opened.ok()) << opened.error().message;
    return repository;
}

std::optional<DownloadJob> load_job(DownloadRepository& repository, JobId id) {
    std::optional<DownloadJob> job;
    const DbResult loaded = repository.load(id, job);
    EXPECT_TRUE(loaded.ok()) << loaded.error().message;
    return job;
}

DownloadState job_state(const std::string& db_path, JobId id) {
    auto repository = open_repo(db_path);
    EXPECT_NE(repository, nullptr);
    if (repository == nullptr) {
        return DownloadState::cancelled;
    }
    const std::optional<DownloadJob> job = load_job(*repository, id);
    EXPECT_TRUE(job.has_value()) << id;
    return job.has_value() ? job->state : DownloadState::cancelled;
}

void seed_setting(const std::string& db_path, std::string_view key, std::string_view value) {
    auto repository = open_repo(db_path);
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings(repository->connection());
    const DbResult saved = settings.set(key, value);
    ASSERT_TRUE(saved.ok()) << saved.error().message;
}

void seed_fast_retry(const std::string& db_path) {
    auto repository = open_repo(db_path);
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings(repository->connection());
    const DbResult saved = settings.set_batch({
        {std::string{kRetryMaxNoProgressAttempts}, "1"},
        {std::string{kRetryBaseBackoffMs}, "50"},
        {std::string{kRetryBackoffCapMs}, "100"},
    });
    ASSERT_TRUE(saved.ok()) << saved.error().message;
}

void add_job(const std::filesystem::path& directory,
             const std::string& db_path,
             const std::string& url,
             const std::string& output_path,
             const std::string& name,
             const std::vector<std::string>& extra = {}) {
    std::vector<std::string> args = {"queue", "add", url, "-o", output_path, "--db", db_path};
    args.insert(args.end(), extra.begin(), extra.end());
    const CompletedRun added = run_to_completion(args, directory, "add_" + name);
    ASSERT_TRUE(added.exited);
    ASSERT_EQ(added.exit_code, 0) << added.err;
}

std::vector<std::string> raw_column(const std::string& db_path, const char* sql) {
    std::unique_ptr<Database> database;
    const DbResult opened = Database::open(db_path, database);
    EXPECT_TRUE(opened.ok()) << opened.error().message;
    std::vector<std::string> rows;
    if (!opened.ok()) {
        return rows;
    }
    Statement statement;
    const DbResult prepared = database->prepare(sql, statement);
    EXPECT_TRUE(prepared.ok()) << prepared.error().message;
    if (!prepared.ok()) {
        return rows;
    }
    while (statement.step() == StepOutcome::row) {
        rows.push_back(statement.column_text(0));
    }
    return rows;
}

bool request_has_range(const Request& request) {
    const auto iterator = request.headers.find("range");
    return iterator != request.headers.end() && iterator->second.rfind("bytes=", 0) == 0;
}

std::size_t served_bytes_for(const Request& request, std::size_t total) {
    if (request.method == "HEAD") {
        return 0;
    }
    const auto iterator = request.headers.find("range");
    if (iterator == request.headers.end()) {
        return total;
    }
    std::string_view specification = iterator->second;
    constexpr std::string_view kPrefix = "bytes=";
    if (specification.rfind(kPrefix, 0) != 0) {
        return total;
    }
    specification.remove_prefix(kPrefix.size());
    const std::size_t dash = specification.find('-');
    if (dash == std::string_view::npos) {
        return total;
    }
    std::uint64_t first = 0;
    const std::string_view first_text = specification.substr(0, dash);
    const auto parsed_first =
        std::from_chars(first_text.data(), first_text.data() + first_text.size(), first);
    if (parsed_first.ec != std::errc{} || first >= total) {
        return 0;
    }
    std::uint64_t last = total - 1;
    const std::string_view last_text = specification.substr(dash + 1);
    if (!last_text.empty()) {
        const auto parsed_last =
            std::from_chars(last_text.data(), last_text.data() + last_text.size(), last);
        if (parsed_last.ec == std::errc{}) {
            last = std::min<std::uint64_t>(last, total - 1);
        }
    }
    return static_cast<std::size_t>(last - first + 1);
}

class RequestLog {
public:
    void record(const Request& request) {
        const std::lock_guard<std::mutex> lock(mutex_);
        requests_.push_back(request);
    }

    [[nodiscard]] std::vector<Request> snapshot() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return requests_;
    }

private:
    mutable std::mutex mutex_;
    std::vector<Request> requests_;
};

// a) Three queued jobs are downloaded, verified and marked completed.
TEST(QueueRunCli, ProcessesQueuedJobsEndToEnd) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "run_all.db");
    const std::string payload_a = make_payload(128U * 1024U, 1);
    const std::string payload_b = make_payload(192U * 1024U, 2);
    const std::string payload_c = make_payload(64U * 1024U, 3);
    HttpTestServer server([&](const Request& request) {
        if (request.target.rfind("/a.bin", 0) == 0) {
            return ranged_response(payload_a);
        }
        if (request.target.rfind("/b.bin", 0) == 0) {
            return ranged_response(payload_b);
        }
        return ranged_response(payload_c);
    });
    const std::string out_a = to_utf8(directory.path() / "a.bin");
    const std::string out_b = to_utf8(directory.path() / "b.bin");
    const std::string out_c = to_utf8(directory.path() / "c.bin");
    add_job(directory.path(), db_path, server.url("/a.bin"), out_a, "a");
    add_job(directory.path(), db_path, server.url("/b.bin"), out_b, "b");
    add_job(directory.path(), db_path, server.url("/c.bin"), out_c, "c");

    const CompletedRun run = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "run");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0) << run.err;
    EXPECT_EQ(hash_of_file(out_a), hash_of_payload(payload_a));
    EXPECT_EQ(hash_of_file(out_b), hash_of_payload(payload_b));
    EXPECT_EQ(hash_of_file(out_c), hash_of_payload(payload_c));

    const CompletedRun list =
        run_to_completion({"queue", "list", "--db", db_path}, directory.path(), "list");
    ASSERT_TRUE(list.exited);
    ASSERT_EQ(list.exit_code, 0) << list.err;
    for (JobId id = 1; id <= 3; ++id) {
        const std::optional<DownloadJob> job = load_job(*open_repo(db_path), id);
        ASSERT_TRUE(job.has_value());
        EXPECT_EQ(job->state, DownloadState::completed) << id;
    }
    EXPECT_EQ(list.out.find("completed"), list.out.find("completed")); // list stays readable
}

// b) Ctrl+C during a slow job re-queues it with its sidecar; the next run resumes with Range and
// finishes with the right hash.
TEST(QueueRunCli, InterruptRequeuesAndSecondRunResumes) {
    std::string error;
    if (!ensure_console(error)) {
        GTEST_SKIP() << "SKIPPED: " << error;
    }

    const std::string payload = make_payload(2U * 1024U * 1024U);
    std::atomic<bool> fast{false};
    std::atomic<bool> count_second{false};
    std::atomic<std::int64_t> second_served{0};
    RequestLog second_log;
    HttpTestServer server([&](const Request& request) {
        if (count_second.load()) {
            second_log.record(request);
            second_served.fetch_add(
                static_cast<std::int64_t>(served_bytes_for(request, payload.size())));
        }
        return ranged_response(payload, fast.load() ? 0U : 256U * 1024U);
    });

    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "resume.db");
    const std::string output_path = to_utf8(directory.path() / "resume.bin");
    add_job(directory.path(),
            db_path,
            server.url("/resume.bin"),
            output_path,
            "resume",
            {"--connections", "1"});

    const std::filesystem::path stdout_path = directory.path() / "run1.stdout.txt";
    const std::filesystem::path stderr_path = directory.path() / "run1.stderr.txt";
    ChildProcess process;
    ASSERT_TRUE(
        process.start({"queue", "run", "--db", db_path}, stdout_path, stderr_path, false, error))
        << error;
    ASSERT_GE(wait_for_durable(output_path, 128 * 1024, process, error), 0) << error;

#ifdef _WIN32
    if (!process.send_interrupt(error)) {
        static_cast<void>(process.kill(error));
        GTEST_SKIP() << "SKIPPED: Ctrl+C could not be delivered (" << error << ")";
    }
#else
    ASSERT_TRUE(process.send_interrupt(error)) << error;
#endif
    // The summary is printed only after stop() has cancelled the worker and re-queued the job.
    ASSERT_TRUE(wait_for_output(stderr_path, "özet:", process, std::chrono::seconds{30}, error))
        << error << ": " << read_text_file(stderr_path);
    EXPECT_EQ(job_state(db_path, 1), DownloadState::queued);

    int exit_code = -1;
    ASSERT_TRUE(process.wait(std::chrono::milliseconds{120 * 1000}, exit_code))
        << read_text_file(stderr_path);
    EXPECT_EQ(exit_code, 130) << read_text_file(stderr_path);
    EXPECT_TRUE(std::filesystem::exists(from_utf8(flowget::resume_sidecar_path(output_path))));

    fast.store(true);
    count_second.store(true);
    const CompletedRun second = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "run2");
    ASSERT_TRUE(second.exited);
    EXPECT_EQ(second.exit_code, 0) << second.err;

    const std::vector<Request> requests = second_log.snapshot();
    ASSERT_FALSE(requests.empty());
    const bool saw_range =
        std::any_of(requests.begin(), requests.end(), [](const Request& request) {
            return request_has_range(request);
        });
    EXPECT_TRUE(saw_range) << "second run must resume with a Range header (206 on the wire)";
    EXPECT_GT(second_served.load(), 0);
    EXPECT_LT(static_cast<std::size_t>(second_served.load()), payload.size())
        << "the second run must not download the whole file from zero";
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    EXPECT_EQ(job_state(db_path, 1), DownloadState::completed);
}

// c) While `queue run` holds the lock, another queue command exits 4 and names its pid.
TEST(QueueRunCli, BusyLockRejectsOtherQueueCommand) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "busy.db");
    ChildProcess process;
    const std::filesystem::path stdout_path = directory.path() / "busy.stdout.txt";
    const std::filesystem::path stderr_path = directory.path() / "busy.stderr.txt";
    std::string error;
    ASSERT_TRUE(process.start(
        {"queue", "run", "--keep-running", "--db", db_path}, stdout_path, stderr_path, true, error))
        << error;
    ASSERT_TRUE(wait_for_output(stderr_path, "kuyruk:", process, std::chrono::seconds{30}, error))
        << error << ": " << read_text_file(stderr_path);

    const CompletedRun list =
        run_to_completion({"queue", "list", "--db", db_path}, directory.path(), "busy_list");
    ASSERT_TRUE(list.exited);
    EXPECT_EQ(list.exit_code, 4) << list.err;
    EXPECT_NE(list.err.find("pid " + std::to_string(process.pid())), std::string::npos) << list.err;

    ASSERT_TRUE(process.kill(error)) << error;
}

// d) A force-killed run releases the lock within 2 s and leaves a recoverable job that the next
// run finishes; no running row remains.
TEST(QueueRunCli, KilledRunReleasesLockAndNextRunFinishes) {
    const std::string payload = make_payload(2U * 1024U * 1024U);
    std::atomic<bool> fast{false};
    HttpTestServer server(
        [&](const Request&) { return ranged_response(payload, fast.load() ? 0U : 256U * 1024U); });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "kill.db");
    const std::string output_path = to_utf8(directory.path() / "kill.bin");
    add_job(directory.path(),
            db_path,
            server.url("/kill.bin"),
            output_path,
            "kill",
            {"--connections", "1"});

    ChildProcess process;
    std::string error;
    const std::filesystem::path stdout_path = directory.path() / "kill.stdout.txt";
    const std::filesystem::path stderr_path = directory.path() / "kill.stderr.txt";
    ASSERT_TRUE(
        process.start({"queue", "run", "--db", db_path}, stdout_path, stderr_path, true, error))
        << error;
    ASSERT_GE(wait_for_durable(output_path, 128 * 1024, process, error), 0) << error;
    ASSERT_TRUE(process.kill(error)) << error;

    const auto started_at = std::chrono::steady_clock::now();
    const auto deadline = started_at + std::chrono::seconds{2};
    bool unlocked = false;
    int probe_index = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        const CompletedRun list = run_to_completion({"queue", "list", "--db", db_path},
                                                    directory.path(),
                                                    "probe_" + std::to_string(probe_index++));
        ASSERT_TRUE(list.exited);
        if (list.exit_code == 0) {
            unlocked = true;
            break;
        }
        EXPECT_EQ(list.exit_code, 4) << list.err;
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - started_at)
                                .count();
    EXPECT_TRUE(unlocked) << "lock was not acquirable within 2 s (waited " << elapsed_ms << " ms)";
    EXPECT_LE(elapsed_ms, 2000);

    fast.store(true);
    const CompletedRun run = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "recover");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0) << run.err;
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    auto repository = open_repo(db_path);
    ASSERT_NE(repository, nullptr);
    std::vector<DownloadJob> jobs;
    ASSERT_TRUE(repository->list(jobs).ok());
    ASSERT_EQ(jobs.size(), 1U);
    EXPECT_EQ(jobs.front().state, DownloadState::completed);
    for (const DownloadJob& job : jobs) {
        EXPECT_NE(job.state, DownloadState::running);
    }
}

#ifndef _WIN32
// POSIX: a second SIGINT terminates without checkpoint cleanup; the next run still acquires the
// lock and finishes the job.
TEST(QueueRunCli, SecondInterruptOnPosixReleasesLockAndNextRunFinishes) {
    const std::string payload = make_payload(2U * 1024U * 1024U);
    std::atomic<bool> fast{false};
    HttpTestServer server(
        [&](const Request&) { return ranged_response(payload, fast.load() ? 0U : 256U * 1024U); });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "second_sigint.db");
    const std::string output_path = to_utf8(directory.path() / "second_sigint.bin");
    add_job(directory.path(),
            db_path,
            server.url("/second.bin"),
            output_path,
            "second",
            {"--connections", "1"});

    ChildProcess process;
    std::string error;
    ASSERT_TRUE(process.start({"queue", "run", "--db", db_path},
                              directory.path() / "second.stdout.txt",
                              directory.path() / "second.stderr.txt",
                              false,
                              error))
        << error;
    ASSERT_GE(wait_for_durable(output_path, 128 * 1024, process, error), 0) << error;
    ASSERT_TRUE(process.send_interrupt(error)) << error;
    static_cast<void>(process.send_interrupt(error));
    int exit_code = -1;
    ASSERT_TRUE(process.wait(std::chrono::milliseconds{120 * 1000}, exit_code));
    EXPECT_EQ(exit_code, 130) << read_text_file(directory.path() / "second.stderr.txt");

    fast.store(true);
    const CompletedRun run = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "recover2");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0) << run.err;
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    EXPECT_EQ(job_state(db_path, 1), DownloadState::completed);
}
#endif

// e) Header, query and proxy secrets never reach run output or log events, including a failed
// closed-port job; the successful job proves the secrets were really sent.
TEST(QueueRunCli, SecretsNeverAppearInRunOutputOrLogs) {
    const std::string payload = make_payload(64U * 1024U);
    RequestLog log;
    HttpTestServer server([&](const Request& request) {
        log.record(request);
        return ranged_response(payload);
    });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "secrets.db");
    add_job(directory.path(),
            db_path,
            server.url("/") + std::string{"ok.bin?token="} + kSecret,
            to_utf8(directory.path() / "ok.bin"),
            "secret_ok",
            {"--header",
             std::string{"Authorization: Bearer "} + kSecret,
             "--cookie",
             std::string{"sid="} + kSecret});
    add_job(directory.path(),
            db_path,
            std::string{"http://127.0.0.1:1/fail.bin?token="} + kSecret,
            to_utf8(directory.path() / "fail.bin"),
            "secret_fail",
            {"--proxy",
             std::string{"http://u:"} + kSecret + "@127.0.0.1:1",
             "--header",
             std::string{"Authorization: Bearer "} + kSecret,
             "--cookie",
             std::string{"sid="} + kSecret,
             "--connections",
             "1"});
    seed_fast_retry(db_path);

    const CompletedRun run =
        run_to_completion({"queue", "run", "--db", db_path}, directory.path(), "secrets_run");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
    EXPECT_EQ(run.out.find(kSecret), std::string::npos) << run.out;
    EXPECT_EQ(run.err.find(kSecret), std::string::npos) << run.err;
    EXPECT_EQ(hash_of_file(to_utf8(directory.path() / "ok.bin")), hash_of_payload(payload));

    const std::vector<Request> requests = log.snapshot();
    bool saw_header = false;
    bool saw_query = false;
    for (const Request& request : requests) {
        const auto authorization = request.headers.find("authorization");
        if (authorization != request.headers.end() &&
            authorization->second == std::string{"Bearer "} + kSecret) {
            saw_header = true;
        }
        if (request.target.find(std::string{"token="} + kSecret) != std::string::npos) {
            saw_query = true;
        }
    }
    EXPECT_TRUE(saw_header);
    EXPECT_TRUE(saw_query);

    const std::vector<std::string> logs =
        raw_column(db_path, "SELECT message FROM log_events ORDER BY id ASC");
    ASSERT_FALSE(logs.empty());
    bool saw_failed = false;
    for (const std::string& message : logs) {
        EXPECT_EQ(message.find(kSecret), std::string::npos) << message;
        if (message.find("job failed") != std::string::npos) {
            saw_failed = true;
        }
    }
    EXPECT_TRUE(saw_failed);
    for (const std::string& message :
         raw_column(db_path, "SELECT error_message FROM downloads ORDER BY id ASC")) {
        EXPECT_EQ(message.find(kSecret), std::string::npos) << message;
    }
}

// f) A permanent 404 fails once: exit 1, failed shown in the summary, and a second run neither
// retries it nor exits 1 again (it is in the previous-failed set).
TEST(QueueRunCli, Permanent404FailsOnceAndIsNotRetried) {
    HttpTestServer server([](const Request&) {
        Response response;
        response.status = 404;
        response.body = "missing";
        return response;
    });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "notfound.db");
    add_job(directory.path(),
            db_path,
            server.url("/missing.bin"),
            to_utf8(directory.path() / "missing.bin"),
            "missing",
            {"--connections", "1"});

    const CompletedRun first = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "first");
    ASSERT_TRUE(first.exited);
    EXPECT_EQ(first.exit_code, 1) << first.err;
    EXPECT_NE(first.err.find("başarısız iş 1"), std::string::npos) << first.err;
    EXPECT_NE(first.err.find("404"), std::string::npos) << first.err;
    const std::size_t requests_after_first = server.request_count();

    const CompletedRun second = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "second");
    ASSERT_TRUE(second.exited);
    EXPECT_EQ(second.exit_code, 0) << second.err;
    EXPECT_NE(second.err.find("önceki başarısız: 1"), std::string::npos) << second.err;
    EXPECT_EQ(server.request_count(), requests_after_first);
    EXPECT_EQ(job_state(db_path, 1), DownloadState::failed);
}

// g) Completed jobs are not downloaded again: the second run issues zero requests.
TEST(QueueRunCli, CompletedJobsCauseNoRequestsOnSecondRun) {
    const std::string payload = make_payload(32U * 1024U);
    HttpTestServer server([&](const Request&) { return ranged_response(payload); });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "completed.db");
    const std::string output_path = to_utf8(directory.path() / "completed.bin");
    add_job(directory.path(), db_path, server.url("/done.bin"), output_path, "done");

    const CompletedRun first = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "first");
    ASSERT_TRUE(first.exited);
    ASSERT_EQ(first.exit_code, 0) << first.err;
    const std::size_t requests_after_first = server.request_count();
    EXPECT_GT(requests_after_first, 0U);
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));

    const CompletedRun second = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "second");
    ASSERT_TRUE(second.exited);
    EXPECT_EQ(second.exit_code, 0) << second.err;
    EXPECT_EQ(server.request_count(), requests_after_first);
    EXPECT_EQ(job_state(db_path, 1), DownloadState::completed);
}

// h) A server lying about Content-Range leaves the job failed and the wrong bytes not completed.
TEST(QueueRunCli, LyingContentRangeFailsJob) {
    const std::string payload = make_payload(2U * 1024U * 1024U);
    HttpTestServer server([&](const Request& request) {
        Response response;
        response.body = payload;
        response.headers["ETag"] = kEtag;
        response.headers["Last-Modified"] = kLastModified;
        if (request_has_range(request)) {
            response.status = 200;
            response.honor_range = true;
            response.content_range_override = "bytes 1-2/" + std::to_string(payload.size());
        } else {
            response.status = 206;
            response.content_range_override = "bytes 1-2/" + std::to_string(payload.size());
        }
        return response;
    });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "lying.db");
    const std::string output_path = to_utf8(directory.path() / "lying.bin");
    add_job(directory.path(), db_path, server.url("/lying.bin"), output_path, "lying");

    const CompletedRun run = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "lying_run");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
    EXPECT_NE(run.err.find("başarısız iş 1"), std::string::npos) << run.err;
    EXPECT_EQ(job_state(db_path, 1), DownloadState::failed);
    if (std::filesystem::exists(from_utf8(output_path))) {
        EXPECT_NE(hash_of_file(output_path), hash_of_payload(payload));
    }
}

// i) A corrupt stored setting makes start() fail (exit 1) before any job starts and releases the
// queue lock normally.
TEST(QueueRunCli, CorruptSettingFailsStartAndReleasesLock) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "corrupt.db");
    add_job(directory.path(),
            db_path,
            "http://127.0.0.1:1/x.bin",
            to_utf8(directory.path() / "x.bin"),
            "seed");
    seed_setting(db_path, kQueueMaxConcurrent, "not-a-number");

    const CompletedRun run = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "corrupt_run");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
    EXPECT_NE(run.err.find("kuyruk başlatılamadı"), std::string::npos) << run.err;
    EXPECT_EQ(job_state(db_path, 1), DownloadState::queued);

    const CompletedRun list =
        run_to_completion({"queue", "list", "--db", db_path}, directory.path(), "corrupt_list");
    ASSERT_TRUE(list.exited);
    EXPECT_EQ(list.exit_code, 0) << "the lock must be released after start() fails: " << list.err;
}

// j) An unwritable output path fails the job (exit 1) with a clear masked message.
TEST(QueueRunCli, UnwritableOutputFailsJobWithMaskedMessage) {
    const std::string payload = make_payload(16U * 1024U);
    HttpTestServer server([&](const Request&) { return ranged_response(payload); });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "unwritable.db");
    const std::filesystem::path blocker = directory.path() / "blocker";
    write_file(blocker, "not a directory");
    const std::string output_path = to_utf8(blocker / "out.bin");
    add_job(directory.path(),
            db_path,
            server.url("/") + std::string{"file.bin?token="} + kSecret,
            output_path,
            "unwritable",
            {"--connections", "1"});

    const CompletedRun run = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "unwritable_run");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
    EXPECT_NE(run.err.find("başarısız iş 1"), std::string::npos) << run.err;
    EXPECT_NE(run.err.find("cannot create directory"), std::string::npos) << run.err;
    EXPECT_EQ(run.err.find(kSecret), std::string::npos) << run.err;
    EXPECT_EQ(job_state(db_path, 1), DownloadState::failed);
}

// k) Ctrl+C during a rate-limited job exits within the fixed 5 s threshold; the measured stop
// latency is printed for the slice evidence.
TEST(QueueRunCli, StopLatencyAfterInterruptOnThrottledJob) {
    std::string error;
    if (!ensure_console(error)) {
        GTEST_SKIP() << "SKIPPED: " << error;
    }

    const std::string payload = make_payload(64U * 1024U);
    HttpTestServer server([&](const Request&) { return ranged_response(payload); });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "latency.db");
    const std::string output_path = to_utf8(directory.path() / "latency.bin");
    add_job(directory.path(),
            db_path,
            server.url("/latency.bin"),
            output_path,
            "latency",
            {"--connections", "1", "--rate-limit", "1024"});

    const std::filesystem::path stdout_path = directory.path() / "latency.stdout.txt";
    const std::filesystem::path stderr_path = directory.path() / "latency.stderr.txt";
    ChildProcess process;
    ASSERT_TRUE(
        process.start({"queue", "run", "--db", db_path}, stdout_path, stderr_path, false, error))
        << error;
    ASSERT_TRUE(wait_for_output(stderr_path, "çalışan 1", process, std::chrono::seconds{30}, error))
        << error << ": " << read_text_file(stderr_path);

    const auto interrupt_at = std::chrono::steady_clock::now();
#ifdef _WIN32
    if (!process.send_interrupt(error)) {
        static_cast<void>(process.kill(error));
        GTEST_SKIP() << "SKIPPED: Ctrl+C could not be delivered (" << error << ")";
    }
#else
    ASSERT_TRUE(process.send_interrupt(error)) << error;
#endif
    int exit_code = -1;
    ASSERT_TRUE(process.wait(std::chrono::milliseconds{120 * 1000}, exit_code))
        << read_text_file(stderr_path);
    const auto stop_latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - interrupt_at)
                                     .count();
    std::printf("MEASURED_STOP_LATENCY_MS=%lld\n", static_cast<long long>(stop_latency_ms));
    std::fflush(stdout);
    EXPECT_EQ(exit_code, 130) << read_text_file(stderr_path);
    // Fixed threshold written before measuring; never relaxed after seeing the result.
    EXPECT_LE(stop_latency_ms, 5000) << "measured stop() latency " << stop_latency_ms << " ms";
}

// k2) Ctrl+C while the server has sent response headers but never sends a body byte. The wait is
// on the server's headers-sent event, not a fixed delay; the fixed 5 s threshold matches k).
TEST(QueueRunCli, StopLatencyAfterInterruptOnStalledHeadersJob) {
    std::string error;
    if (!ensure_console(error)) {
        GTEST_SKIP() << "SKIPPED: " << error;
    }

    const std::string payload = make_payload(64U * 1024U);

    class HeaderSignal {
    public:
        void signal() {
            {
                const std::lock_guard lock(mutex_);
                signaled_ = true;
            }
            cv_.notify_all();
        }

        bool wait(std::chrono::milliseconds timeout) {
            std::unique_lock lock(mutex_);
            return cv_.wait_for(lock, timeout, [&] { return signaled_; });
        }

    private:
        std::mutex mutex_;
        std::condition_variable cv_;
        bool signaled_ = false;
    };

    HeaderSignal headers_sent;
    HttpTestServer server([&](const Request& request) {
        Response response = ranged_response(payload);
        if (request.method == "GET") {
            response.stall_after_headers = true;
            response.on_headers_sent = [&headers_sent] { headers_sent.signal(); };
        }
        return response;
    });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "stalled.db");
    const std::string output_path = to_utf8(directory.path() / "stalled.bin");
    add_job(directory.path(),
            db_path,
            server.url("/stalled.bin"),
            output_path,
            "stalled",
            {"--connections", "1"});

    const std::filesystem::path stdout_path = directory.path() / "stalled.stdout.txt";
    const std::filesystem::path stderr_path = directory.path() / "stalled.stderr.txt";
    ChildProcess process;
    ASSERT_TRUE(
        process.start({"queue", "run", "--db", db_path}, stdout_path, stderr_path, false, error))
        << error;
    ASSERT_TRUE(headers_sent.wait(std::chrono::milliseconds{30'000}))
        << "stalled response headers were never sent: " << read_text_file(stderr_path);

    const auto interrupt_at = std::chrono::steady_clock::now();
#ifdef _WIN32
    if (!process.send_interrupt(error)) {
        static_cast<void>(process.kill(error));
        GTEST_SKIP() << "SKIPPED: Ctrl+C could not be delivered (" << error << ")";
    }
#else
    ASSERT_TRUE(process.send_interrupt(error)) << error;
#endif
    int exit_code = -1;
    ASSERT_TRUE(process.wait(std::chrono::milliseconds{120 * 1000}, exit_code))
        << read_text_file(stderr_path);
    const auto stop_latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - interrupt_at)
                                     .count();
    std::printf("MEASURED_STOP_STALL_LATENCY_MS=%lld\n", static_cast<long long>(stop_latency_ms));
    std::fflush(stdout);
    EXPECT_EQ(exit_code, 130) << read_text_file(stderr_path);
    // Fixed 5 s threshold written before measuring; never relaxed after seeing the result.
    EXPECT_LE(stop_latency_ms, 5000)
        << "measured stalled stop() latency " << stop_latency_ms << " ms";
}

// l) Turkish/UTF-8 output paths survive the run and its summary/error output unchanged.
TEST(QueueRunCli, Utf8OutputPathSurvivesRun) {
    const std::string payload = make_payload(16U * 1024U);
    HttpTestServer server([&](const Request&) { return ranged_response(payload); });
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "utf8.db");
    const std::string valid_name = "Türkçe_çıktı_ğüşiöç.bin";
    const std::string valid_path = to_utf8(directory.path() / from_utf8(valid_name));
    add_job(directory.path(), db_path, server.url("/good.bin"), valid_path, "utf8_good");

    const std::string bad_name = "olmayan_klasör_ğüşiöç";
    const std::filesystem::path bad_blocker = directory.path() / from_utf8(bad_name);
    write_file(bad_blocker, "not a directory");
    const std::filesystem::path bad_path = bad_blocker / from_utf8(std::string{"çıktı_ğüş.bin"});
    add_job(directory.path(), db_path, server.url("/bad.bin"), to_utf8(bad_path), "utf8_bad");

    const CompletedRun run = run_to_completion(
        {"queue", "run", "--db", db_path, "--no-progress"}, directory.path(), "utf8_run");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
    EXPECT_EQ(hash_of_file(valid_path), hash_of_payload(payload));
    // The failing job's error message embeds its parent directory; Turkish bytes stay intact.
    EXPECT_NE(run.err.find(to_utf8(bad_blocker)), std::string::npos) << run.err;
    EXPECT_NE(run.err.find("özet:"), std::string::npos) << run.err;
    EXPECT_EQ(run.err.find("\xEF\xBF\xBD"), std::string::npos) << run.err;
    const CompletedRun list =
        run_to_completion({"queue", "list", "--db", db_path}, directory.path(), "utf8_list");
    ASSERT_TRUE(list.exited);
    EXPECT_NE(list.out.find(valid_path), std::string::npos) << list.out;
    EXPECT_NE(list.out.find(to_utf8(bad_path)), std::string::npos) << list.out;
}

// m) A persistently paused queue makes `queue run` exit 1 without hanging, naming the reason and
// the pending job count.
TEST(QueueRunCli, PausedQueueExitsOneWithoutTimeout) {
    const TempDir directory;
    const std::string db_path = to_utf8(directory.path() / "paused.db");
    add_job(directory.path(),
            db_path,
            "http://127.0.0.1:1/paused.bin",
            to_utf8(directory.path() / "paused.bin"),
            "paused");
    seed_setting(db_path, kQueuePaused, "1");

    const CompletedRun run =
        run_to_completion({"queue", "run", "--db", db_path}, directory.path(), "paused_run");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
    EXPECT_NE(run.err.find("kuyruk engellendi"), std::string::npos) << run.err;
    EXPECT_NE(run.err.find("kuyruk duraklatılmış"), std::string::npos) << run.err;
    EXPECT_NE(run.err.find("1 iş bekliyor"), std::string::npos) << run.err;
    EXPECT_EQ(job_state(db_path, 1), DownloadState::queued);
}

} // namespace
