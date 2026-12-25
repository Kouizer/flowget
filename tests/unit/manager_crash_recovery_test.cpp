// S9f3 Adım 3: manager-level crash-recovery property tests. A crash is a manager-thread snapshot
// copy of the SQLite database (+ -wal, -shm) at an injection point, followed by recovery through a
// fresh DownloadManager::start() on the copied database. Scenarios 1-4 and 6 are simulated here;
// scenario 5 (real process kill) is covered by QueueRunCli.KilledRunReleasesLockAndNextRunFinishes.

#include <flowget/db/database.h>
#include <flowget/db/download_repository.h>
#include <flowget/download_manager.h>
#include <flowget/resume_state.h>
#include <flowget/sha256.h>

#include "support/crash_snapshot.h"
#include "support/fake_runner.h"
#include "support/seeded_rng.h"
#include "support/sim_env.h"
#include "support/temp_dir.h"
#include "support/thread_count.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadJob;
using flowget::DownloadManager;
using flowget::DownloadOptions;
using flowget::DownloadState;
using flowget::DownloadSummary;
using flowget::ErrorCode;
using flowget::JobSnapshot;
using flowget::ManagerOptions;
using flowget::NewJob;
using flowget::ProgressCallback;
using flowget::Sha256;
using flowget::db::Database;
using flowget::db::DbResult;
using flowget::db::DownloadRepository;
using flowget::db::JobId;
using flowget::db::Statement;
using flowget::db::StepOutcome;
using flowget::test::copy_database_snapshot;
using flowget::test::current_process_thread_count;
using flowget::test::fake_content;
using flowget::test::fake_content_digest;
using flowget::test::fake_job_key_from_url;
using flowget::test::fake_job_plan;
using flowget::test::FakeInjectionContext;
using flowget::test::FakeOutcome;
using flowget::test::FakeRunner;
using flowget::test::FakeRunnerEvent;
using flowget::test::FakeRunnerEventKind;
using flowget::test::FakeRunnerLog;
using flowget::test::FakeRunnerOptions;
using flowget::test::FakeRunnerPlan;
using flowget::test::InjectionPoint;
using flowget::test::make_fake_job;
using flowget::test::path_from_utf8;
using flowget::test::SeededRng;
using flowget::test::simulation_seed_count;
using flowget::test::SnapshotResult;
using flowget::test::TempDir;
using flowget::test::utf8_path;

constexpr std::chrono::seconds kWatchdog{30};
constexpr std::int64_t kClockBaseMs = 1'700'000'000'000LL;

std::string read_file_bytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open()) {
        return {};
    }
    return std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

std::string read_file_utf8(const std::string& utf8) {
    return read_file_bytes(path_from_utf8(utf8));
}

bool simulation_terminal(DownloadState state) {
    return state == DownloadState::completed || state == DownloadState::failed ||
           state == DownloadState::cancelled;
}

DownloadOptions fake_download_options(const DownloadJob& job) {
    DownloadOptions options;
    options.url = job.url;
    options.output_path = job.output_path;
    options.connections = 1;
    return options;
}

std::optional<DownloadJob> load_job(const std::string& db_utf8, JobId id) {
    std::unique_ptr<DownloadRepository> repository;
    const DbResult opened = DownloadRepository::open(db_utf8, repository);
    if (!opened.ok() || repository == nullptr) {
        return std::nullopt;
    }
    std::vector<DownloadJob> jobs;
    const DbResult listed = repository->list(jobs);
    if (!listed.ok()) {
        return std::nullopt;
    }
    for (const DownloadJob& job : jobs) {
        if (job.id == id) {
            return job;
        }
    }
    return std::nullopt;
}

std::vector<DownloadJob> load_all_jobs(const std::string& db_utf8) {
    std::vector<DownloadJob> jobs;
    std::unique_ptr<DownloadRepository> repository;
    const DbResult opened = DownloadRepository::open(db_utf8, repository);
    if (!opened.ok() || repository == nullptr) {
        return jobs;
    }
    const DbResult listed = repository->list(jobs);
    if (!listed.ok()) {
        return {};
    }
    return jobs;
}

std::map<JobId, int> completed_log_counts(Database& database, bool& ok) {
    std::map<JobId, int> counts;
    ok = true;
    Statement query;
    DbResult prepared = database.prepare(
        "SELECT download_id, COUNT(*) FROM log_events WHERE download_id IS NOT NULL "
        "AND message LIKE 'job completed:%' GROUP BY download_id",
        query);
    if (!prepared.ok()) {
        ok = false;
        return counts;
    }
    while (query.step() == StepOutcome::row) {
        counts[query.column_int64(0)] = static_cast<int>(query.column_int64(1));
    }
    return counts;
}

bool database_integrity_ok(const std::string& db_utf8, std::string& error) {
    std::unique_ptr<Database> database;
    const DbResult opened = Database::open(db_utf8, database);
    if (!opened.ok()) {
        error = "open failed: " + opened.error().message;
        return false;
    }
    Statement check;
    const DbResult prepared = database->prepare("PRAGMA integrity_check", check);
    if (!prepared.ok() || check.step() != StepOutcome::row || check.column_text(0) != "ok") {
        error = "PRAGMA integrity_check did not return ok";
        return false;
    }
    return true;
}

// Blocks a fake-runner worker inside an injection callback until the manager thread takes a
// database snapshot; the snapshot itself is triggered by a harmless manager command whose
// ManagerOptions::now hook runs on the manager thread (no SQLite statement is in progress).
class WorkerSnapshotGate {
public:
    void set_destination(std::string dest_db) {
        const std::lock_guard lock(mutex_);
        dest_ = std::move(dest_db);
    }

    bool wait_for_snapshot(std::atomic<bool>* abort, bool abort_on_release) {
        std::unique_lock lock(mutex_);
        requested_ = true;
        done_ = false;
        ok_ = false;
        error_.clear();
        cv_.notify_all();
        const bool finished = cv_.wait_for(lock, kWatchdog, [&] { return done_; });
        if (!finished) {
            error_ = "worker timed out waiting for manager-thread snapshot";
        }
        if (abort_on_release && abort != nullptr) {
            abort->store(true);
        }
        return ok_;
    }

    bool snapshot_if_requested(const std::string& source_db) {
        std::string dest;
        {
            const std::lock_guard lock(mutex_);
            if (!requested_ || done_) {
                return false;
            }
            dest = dest_;
        }
        const SnapshotResult result = copy_database_snapshot(source_db, dest);
        {
            const std::lock_guard lock(mutex_);
            ok_ = result.ok;
            error_ = result.error;
            done_ = true;
        }
        cv_.notify_all();
        return true;
    }

    bool wait_requested(std::chrono::seconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return requested_; });
    }

    bool wait_done(std::chrono::seconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return done_; });
    }

    [[nodiscard]] bool ok() const {
        const std::lock_guard lock(mutex_);
        return ok_;
    }

    [[nodiscard]] std::string error() const {
        const std::lock_guard lock(mutex_);
        return error_;
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::string dest_;
    bool requested_ = false;
    bool done_ = false;
    bool ok_ = false;
    std::string error_;
};

// Captures a snapshot on the manager thread at the two sides of the completion DB transaction:
// pre_commit copies inside handle_completion()'s now_ms() call before record_result(); post_commit
// copies on the next manager-thread now_ms() after record_result() committed and its log event was
// appended. There is no production callback inside record_result(), so a mid-transaction file copy
// is not attempted here; the existing DbCrashProperty tests cover torn WAL frames.
enum class DuringMode {
    none,
    pre_commit,
    post_commit,
};

class DuringUpdateHook {
public:
    DuringUpdateHook(DuringMode mode, std::string source_db, std::string dest_db)
        : mode_(mode), source_db_(std::move(source_db)), dest_db_(std::move(dest_db)) {}

    void mark_runner_returned() {
        const std::lock_guard lock(mutex_);
        runner_returned_ = true;
    }

    bool on_manager_now() {
        std::string source;
        std::string dest;
        bool do_copy = false;
        {
            const std::lock_guard lock(mutex_);
            if (mode_ == DuringMode::none || snap_done_ || !runner_returned_) {
                return false;
            }
            if (mode_ == DuringMode::pre_commit) {
                pre_seen_ = true;
                do_copy = true;
            } else if (!pre_seen_) {
                pre_seen_ = true;
                cv_.notify_all();
                return false;
            } else {
                do_copy = true;
            }
            if (do_copy) {
                source = source_db_;
                dest = dest_db_;
            }
        }
        if (!do_copy) {
            return false;
        }
        const SnapshotResult result = copy_database_snapshot(source, dest);
        {
            const std::lock_guard lock(mutex_);
            ok_ = result.ok;
            error_ = result.error;
            snap_done_ = true;
        }
        cv_.notify_all();
        return true;
    }

    bool wait_pre_seen(std::chrono::seconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return pre_seen_; });
    }

    bool wait_snap_done(std::chrono::seconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return snap_done_; });
    }

    [[nodiscard]] bool ok() const {
        const std::lock_guard lock(mutex_);
        return ok_;
    }

    [[nodiscard]] std::string error() const {
        const std::lock_guard lock(mutex_);
        return error_;
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    DuringMode mode_ = DuringMode::none;
    std::string source_db_;
    std::string dest_db_;
    bool runner_returned_ = false;
    bool pre_seen_ = false;
    bool snap_done_ = false;
    bool ok_ = false;
    std::string error_;
};

bool wait_all_terminal_yield(DownloadManager& manager, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        const std::vector<JobSnapshot> snapshots = manager.list_snapshots();
        bool all_terminal = true;
        for (const JobSnapshot& snapshot : snapshots) {
            if (!simulation_terminal(snapshot.job.state)) {
                all_terminal = false;
                break;
            }
        }
        if (all_terminal) {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::yield();
    }
}

bool wait_state_yield(DownloadManager& manager, JobId id, DownloadState state) {
    const auto deadline = std::chrono::steady_clock::now() + kWatchdog;
    for (;;) {
        const auto snapshot = manager.snapshot(id);
        if (snapshot.has_value() && snapshot->job.state == state) {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::yield();
    }
}

struct InvariantReport {
    std::vector<std::string> violations;
    int completed = 0;
    int failed = 0;
    int cancelled = 0;
    int removed = 0;
};

void check_completed_content(const DownloadJob& job,
                             std::uint64_t key,
                             bool require_file,
                             std::vector<std::string>& violations) {
    const std::filesystem::path output = path_from_utf8(job.output_path);
    if (!std::filesystem::exists(output)) {
        if (require_file) {
            violations.push_back("completed job key " + std::to_string(key) + " file is missing");
        }
        return;
    }
    const std::string content = read_file_bytes(output);
    if (content != fake_content(key)) {
        violations.push_back("job key " + std::to_string(key) + " content differs");
        return;
    }
    const std::string digest = Sha256::hex_digest(content.data(), content.size());
    if (digest != fake_content_digest(key)) {
        violations.push_back("job key " + std::to_string(key) + " digest mismatch");
    }
}

InvariantReport check_final_invariants(const std::string& db_utf8,
                                       const std::vector<JobId>& added_ids,
                                       const std::map<JobId, std::uint64_t>& id_keys) {
    InvariantReport report;
    const auto add = [&](std::string message) { report.violations.push_back(std::move(message)); };
    std::unique_ptr<DownloadRepository> repository;
    const DbResult opened = DownloadRepository::open(db_utf8, repository);
    if (!opened.ok() || repository == nullptr) {
        add("open final database failed: " + opened.error().message);
        return report;
    }
    Statement integrity;
    if (!repository->connection().prepare("PRAGMA integrity_check", integrity).ok() ||
        integrity.step() != StepOutcome::row || integrity.column_text(0) != "ok") {
        add("PRAGMA integrity_check did not return ok");
    }
    bool log_ok = false;
    const std::map<JobId, int> completed_logs =
        completed_log_counts(repository->connection(), log_ok);
    if (!log_ok) {
        add("completed log query failed");
    }
    std::vector<DownloadJob> rows;
    const DbResult listed = repository->list(rows);
    if (!listed.ok()) {
        add("list jobs failed: " + listed.error().message);
        return report;
    }
    const std::set<JobId> added(added_ids.begin(), added_ids.end());
    std::set<JobId> seen;
    for (const DownloadJob& row : rows) {
        if (added.find(row.id) == added.end()) {
            add("database has a row outside the added job ids: " + std::to_string(row.id));
            continue;
        }
        seen.insert(row.id);
        const auto key_it = id_keys.find(row.id);
        if (key_it == id_keys.end()) {
            add("no key recorded for job " + std::to_string(row.id));
            continue;
        }
        const std::uint64_t key = key_it->second;
        const auto url_key = fake_job_key_from_url(row.url);
        if (!url_key.has_value() || *url_key != key) {
            add("job " + std::to_string(row.id) + " URL key mismatch");
        }
        const int log_count = completed_logs.count(row.id) == 0 ? 0 : completed_logs.at(row.id);
        if (log_count > 1) {
            add("job " + std::to_string(row.id) + " has " + std::to_string(log_count) +
                " completed log events");
        }
        switch (row.state) {
        case DownloadState::completed:
            ++report.completed;
            if (log_count != 1) {
                add("completed job " + std::to_string(row.id) + " has " +
                    std::to_string(log_count) + " completed log events");
            }
            check_completed_content(row, key, true, report.violations);
            break;
        case DownloadState::failed:
            ++report.failed;
            if (log_count != 0) {
                add("failed job " + std::to_string(row.id) + " has completed log events");
            }
            break;
        case DownloadState::cancelled:
            ++report.cancelled;
            if (log_count != 0) {
                add("cancelled job " + std::to_string(row.id) + " has completed log events");
            }
            break;
        case DownloadState::queued:
        case DownloadState::running:
        case DownloadState::paused:
            add("job " + std::to_string(row.id) + " ended in state " +
                flowget::download_state_name(row.state));
            break;
        }
    }
    report.removed = static_cast<int>(added_ids.size() - seen.size());
    for (const auto& [id, count] : completed_logs) {
        static_cast<void>(count);
        if (added.find(id) == added.end()) {
            add("completed log event for unknown job " + std::to_string(id));
        }
    }
    const int added_count = static_cast<int>(added_ids.size());
    if (added_count != report.completed + report.failed + report.cancelled + report.removed) {
        add("counts unbalanced: added=" + std::to_string(added_count) + " completed=" +
            std::to_string(report.completed) + " failed=" + std::to_string(report.failed) +
            " cancelled=" + std::to_string(report.cancelled) +
            " removed=" + std::to_string(report.removed));
    }
    return report;
}

std::string join_violations(const std::vector<std::string>& violations) {
    std::string joined;
    for (const std::string& violation : violations) {
        if (!joined.empty()) {
            joined += "; ";
        }
        joined += violation;
    }
    return joined;
}

std::string path_str(const std::filesystem::path& path) {
    return utf8_path(path);
}

struct SetupJob {
    JobId id = 0;
    std::uint64_t key = 0;
};

// Creates queued jobs in a fresh database without starting the runner (maintenance mode), then
// stops the setup manager through the normal shutdown path.
std::vector<SetupJob> create_queued_jobs(const std::filesystem::path& directory,
                                         const std::string& db_utf8,
                                         int job_count,
                                         const std::function<int(int)>& priority_for) {
    std::vector<SetupJob> jobs;
    ManagerOptions options;
    options.db_path = db_utf8;
    options.start_jobs = false;
    options.max_concurrent = 1;
    options.runner = [](const DownloadOptions&, const ProgressCallback&, const std::atomic<bool>*) {
        return DownloadSummary{};
    };
    DownloadManager manager(std::move(options));
    const DbResult started = manager.start();
    if (!started.ok()) {
        ADD_FAILURE() << "setup start failed: " << started.error().message;
        return jobs;
    }
    for (int index = 0; index < job_count; ++index) {
        const std::uint64_t key = static_cast<std::uint64_t>(index + 1);
        const NewJob job = make_fake_job(key, directory, priority_for(index));
        JobId id = 0;
        const DbResult result = manager.enqueue(job, id);
        if (!result.ok()) {
            ADD_FAILURE() << "setup enqueue failed: " << result.error().message;
            continue;
        }
        jobs.push_back(SetupJob{id, key});
    }
    manager.stop();
    return jobs;
}

std::int64_t next_clock(const std::shared_ptr<std::atomic<std::int64_t>>& clock) {
    return clock->fetch_add(1, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------------------------
// Fixed scenario tests

// Scenario 1: crash before start (manager-thread options_provider, before the DB running update).
TEST(CrashRecoveryTest, BeforeStartCrashLeavesJobQueuedAndRecoveryStartsIt) {
    TempDir temp;
    const std::filesystem::path root = temp.path();
    const std::string live_db = path_str(root / "live" / "queue.db");
    std::error_code ec;
    std::filesystem::create_directories(root / "live", ec);
    const std::vector<SetupJob> jobs = create_queued_jobs(root, live_db, 1, [](int) { return 0; });
    ASSERT_EQ(jobs.size(), 1U);
    const auto initial_job = load_job(live_db, jobs.front().id);
    ASSERT_TRUE(initial_job.has_value());
    ASSERT_EQ(initial_job->state, DownloadState::queued);

    const std::string snapshot_db = path_str(root / "snapshot" / "queue.db");

    struct BeforeStartCrash {};

    std::atomic<bool> crashed{false};
    std::mutex result_mutex;
    SnapshotResult snapshot_result;
    FakeRunnerOptions runner_options;
    runner_options.seed = 0x51F3A001ULL;
    runner_options.min_chunks = 2;
    runner_options.max_chunks = 2;
    runner_options.force_outcome = FakeOutcome::success;
    auto log = std::make_shared<FakeRunnerLog>();
    auto runner = std::make_shared<FakeRunner>(runner_options, log);
    auto clock = std::make_shared<std::atomic<std::int64_t>>(kClockBaseMs);

    ManagerOptions options;
    options.db_path = live_db;
    options.max_concurrent = 1;
    options.options_provider = [&](const DownloadJob& job) -> DownloadOptions {
        if (!crashed.exchange(true)) {
            std::lock_guard lock(result_mutex);
            snapshot_result = copy_database_snapshot(live_db, snapshot_db);
            throw BeforeStartCrash{};
        }
        return fake_download_options(job);
    };
    options.runner = [runner](const DownloadOptions& download_options,
                              const ProgressCallback& progress,
                              const std::atomic<bool>* cancel) {
        return (*runner)(download_options, progress, cancel);
    };
    options.now = [&] { return next_clock(clock); };
    DownloadManager manager(std::move(options));
    const DbResult started = manager.start();
    EXPECT_FALSE(started.ok());
    EXPECT_TRUE(crashed.load());
    EXPECT_TRUE(snapshot_result.ok) << snapshot_result.error;
    manager.stop();
    ASSERT_TRUE(snapshot_result.ok) << snapshot_result.error;

    const auto snapshot_job = load_job(snapshot_db, jobs.front().id);
    ASSERT_TRUE(snapshot_job.has_value());
    EXPECT_EQ(snapshot_job->state, DownloadState::queued);

    // Recovery opens the snapshot through the real start() recovery path.
    FakeRunnerOptions recovery_options = runner_options;
    auto recovery_log = std::make_shared<FakeRunnerLog>();
    auto recovery_runner = std::make_shared<FakeRunner>(recovery_options, recovery_log);
    ManagerOptions recovery;
    recovery.db_path = snapshot_db;
    recovery.max_concurrent = 1;
    recovery.options_provider = fake_download_options;
    recovery.runner = [recovery_runner](const DownloadOptions& download_options,
                                        const ProgressCallback& progress,
                                        const std::atomic<bool>* cancel) {
        return (*recovery_runner)(download_options, progress, cancel);
    };
    recovery.now = [&] { return next_clock(clock); };
    auto recovering = std::make_unique<DownloadManager>(std::move(recovery));
    ASSERT_TRUE(recovering->start().ok());
    ASSERT_TRUE(wait_state_yield(*recovering, jobs.front().id, DownloadState::completed));
    recovering->stop();
    recovering.reset();

    const InvariantReport report = check_final_invariants(
        snapshot_db, {jobs.front().id}, {{jobs.front().id, jobs.front().key}});
    EXPECT_TRUE(report.violations.empty()) << join_violations(report.violations);
    EXPECT_EQ(report.completed, 1);
    EXPECT_EQ(fake_job_key_from_url(load_job(snapshot_db, jobs.front().id)->url).value_or(0),
              jobs.front().key);
}

// Scenario 2: crash mid-download. The snapshot is taken on the manager thread while the worker is
// blocked after writing a partial file and a sidecar; recovery requeues, resumes and completes.
TEST(CrashRecoveryTest, MidDownloadCrashPreservesPartialAndSidecarThenResumes) {
    TempDir temp;
    const std::filesystem::path root = temp.path();
    const std::string live_db = path_str(root / "live" / "queue.db");
    std::error_code ec;
    std::filesystem::create_directories(root / "live", ec);
    const std::vector<SetupJob> jobs = create_queued_jobs(root, live_db, 1, [](int) { return 0; });
    ASSERT_EQ(jobs.size(), 1U);
    const std::uint64_t key = jobs.front().key;
    const std::string snapshot_db = path_str(root / "snapshot" / "queue.db");

    FakeRunnerOptions runner_options;
    runner_options.seed = 0x51F3A002ULL;
    runner_options.min_chunks = 4;
    runner_options.max_chunks = 4;
    runner_options.force_outcome = FakeOutcome::success;
    auto gate = std::make_shared<WorkerSnapshotGate>();
    gate->set_destination(snapshot_db);
    std::atomic<bool> claimed{false};
    runner_options.on_injection = [gate, &claimed](const FakeInjectionContext& context) {
        if (context.point == InjectionPoint::mid_download && context.chunk_index >= 0 &&
            !claimed.exchange(true)) {
            gate->wait_for_snapshot(context.abort, true);
        }
    };
    auto log = std::make_shared<FakeRunnerLog>();
    auto runner = std::make_shared<FakeRunner>(runner_options, log);
    auto clock = std::make_shared<std::atomic<std::int64_t>>(kClockBaseMs);

    ManagerOptions options;
    options.db_path = live_db;
    options.max_concurrent = 1;
    options.options_provider = fake_download_options;
    options.runner = [runner](const DownloadOptions& download_options,
                              const ProgressCallback& progress,
                              const std::atomic<bool>* cancel) {
        return (*runner)(download_options, progress, cancel);
    };
    options.now = [gate, &live_db, clock] {
        static_cast<void>(gate->snapshot_if_requested(live_db));
        return next_clock(clock);
    };
    auto manager = std::make_unique<DownloadManager>(std::move(options));
    const JobId id = jobs.front().id;
    ASSERT_TRUE(manager->start().ok());
    ASSERT_TRUE(gate->wait_requested(kWatchdog)) << "mid_download injection never fired";
    static_cast<void>(manager->set_job_rate(0, 0));
    ASSERT_TRUE(gate->wait_done(kWatchdog));
    ASSERT_TRUE(gate->ok()) << gate->error();
    manager->stop();
    manager.reset();

    const auto snapshot_job = load_job(snapshot_db, id);
    ASSERT_TRUE(snapshot_job.has_value());
    EXPECT_EQ(snapshot_job->state, DownloadState::running);
    const std::filesystem::path output = path_from_utf8(snapshot_job->output_path);
    const std::filesystem::path sidecar =
        path_from_utf8(flowget::resume_sidecar_path(snapshot_job->output_path));
    ASSERT_TRUE(std::filesystem::exists(output));
    ASSERT_TRUE(std::filesystem::exists(sidecar));
    const std::string partial = read_file_bytes(output);
    const std::string expected_content = fake_content(key);
    ASSERT_LT(partial.size(), expected_content.size());
    ASSERT_GT(partial.size(), 0U);
    EXPECT_EQ(expected_content.compare(0, partial.size(), partial), 0);
    const flowget::ResumeParseResult parsed = flowget::parse_resume_state(read_file_bytes(sidecar));
    ASSERT_TRUE(parsed.ok()) << parsed.error;
    EXPECT_EQ(parsed.state.bytes_done(), static_cast<std::int64_t>(partial.size()));
    ASSERT_LT(parsed.state.bytes_done(), static_cast<std::int64_t>(expected_content.size()));

    FakeRunnerOptions recovery_options;
    recovery_options.seed = runner_options.seed;
    recovery_options.min_chunks = 4;
    recovery_options.max_chunks = 4;
    recovery_options.force_outcome = FakeOutcome::success;
    auto recovery_log = std::make_shared<FakeRunnerLog>();
    auto recovery_runner = std::make_shared<FakeRunner>(recovery_options, recovery_log);
    ManagerOptions recovery;
    recovery.db_path = snapshot_db;
    recovery.max_concurrent = 1;
    recovery.options_provider = fake_download_options;
    recovery.runner = [recovery_runner](const DownloadOptions& download_options,
                                        const ProgressCallback& progress,
                                        const std::atomic<bool>* cancel) {
        return (*recovery_runner)(download_options, progress, cancel);
    };
    recovery.now = [&] { return next_clock(clock); };
    auto recovering = std::make_unique<DownloadManager>(std::move(recovery));
    ASSERT_TRUE(recovering->start().ok());
    ASSERT_TRUE(wait_state_yield(*recovering, id, DownloadState::completed));
    recovering->stop();
    recovering.reset();

    const InvariantReport report = check_final_invariants(snapshot_db, {id}, {{id, key}});
    EXPECT_TRUE(report.violations.empty()) << join_violations(report.violations);
    // Chunks before the checkpoint were skipped: the resumed run did not rewrite them.
    int first_chunk = 10'000;
    int chunks = 0;
    for (const FakeRunnerEvent& event : recovery_log->events()) {
        if (event.kind == FakeRunnerEventKind::chunk) {
            ++chunks;
            first_chunk = std::min(first_chunk, event.chunk_index);
        }
    }
    EXPECT_GE(first_chunk, 2);
    EXPECT_GT(chunks, 0);
}

// Scenario 3: crash after the file completed but before the DB row was updated. The recovery run
// must not corrupt or rewrite the complete file and must record exactly one completion.
TEST(CrashRecoveryTest, AfterCompleteCrashLeavesCompleteFileAndRecoveryFinalizesOnce) {
    TempDir temp;
    const std::filesystem::path root = temp.path();
    const std::string live_db = path_str(root / "live" / "queue.db");
    std::error_code ec;
    std::filesystem::create_directories(root / "live", ec);
    const std::vector<SetupJob> jobs = create_queued_jobs(root, live_db, 1, [](int) { return 0; });
    ASSERT_EQ(jobs.size(), 1U);
    const std::uint64_t key = jobs.front().key;
    const std::string snapshot_db = path_str(root / "snapshot" / "queue.db");

    FakeRunnerOptions runner_options;
    runner_options.seed = 0x51F3A003ULL;
    runner_options.min_chunks = 2;
    runner_options.max_chunks = 2;
    runner_options.force_outcome = FakeOutcome::success;
    auto gate = std::make_shared<WorkerSnapshotGate>();
    gate->set_destination(snapshot_db);
    std::atomic<bool> claimed{false};
    runner_options.on_injection = [gate, &claimed](const FakeInjectionContext& context) {
        if (context.point == InjectionPoint::after_complete_before_db_update &&
            !claimed.exchange(true)) {
            gate->wait_for_snapshot(context.abort, false);
        }
    };
    auto log = std::make_shared<FakeRunnerLog>();
    auto runner = std::make_shared<FakeRunner>(runner_options, log);
    auto clock = std::make_shared<std::atomic<std::int64_t>>(kClockBaseMs);

    ManagerOptions options;
    options.db_path = live_db;
    options.max_concurrent = 1;
    options.options_provider = fake_download_options;
    options.runner = [runner](const DownloadOptions& download_options,
                              const ProgressCallback& progress,
                              const std::atomic<bool>* cancel) {
        return (*runner)(download_options, progress, cancel);
    };
    options.now = [gate, &live_db, clock] {
        static_cast<void>(gate->snapshot_if_requested(live_db));
        return next_clock(clock);
    };
    auto manager = std::make_unique<DownloadManager>(std::move(options));
    const JobId id = jobs.front().id;
    ASSERT_TRUE(manager->start().ok());
    ASSERT_TRUE(gate->wait_requested(kWatchdog)) << "after_complete injection never fired";
    static_cast<void>(manager->set_job_rate(0, 0));
    ASSERT_TRUE(gate->wait_done(kWatchdog));
    ASSERT_TRUE(gate->ok()) << gate->error();
    manager->stop();
    manager.reset();

    const auto snapshot_job = load_job(snapshot_db, id);
    ASSERT_TRUE(snapshot_job.has_value());
    EXPECT_EQ(snapshot_job->state, DownloadState::running);
    const std::string content_before = read_file_utf8(snapshot_job->output_path);
    EXPECT_EQ(content_before, fake_content(key));
    EXPECT_FALSE(std::filesystem::exists(
        path_from_utf8(flowget::resume_sidecar_path(snapshot_job->output_path))));
    {
        std::unique_ptr<Database> database;
        ASSERT_TRUE(Database::open(snapshot_db, database).ok());
        bool ok = false;
        const auto counts = completed_log_counts(*database, ok);
        ASSERT_TRUE(ok);
        EXPECT_EQ(counts.count(id), 0U);
    }

    FakeRunnerOptions recovery_options;
    recovery_options.seed = runner_options.seed;
    recovery_options.min_chunks = 2;
    recovery_options.max_chunks = 2;
    recovery_options.force_outcome = FakeOutcome::success;
    auto recovery_log = std::make_shared<FakeRunnerLog>();
    auto recovery_runner = std::make_shared<FakeRunner>(recovery_options, recovery_log);
    ManagerOptions recovery;
    recovery.db_path = snapshot_db;
    recovery.max_concurrent = 1;
    recovery.options_provider = fake_download_options;
    recovery.runner = [recovery_runner](const DownloadOptions& download_options,
                                        const ProgressCallback& progress,
                                        const std::atomic<bool>* cancel) {
        return (*recovery_runner)(download_options, progress, cancel);
    };
    recovery.now = [&] { return next_clock(clock); };
    auto recovering = std::make_unique<DownloadManager>(std::move(recovery));
    ASSERT_TRUE(recovering->start().ok());
    ASSERT_TRUE(wait_state_yield(*recovering, id, DownloadState::completed));
    recovering->stop();
    recovering.reset();

    const InvariantReport report = check_final_invariants(snapshot_db, {id}, {{id, key}});
    EXPECT_TRUE(report.violations.empty()) << join_violations(report.violations);
    EXPECT_EQ(read_file_utf8(snapshot_job->output_path), content_before);
    int chunk_events = 0;
    int completed_events = 0;
    bool saw_already_complete = false;
    for (const FakeRunnerEvent& event : recovery_log->events()) {
        if (event.kind == FakeRunnerEventKind::chunk) {
            ++chunk_events;
        } else if (event.kind == FakeRunnerEventKind::completed) {
            ++completed_events;
            if (event.detail.find("already-complete") != std::string::npos) {
                saw_already_complete = true;
            }
        }
    }
    EXPECT_EQ(chunk_events, 0); // the complete file was not rewritten
    EXPECT_EQ(completed_events, 1);
    EXPECT_TRUE(saw_already_complete);
}

// Scenario 4: crash at the completion DB update boundary. Pre-commit means the transaction was not
// applied (row running, no completion log); post-commit means it was fully applied (row completed,
// exactly one completion log). Both recover without a partial state or a duplicate completion.
void run_during_db_update_scenario(bool post_commit) {
    TempDir temp;
    const std::filesystem::path root = temp.path();
    const std::string live_db = path_str(root / "live" / "queue.db");
    std::error_code ec;
    std::filesystem::create_directories(root / "live", ec);
    const std::vector<SetupJob> jobs = create_queued_jobs(root, live_db, 1, [](int) { return 0; });
    ASSERT_EQ(jobs.size(), 1U);
    const std::uint64_t key = jobs.front().key;
    const JobId id = jobs.front().id;
    const std::string snapshot_db = path_str(root / "snapshot" / "queue.db");

    FakeRunnerOptions runner_options;
    runner_options.seed = 0x51F3A004ULL;
    runner_options.min_chunks = 2;
    runner_options.max_chunks = 2;
    runner_options.force_outcome = FakeOutcome::success;
    auto log = std::make_shared<FakeRunnerLog>();
    auto runner = std::make_shared<FakeRunner>(runner_options, log);
    auto hook = std::make_shared<DuringUpdateHook>(
        post_commit ? DuringMode::post_commit : DuringMode::pre_commit, live_db, snapshot_db);
    auto clock = std::make_shared<std::atomic<std::int64_t>>(kClockBaseMs);

    ManagerOptions options;
    options.db_path = live_db;
    options.max_concurrent = 1;
    options.options_provider = fake_download_options;
    options.runner = [runner, hook](const DownloadOptions& download_options,
                                    const ProgressCallback& progress,
                                    const std::atomic<bool>* cancel) {
        DownloadSummary summary = (*runner)(download_options, progress, cancel);
        hook->mark_runner_returned();
        return summary;
    };
    options.now = [hook, clock] {
        static_cast<void>(hook->on_manager_now());
        return next_clock(clock);
    };
    auto manager = std::make_unique<DownloadManager>(std::move(options));
    ASSERT_TRUE(manager->start().ok());
    if (post_commit) {
        ASSERT_TRUE(hook->wait_pre_seen(kWatchdog)) << "pre-commit boundary never observed";
        static_cast<void>(manager->set_job_rate(0, 0));
    }
    ASSERT_TRUE(hook->wait_snap_done(kWatchdog)) << "DB-update snapshot never taken";
    ASSERT_TRUE(hook->ok()) << hook->error();
    manager->stop();
    manager.reset();

    const auto snapshot_job = load_job(snapshot_db, id);
    ASSERT_TRUE(snapshot_job.has_value());
    const std::string content = read_file_utf8(snapshot_job->output_path);
    EXPECT_EQ(content, fake_content(key));
    {
        std::unique_ptr<Database> database;
        ASSERT_TRUE(Database::open(snapshot_db, database).ok());
        bool ok = false;
        const auto counts = completed_log_counts(*database, ok);
        ASSERT_TRUE(ok);
        if (post_commit) {
            EXPECT_EQ(snapshot_job->state, DownloadState::completed);
            ASSERT_EQ(counts.count(id), 1U);
            EXPECT_EQ(counts.at(id), 1);
        } else {
            EXPECT_EQ(snapshot_job->state, DownloadState::running);
            EXPECT_EQ(counts.count(id), 0U);
        }
    }

    auto recovery_log = std::make_shared<FakeRunnerLog>();
    std::atomic<int> invocations{0};
    FakeRunnerOptions recovery_options;
    recovery_options.seed = runner_options.seed;
    recovery_options.min_chunks = 2;
    recovery_options.max_chunks = 2;
    recovery_options.force_outcome = FakeOutcome::success;
    auto recovery_runner = std::make_shared<FakeRunner>(recovery_options, recovery_log);
    ManagerOptions recovery;
    recovery.db_path = snapshot_db;
    recovery.max_concurrent = 1;
    recovery.options_provider = fake_download_options;
    recovery.runner = [recovery_runner, &invocations](const DownloadOptions& download_options,
                                                      const ProgressCallback& progress,
                                                      const std::atomic<bool>* cancel) {
        invocations.fetch_add(1);
        return (*recovery_runner)(download_options, progress, cancel);
    };
    recovery.now = [&] { return next_clock(clock); };
    auto recovering = std::make_unique<DownloadManager>(std::move(recovery));
    ASSERT_TRUE(recovering->start().ok());
    if (!post_commit) {
        ASSERT_TRUE(wait_state_yield(*recovering, id, DownloadState::completed));
    }
    recovering->stop();
    recovering.reset();

    const InvariantReport report = check_final_invariants(snapshot_db, {id}, {{id, key}});
    EXPECT_TRUE(report.violations.empty()) << join_violations(report.violations);
    EXPECT_EQ(report.completed, 1);
    // Pre-commit recovery has to run the job once; post-commit recovery must not touch it.
    EXPECT_EQ(invocations.load(), post_commit ? 0 : 1);
    if (post_commit) {
        const auto after = load_job(snapshot_db, id);
        ASSERT_TRUE(after.has_value());
        EXPECT_EQ(after->updated_at_ms, snapshot_job->updated_at_ms);
        EXPECT_EQ(read_file_utf8(after->output_path), content);
    }
}

TEST(CrashRecoveryTest, DuringDbUpdatePreCommitRecoversWithoutPartialState) {
    run_during_db_update_scenario(false);
}

TEST(CrashRecoveryTest, DuringDbUpdatePostCommitRecoversWithoutDuplicateCompletion) {
    run_during_db_update_scenario(true);
}

// Scenario 6: a second recovery / second queue run does not invoke the runner and changes no job
// row, completion log count or output file.
TEST(CrashRecoveryTest, SecondRecoveryIsIdempotent) {
    TempDir temp;
    const std::filesystem::path root = temp.path();
    const std::string db_utf8 = path_str(root / "idempotent" / "queue.db");
    std::error_code ec;
    std::filesystem::create_directories(root / "idempotent", ec);
    const std::vector<SetupJob> jobs = create_queued_jobs(root, db_utf8, 2, [](int) { return 0; });
    ASSERT_EQ(jobs.size(), 2U);
    auto clock = std::make_shared<std::atomic<std::int64_t>>(kClockBaseMs);

    FakeRunnerOptions runner_options;
    runner_options.seed = 0x51F3A006ULL;
    runner_options.min_chunks = 2;
    runner_options.max_chunks = 2;
    runner_options.force_outcome = FakeOutcome::success;
    auto first_runner =
        std::make_shared<FakeRunner>(runner_options, std::make_shared<FakeRunnerLog>());
    ManagerOptions first;
    first.db_path = db_utf8;
    first.max_concurrent = 1;
    first.options_provider = fake_download_options;
    first.runner = [first_runner](const DownloadOptions& download_options,
                                  const ProgressCallback& progress,
                                  const std::atomic<bool>* cancel) {
        return (*first_runner)(download_options, progress, cancel);
    };
    first.now = [&] { return next_clock(clock); };
    auto manager = std::make_unique<DownloadManager>(std::move(first));
    ASSERT_TRUE(manager->start().ok());
    ASSERT_TRUE(wait_all_terminal_yield(*manager, kWatchdog));
    manager->stop();
    manager.reset();

    std::vector<JobId> ids;
    std::map<JobId, std::uint64_t> id_keys;
    std::map<JobId, std::string> content_hashes;
    for (const SetupJob& job : jobs) {
        ids.push_back(job.id);
        id_keys[job.id] = job.key;
    }
    const InvariantReport before = check_final_invariants(db_utf8, ids, id_keys);
    ASSERT_TRUE(before.violations.empty()) << join_violations(before.violations);
    ASSERT_EQ(before.completed, 2);
    const std::vector<DownloadJob> rows_before = load_all_jobs(db_utf8);
    ASSERT_EQ(rows_before.size(), 2U);
    for (const DownloadJob& row : rows_before) {
        content_hashes[row.id] = read_file_utf8(row.output_path);
    }
    std::map<JobId, int> logs_before;
    {
        std::unique_ptr<Database> database;
        ASSERT_TRUE(Database::open(db_utf8, database).ok());
        bool ok = false;
        logs_before = completed_log_counts(*database, ok);
        ASSERT_TRUE(ok);
    }

    // A second manager start (the recovery path) must not run anything or change the rows.
    for (int repeat = 0; repeat < 2; ++repeat) {
        std::atomic<int> invocations{0};
        auto recovery_runner =
            std::make_shared<FakeRunner>(runner_options, std::make_shared<FakeRunnerLog>());
        ManagerOptions second;
        second.db_path = db_utf8;
        second.max_concurrent = 1;
        second.options_provider = fake_download_options;
        second.runner = [recovery_runner, &invocations](const DownloadOptions& download_options,
                                                        const ProgressCallback& progress,
                                                        const std::atomic<bool>* cancel) {
            invocations.fetch_add(1);
            return (*recovery_runner)(download_options, progress, cancel);
        };
        second.now = [&] { return next_clock(clock); };
        auto recovering = std::make_unique<DownloadManager>(std::move(second));
        ASSERT_TRUE(recovering->start().ok());
        recovering->stop();
        recovering.reset();
        EXPECT_EQ(invocations.load(), 0);
    }

    const std::vector<DownloadJob> rows_after = load_all_jobs(db_utf8);
    ASSERT_EQ(rows_after.size(), rows_before.size());
    for (std::size_t index = 0; index < rows_after.size(); ++index) {
        EXPECT_EQ(rows_after[index].id, rows_before[index].id);
        EXPECT_EQ(rows_after[index].state, rows_before[index].state);
        EXPECT_EQ(rows_after[index].updated_at_ms, rows_before[index].updated_at_ms);
        EXPECT_EQ(rows_after[index].error_code, rows_before[index].error_code);
        EXPECT_EQ(rows_after[index].error_message, rows_before[index].error_message);
        EXPECT_EQ(read_file_utf8(rows_after[index].output_path),
                  content_hashes[rows_after[index].id]);
    }
    {
        std::unique_ptr<Database> database;
        ASSERT_TRUE(Database::open(db_utf8, database).ok());
        bool ok = false;
        const std::map<JobId, int> logs_after = completed_log_counts(*database, ok);
        ASSERT_TRUE(ok);
        EXPECT_EQ(logs_after, logs_before);
    }
    const InvariantReport after = check_final_invariants(db_utf8, ids, id_keys);
    EXPECT_TRUE(after.violations.empty()) << join_violations(after.violations);
}

// ---------------------------------------------------------------------------------------------
// Seeded random crash-recovery property test

enum class CrashKind : int {
    before_start = 0,
    mid_download = 1,
    after_complete_before_db_update = 2,
    during_db_update_pre = 3,
    during_db_update_post = 4,
};

const char* crash_kind_name(CrashKind kind) {
    switch (kind) {
    case CrashKind::before_start:
        return "before_start";
    case CrashKind::mid_download:
        return "mid_download";
    case CrashKind::after_complete_before_db_update:
        return "after_complete_before_db_update";
    case CrashKind::during_db_update_pre:
        return "during_db_update_pre";
    case CrashKind::during_db_update_post:
        return "during_db_update_post";
    }
    return "unknown";
}

// Runs one randomized crash round and leaves the snapshot at snapshot_db. The helper owns all
// callbacks and stops/joins the manager before local state is destroyed.
bool run_property_crash_round(CrashKind kind,
                              const std::string& current_db,
                              const std::string& snapshot_db,
                              const FakeRunnerOptions& base_options,
                              std::string& error,
                              int& manager_invocations) {
    auto log = std::make_shared<FakeRunnerLog>();
    auto clock = std::make_shared<std::atomic<std::int64_t>>(kClockBaseMs);
    auto gate = std::make_shared<WorkerSnapshotGate>();
    gate->set_destination(snapshot_db);
    DuringMode during_mode = DuringMode::none;
    if (kind == CrashKind::during_db_update_pre) {
        during_mode = DuringMode::pre_commit;
    } else if (kind == CrashKind::during_db_update_post) {
        during_mode = DuringMode::post_commit;
    }
    auto during = std::make_shared<DuringUpdateHook>(during_mode, current_db, snapshot_db);
    auto invocations = std::make_shared<std::atomic<int>>(0);
    FakeRunnerOptions runner_options = base_options;
    std::atomic<bool> claimed{false};
    if (kind == CrashKind::mid_download) {
        runner_options.on_injection = [gate, &claimed](const FakeInjectionContext& context) {
            if (context.point == InjectionPoint::mid_download && context.chunk_index >= 0 &&
                !claimed.exchange(true)) {
                gate->wait_for_snapshot(context.abort, true);
            }
        };
    } else if (kind == CrashKind::after_complete_before_db_update) {
        runner_options.on_injection = [gate, &claimed](const FakeInjectionContext& context) {
            if (context.point == InjectionPoint::after_complete_before_db_update &&
                !claimed.exchange(true)) {
                gate->wait_for_snapshot(context.abort, false);
            }
        };
    }
    auto runner = std::make_shared<FakeRunner>(runner_options, log);
    std::atomic<bool> before_claimed{false};
    SnapshotResult before_snapshot;

    struct BeforeStartCrash {};

    std::mutex before_mutex;

    ManagerOptions options;
    options.db_path = current_db;
    options.max_concurrent = 1;
    options.options_provider = [&](const DownloadJob& job) -> DownloadOptions {
        if (kind == CrashKind::before_start && !before_claimed.exchange(true)) {
            std::lock_guard lock(before_mutex);
            before_snapshot = copy_database_snapshot(current_db, snapshot_db);
            throw BeforeStartCrash{};
        }
        return fake_download_options(job);
    };
    options.runner = [runner, during, invocations](const DownloadOptions& download_options,
                                                   const ProgressCallback& progress,
                                                   const std::atomic<bool>* cancel) {
        invocations->fetch_add(1);
        DownloadSummary summary = (*runner)(download_options, progress, cancel);
        during->mark_runner_returned();
        return summary;
    };
    options.now = [gate, during, &current_db, clock] {
        static_cast<void>(gate->snapshot_if_requested(current_db));
        static_cast<void>(during->on_manager_now());
        return next_clock(clock);
    };

    auto manager = std::make_unique<DownloadManager>(std::move(options));
    const DbResult started = manager->start();
    bool ok = true;
    if (kind == CrashKind::before_start) {
        if (started.ok()) {
            error = "before_start crash manager start unexpectedly succeeded";
            ok = false;
        }
        if (!before_claimed.load()) {
            error = "before_start options_provider never ran";
            ok = false;
        }
        {
            std::lock_guard lock(before_mutex);
            if (!before_snapshot.ok) {
                error = "before_start snapshot failed: " + before_snapshot.error;
                ok = false;
            }
        }
    } else {
        if (!started.ok()) {
            error = "crash manager start failed: " + started.error().message;
            ok = false;
        } else if (kind == CrashKind::mid_download ||
                   kind == CrashKind::after_complete_before_db_update) {
            if (!gate->wait_requested(kWatchdog)) {
                error = std::string(crash_kind_name(kind)) + " injection never fired";
                ok = false;
            } else {
                static_cast<void>(manager->set_job_rate(0, 0));
                if (!gate->wait_done(kWatchdog)) {
                    error = "snapshot never completed";
                    ok = false;
                } else if (!gate->ok()) {
                    error = "snapshot failed: " + gate->error();
                    ok = false;
                }
            }
        } else if (kind == CrashKind::during_db_update_pre) {
            if (!during->wait_snap_done(kWatchdog)) {
                error = "pre-commit snapshot never taken";
                ok = false;
            } else if (!during->ok()) {
                error = "pre-commit snapshot failed: " + during->error();
                ok = false;
            }
        } else {
            if (!during->wait_pre_seen(kWatchdog)) {
                error = "post-commit pre boundary never observed";
                ok = false;
            } else {
                static_cast<void>(manager->set_job_rate(0, 0));
                if (!during->wait_snap_done(kWatchdog)) {
                    error = "post-commit snapshot never taken";
                    ok = false;
                } else if (!during->ok()) {
                    error = "post-commit snapshot failed: " + during->error();
                    ok = false;
                }
            }
        }
    }
    manager->stop();
    manager.reset();
    manager_invocations = invocations->load();
    return ok;
}

class CrashPropertyRun {
public:
    CrashPropertyRun(int seed_index, const std::filesystem::path& root)
        : seed_(0x9F3C0000ULL + static_cast<std::uint64_t>(seed_index) * 1'000'003ULL),
          runner_seed_(0x51F3B000ULL + static_cast<std::uint64_t>(seed_index) * 7919ULL),
          root_(root), rng_(seed_) {}

    bool execute(std::string& error) {
        threads_before_ = current_process_thread_count();
        if (!prepare_jobs(error)) {
            return false;
        }
        const int rounds = rng_.range(3, 5);
        for (int round = 0; round < rounds; ++round) {
            const std::vector<DownloadJob> rows = load_all_jobs(current_db_);
            std::vector<DownloadJob> runnable;
            for (const DownloadJob& row : rows) {
                if (!simulation_terminal(row.state)) {
                    runnable.push_back(row);
                }
            }
            if (runnable.empty()) {
                break;
            }
            CrashKind kind = static_cast<CrashKind>(rng_.range(0, 4));
            if (kind == CrashKind::mid_download && !has_mid_download_runnable(runnable)) {
                kind = CrashKind::before_start;
            }
            if (kind == CrashKind::after_complete_before_db_update &&
                !has_success_runnable(runnable)) {
                kind = CrashKind::before_start;
            }
            const std::string snapshot_db =
                path_str(root_ / ("snap-" + std::to_string(round)) / "queue.db");
            std::error_code ec;
            std::filesystem::create_directories(path_from_utf8(snapshot_db).parent_path(), ec);
            int invocations = 0;
            std::string round_error;
            if (!run_property_crash_round(kind,
                                          current_db_,
                                          snapshot_db,
                                          base_runner_options(),
                                          round_error,
                                          invocations)) {
                error = "round " + std::to_string(round) + " (" + crash_kind_name(kind) +
                        "): " + round_error;
                return false;
            }
            std::string integrity_error;
            if (!database_integrity_ok(snapshot_db, integrity_error)) {
                error =
                    "round " + std::to_string(round) + " snapshot integrity: " + integrity_error;
                return false;
            }
            ++crashes_;
            ++rounds_run_;
            kind_counts_[static_cast<std::size_t>(kind)] += 1;
            invocations_total_ += invocations;
            current_db_ = snapshot_db;
        }

        // Final recovery on the last snapshot (or the untouched database) drains every job.
        if (!run_final_recovery(error)) {
            return false;
        }
        if (!verify_final(error)) {
            return false;
        }
        if (!verify_idempotent_second_recovery(error)) {
            return false;
        }
        if (!verify_single_completed_logs(error)) {
            return false;
        }
        const std::size_t threads_after = current_process_thread_count();
        if (threads_after != threads_before_) {
            error = "thread count changed: before=" + std::to_string(threads_before_) +
                    " after=" + std::to_string(threads_after);
            return false;
        }
        return true;
    }

    void print_summary() const {
        std::cout << "[S9f3-PROP] seed=" << seed_ << " runner_seed=" << runner_seed_
                  << " rounds=" << rounds_run_ << " crashes=" << crashes_
                  << " invocations=" << invocations_total_ << " completed=" << completed_
                  << " failed=" << failed_ << " cancelled=" << cancelled_ << " kinds=[";
        for (std::size_t index = 0; index < kind_counts_.size(); ++index) {
            if (index != 0) {
                std::cout << ",";
            }
            std::cout << crash_kind_name(static_cast<CrashKind>(index)) << ":"
                      << kind_counts_[index];
        }
        std::cout << "]" << std::endl;
    }

private:
    FakeRunnerOptions base_runner_options() const {
        FakeRunnerOptions options;
        options.seed = runner_seed_;
        options.min_chunks = 2;
        options.max_chunks = 4;
        return options;
    }

    bool prepare_jobs(std::string& error) {
        const std::filesystem::path live_dir = root_ / "live";
        std::error_code ec;
        std::filesystem::create_directories(live_dir, ec);
        current_db_ = path_str(live_dir / "queue.db");
        const int job_count = rng_.range(4, 8);
        std::vector<int> priorities;
        priorities.reserve(static_cast<std::size_t>(job_count));
        for (int index = 0; index < job_count; ++index) {
            priorities.push_back(rng_.range(0, 2));
        }
        const std::vector<SetupJob> jobs =
            create_queued_jobs(root_, current_db_, job_count, [&](int index) {
                return priorities[static_cast<std::size_t>(index)];
            });
        if (static_cast<int>(jobs.size()) != job_count) {
            error = "failed to create all jobs";
            return false;
        }
        for (const SetupJob& job : jobs) {
            added_ids_.push_back(job.id);
            id_keys_[job.id] = job.key;
        }
        return true;
    }

    bool has_success_runnable(const std::vector<DownloadJob>& runnable) const {
        const FakeRunnerOptions options = base_runner_options();
        for (const DownloadJob& job : runnable) {
            const auto key = fake_job_key_from_url(job.url);
            if (key.has_value() &&
                fake_job_plan(runner_seed_, *key, options).outcome == FakeOutcome::success) {
                return true;
            }
        }
        return false;
    }

    // A mid-download injection only fires when a success job actually writes the midpoint chunk.
    // A job whose output is already complete takes the "already-complete" shortcut, and a resumed
    // job whose sidecar is past the midpoint skips that chunk, so neither fires it again.
    bool has_mid_download_runnable(const std::vector<DownloadJob>& runnable) const {
        const FakeRunnerOptions options = base_runner_options();
        for (const DownloadJob& job : runnable) {
            const auto key = fake_job_key_from_url(job.url);
            if (!key.has_value()) {
                continue;
            }
            const FakeRunnerPlan plan = fake_job_plan(runner_seed_, *key, options);
            if (plan.outcome != FakeOutcome::success) {
                continue;
            }
            const std::string content = fake_content(*key);
            const std::int64_t total = static_cast<std::int64_t>(content.size());
            const std::filesystem::path output = path_from_utf8(job.output_path);
            if (std::filesystem::exists(output) && read_file_utf8(job.output_path) == content) {
                continue;
            }
            std::int64_t offset = 0;
            const std::filesystem::path sidecar =
                path_from_utf8(flowget::resume_sidecar_path(job.output_path));
            if (std::filesystem::exists(sidecar)) {
                const flowget::ResumeParseResult parsed = flowget::parse_resume_state(
                    read_file_utf8(flowget::resume_sidecar_path(job.output_path)));
                if (parsed.ok() && parsed.state.url == job.url &&
                    flowget::has_resume_validator(parsed.state) &&
                    parsed.state.total_bytes == total) {
                    const std::int64_t done = parsed.state.bytes_done();
                    if (done > 0 && done < total) {
                        const std::string existing = read_file_utf8(job.output_path);
                        if (static_cast<std::int64_t>(existing.size()) >= done &&
                            existing.compare(0,
                                             static_cast<std::size_t>(done),
                                             content,
                                             0,
                                             static_cast<std::size_t>(done)) == 0) {
                            offset = done;
                        }
                    }
                }
            }
            if (plan.chunk_count <= 1) {
                if (offset < total) {
                    return true;
                }
                continue;
            }
            const int midpoint = plan.chunk_count / 2 - 1;
            const std::int64_t midpoint_end =
                total * static_cast<std::int64_t>(midpoint + 1) / plan.chunk_count;
            if (midpoint_end > offset) {
                return true;
            }
        }
        return false;
    }

    bool run_final_recovery(std::string& error) {
        auto log = std::make_shared<FakeRunnerLog>();
        auto runner = std::make_shared<FakeRunner>(base_runner_options(), log);
        auto clock = std::make_shared<std::atomic<std::int64_t>>(kClockBaseMs);
        ManagerOptions options;
        options.db_path = current_db_;
        options.max_concurrent = 1;
        options.options_provider = fake_download_options;
        options.runner = [runner](const DownloadOptions& download_options,
                                  const ProgressCallback& progress,
                                  const std::atomic<bool>* cancel) {
            return (*runner)(download_options, progress, cancel);
        };
        options.now = [&] { return next_clock(clock); };
        auto manager = std::make_unique<DownloadManager>(std::move(options));
        const DbResult started = manager->start();
        if (!started.ok()) {
            error = "final recovery start failed: " + started.error().message;
            return false;
        }
        if (!wait_all_terminal_yield(*manager, std::chrono::seconds{60})) {
            error = "final recovery did not reach terminal states";
            return false;
        }
        manager->stop();
        manager.reset();
        return true;
    }

    bool verify_final(std::string& error) {
        const InvariantReport report = check_final_invariants(current_db_, added_ids_, id_keys_);
        if (!report.violations.empty()) {
            error = "final invariants: " + join_violations(report.violations);
            return false;
        }
        completed_ = report.completed;
        failed_ = report.failed;
        cancelled_ = report.cancelled;
        return true;
    }

    bool verify_idempotent_second_recovery(std::string& error) {
        const std::vector<DownloadJob> rows_before = load_all_jobs(current_db_);
        std::map<JobId, std::string> hashes;
        for (const DownloadJob& row : rows_before) {
            hashes[row.id] = read_file_utf8(row.output_path);
        }
        std::map<JobId, int> logs_before;
        {
            std::unique_ptr<Database> database;
            const DbResult opened = Database::open(current_db_, database);
            if (!opened.ok()) {
                error = "idempotence open failed: " + opened.error().message;
                return false;
            }
            bool ok = false;
            logs_before = completed_log_counts(*database, ok);
            if (!ok) {
                error = "idempotence log query failed";
                return false;
            }
        }
        std::atomic<int> invocations{0};
        auto runner =
            std::make_shared<FakeRunner>(base_runner_options(), std::make_shared<FakeRunnerLog>());
        auto clock = std::make_shared<std::atomic<std::int64_t>>(kClockBaseMs);
        ManagerOptions options;
        options.db_path = current_db_;
        options.max_concurrent = 1;
        options.options_provider = fake_download_options;
        options.runner = [runner, &invocations](const DownloadOptions& download_options,
                                                const ProgressCallback& progress,
                                                const std::atomic<bool>* cancel) {
            invocations.fetch_add(1);
            return (*runner)(download_options, progress, cancel);
        };
        options.now = [&] { return next_clock(clock); };
        auto recovering = std::make_unique<DownloadManager>(std::move(options));
        const DbResult started = recovering->start();
        if (!started.ok()) {
            error = "idempotent recovery start failed: " + started.error().message;
            return false;
        }
        recovering->stop();
        recovering.reset();
        if (invocations.load() != 0) {
            error = "second recovery invoked the runner " + std::to_string(invocations.load()) +
                    " time(s)";
            return false;
        }
        const std::vector<DownloadJob> rows_after = load_all_jobs(current_db_);
        if (rows_after.size() != rows_before.size()) {
            error = "second recovery changed the row count";
            return false;
        }
        for (std::size_t index = 0; index < rows_after.size(); ++index) {
            if (rows_after[index].id != rows_before[index].id ||
                rows_after[index].state != rows_before[index].state ||
                rows_after[index].updated_at_ms != rows_before[index].updated_at_ms ||
                rows_after[index].error_code != rows_before[index].error_code ||
                rows_after[index].error_message != rows_before[index].error_message) {
                error = "second recovery changed job row " + std::to_string(rows_after[index].id);
                return false;
            }
            if (read_file_utf8(rows_after[index].output_path) != hashes[rows_after[index].id]) {
                error =
                    "second recovery changed output of job " + std::to_string(rows_after[index].id);
                return false;
            }
        }
        {
            std::unique_ptr<Database> database;
            const DbResult opened = Database::open(current_db_, database);
            if (!opened.ok()) {
                error = "idempotence reopen failed: " + opened.error().message;
                return false;
            }
            bool ok = false;
            const std::map<JobId, int> logs_after = completed_log_counts(*database, ok);
            if (!ok || logs_after != logs_before) {
                error = "second recovery changed completed log counts";
                return false;
            }
        }
        return true;
    }

    bool verify_single_completed_logs(std::string& error) {
        std::unique_ptr<Database> database;
        const DbResult opened = Database::open(current_db_, database);
        if (!opened.ok()) {
            error = "log verify open failed: " + opened.error().message;
            return false;
        }
        bool ok = false;
        const std::map<JobId, int> counts = completed_log_counts(*database, ok);
        if (!ok) {
            error = "log verify query failed";
            return false;
        }
        for (const auto& [id, count] : counts) {
            static_cast<void>(id);
            if (count > 1) {
                error =
                    "job " + std::to_string(id) + " completed " + std::to_string(count) + " times";
                return false;
            }
        }
        return true;
    }

    std::uint64_t seed_ = 0;
    std::uint64_t runner_seed_ = 0;
    std::filesystem::path root_;
    SeededRng rng_;
    std::size_t threads_before_ = 0;
    std::string current_db_;
    std::vector<JobId> added_ids_;
    std::map<JobId, std::uint64_t> id_keys_;
    int crashes_ = 0;
    int rounds_run_ = 0;
    int invocations_total_ = 0;
    int completed_ = 0;
    int failed_ = 0;
    int cancelled_ = 0;
    std::array<int, 5> kind_counts_{};
};

TEST(CrashRecoveryProperty, RandomCrashSequenceRecoversWithInvariants) {
    const int seed_count = simulation_seed_count();
    int runs = 0;
    for (int seed_index = 0; seed_index < seed_count; ++seed_index) {
        TempDir temp;
        CrashPropertyRun run(seed_index, temp.path());
        std::string error;
        const bool ok = run.execute(error);
        run.print_summary();
        SCOPED_TRACE(testing::Message() << "crash seed_index=" << seed_index);
        EXPECT_TRUE(ok) << error;
        ++runs;
    }
    EXPECT_EQ(runs, seed_count);
}

} // namespace
