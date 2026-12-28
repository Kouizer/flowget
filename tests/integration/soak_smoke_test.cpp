// Real-process soak harness tests: flowget_soak_server and flowget_soak run as child processes,
// exactly as the supervisor will start them. The smoke test is event-based (--jobs 150), so it has
// no fixed duration and works on a console-less CI runner.

#include "support/child_process.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <sqlite3.h>

namespace {

using flowget::test::ChildProcess;
using flowget::test::TempDir;

constexpr const char* kJobsHeader =
    "job_id,behavior,size_bytes,final_state,hash_result,completed_log_count,attempts,"
    "finished_wall_ms";
constexpr const char* kSamplesHeader =
    "wall_ms,mono_ms,period_ms,phase,kind,incarnation,seq,mem_bytes,working_set_bytes,"
    "rss_anon_bytes,handle_count,threads_raw,threads_filtered,db_bytes,wal_bytes,queued,running,"
    "paused,completed_total,failed_total,cancelled_total,tracked_jobs,max_concurrent,integrity,"
    "gap,suspend,lock_ms,lock_free,orphans";
constexpr const char* kIntentsHeader = "job_id,size_bytes,behavior,wall_ms";

std::filesystem::path soak_exe() {
    return flowget::test::from_utf8(FLOWGET_SOAK_PATH);
}

std::filesystem::path soak_server_exe() {
    return flowget::test::from_utf8(FLOWGET_SOAK_SERVER_PATH);
}

std::vector<std::string> split_csv(const std::string& line) {
    std::vector<std::string> cells;
    std::string cell;
    for (const char character : line) {
        if (character == ',') {
            cells.push_back(cell);
            cell.clear();
        } else {
            cell.push_back(character);
        }
    }
    cells.push_back(cell);
    return cells;
}

std::string join_csv(const std::vector<std::string>& cells) {
    std::string line;
    for (std::size_t index = 0; index < cells.size(); ++index) {
        if (index > 0) {
            line.push_back(',');
        }
        line += cells[index];
    }
    return line;
}

std::vector<std::vector<std::string>> read_csv(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::vector<std::vector<std::string>> rows;
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        rows.push_back(split_csv(line));
    }
    return rows;
}

std::int64_t parse_i64(const std::string& text) {
    std::int64_t value = 0;
    bool negative = false;
    std::size_t index = 0;
    if (!text.empty() && text[0] == '-') {
        negative = true;
        index = 1;
    }
    for (; index < text.size(); ++index) {
        const char character = text[index];
        if (character < '0' || character > '9') {
            return negative ? -value : value;
        }
        value = value * 10 + (character - '0');
    }
    return negative ? -value : value;
}

struct JobRow {
    std::int64_t id = 0;
    std::string behavior;
    std::int64_t size = 0;
    std::string state;
    std::string hash;
    std::int64_t completed_logs = 0;
    std::int64_t attempts = 0;
    std::int64_t finished_ms = 0;
};

std::vector<JobRow> parse_jobs(const std::filesystem::path& path) {
    const auto raw = read_csv(path);
    std::vector<JobRow> jobs;
    for (std::size_t index = 1; index < raw.size(); ++index) {
        const auto& cells = raw[index];
        if (cells.size() != 8U) {
            continue;
        }
        JobRow job;
        job.id = parse_i64(cells[0]);
        job.behavior = cells[1];
        job.size = parse_i64(cells[2]);
        job.state = cells[3];
        job.hash = cells[4];
        job.completed_logs = parse_i64(cells[5]);
        job.attempts = parse_i64(cells[6]);
        job.finished_ms = parse_i64(cells[7]);
        jobs.push_back(std::move(job));
    }
    return jobs;
}

// Column indexes of samples.csv (see the sampler header). Empty trailing columns are preserved
// (lock_free and orphans are empty on non-final rows).
constexpr int kColPhase = 3;
constexpr int kColKind = 4;
constexpr int kColIncarnation = 5;
constexpr int kColMemBytes = 7;
constexpr int kColRunning = 16;
constexpr int kColTracked = 21;
constexpr int kColIntegrity = 23;
constexpr int kColLockMs = 26;
constexpr int kColLockFree = 27;
constexpr int kColOrphans = 28;

bool contains_secret(const std::string& text) {
    return text.find("S3CR3T-xyz") != std::string::npos;
}

bool scan_directory_for_secret(const std::filesystem::path& directory, std::string& where) {
    std::error_code error;
    if (!std::filesystem::exists(directory, error)) {
        return true;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             directory, std::filesystem::directory_options::skip_permission_denied, error)) {
        if (!entry.is_regular_file(error)) {
            continue;
        }
        const std::string content = flowget::test::read_text_file(entry.path());
        if (contains_secret(content)) {
            where = entry.path().string();
            return false;
        }
    }
    return true;
}

bool scan_db_log_events_for_secret(const std::filesystem::path& db_path, std::string& where) {
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(
            flowget::test::utf8_path(db_path).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) !=
        SQLITE_OK) {
        if (db != nullptr) {
            sqlite3_close(db);
        }
        return false;
    }
    sqlite3_busy_timeout(db, 5000);
    sqlite3_stmt* statement = nullptr;
    bool ok = true;
    if (sqlite3_prepare_v2(db, "SELECT message FROM log_events;", -1, &statement, nullptr) !=
        SQLITE_OK) {
        ok = false;
    } else {
        while (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* text = sqlite3_column_text(statement, 0);
            if (text != nullptr && contains_secret(reinterpret_cast<const char*>(text))) {
                where = "log_events.message";
                ok = false;
                break;
            }
        }
        sqlite3_finalize(statement);
    }
    sqlite3_close(db);
    return ok;
}

std::int64_t count_job_headers(const std::filesystem::path& db_path, const char* name) {
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(
            flowget::test::utf8_path(db_path).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) !=
        SQLITE_OK) {
        if (db != nullptr) {
            sqlite3_close(db);
        }
        return -1;
    }
    sqlite3_busy_timeout(db, 5000);
    sqlite3_stmt* statement = nullptr;
    std::int64_t count = -1;
    if (sqlite3_prepare_v2(
            db, "SELECT COUNT(*) FROM job_headers WHERE name = ?1;", -1, &statement, nullptr) ==
        SQLITE_OK) {
        sqlite3_bind_text(statement, 1, name, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(statement) == SQLITE_ROW) {
            count = sqlite3_column_int64(statement, 0);
        }
    }
    if (statement != nullptr) {
        sqlite3_finalize(statement);
    }
    sqlite3_close(db);
    return count;
}

struct HarnessRun {
    bool exited = false;
    int exit_code = -1;
    std::string out;
    std::string err;
    std::string start_error;
};

HarnessRun run_harness_sync(const std::vector<std::string>& arguments,
                            const std::filesystem::path& stdout_path,
                            const std::filesystem::path& stderr_path,
                            std::chrono::seconds timeout) {
    HarnessRun result;
    ChildProcess process;
    if (!process.start_program(
            soak_exe(), arguments, stdout_path, stderr_path, true, result.start_error)) {
        return result;
    }
    result.exited = process.wait(timeout, result.exit_code);
    if (!result.exited) {
        std::string kill_error;
        static_cast<void>(process.kill(kill_error));
        result.start_error = "harness timed out";
    }
    result.out = flowget::test::read_text_file(stdout_path);
    result.err = flowget::test::read_text_file(stderr_path);
    return result;
}

bool wait_for_jobs_rows(const std::filesystem::path& jobs_path,
                        std::size_t minimum_rows,
                        ChildProcess& child,
                        std::chrono::seconds timeout,
                        std::string& error) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        int exit_code = 0;
        if (child.try_wait(exit_code)) {
            error = "harness exited before reaching " + std::to_string(minimum_rows) +
                    " jobs.csv rows (exit " + std::to_string(exit_code) + ")";
            return false;
        }
        const auto rows = read_csv(jobs_path);
        if (rows.size() > minimum_rows) { // header + minimum_rows data rows
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    error = "timed out waiting for jobs.csv rows";
    return false;
}

class SoakSmoke : public ::testing::Test {
protected:
    void SetUp() override {
        server_out_ = temp_.path() / "server";
        server_stdout_ = temp_.path() / "server.stdout.txt";
        server_stderr_ = temp_.path() / "server.stderr.txt";
        server_ = std::make_unique<ChildProcess>();
        std::string error;
        ASSERT_TRUE(server_->start_program(
            soak_server_exe(),
            {"--out", flowget::test::to_utf8(server_out_), "--sample-sec", "2"},
            server_stdout_,
            server_stderr_,
            true,
            error))
            << error;
        ASSERT_TRUE(flowget::test::wait_for_output(
            server_stdout_, "SOAK_SERVER_READY", *server_, std::chrono::seconds{10}, error))
            << error << ": " << flowget::test::read_text_file(server_stderr_);
        const std::string port_text =
            flowget::test::read_text_file(server_out_ / "server_port.txt");
        int port = 0;
        for (const char character : port_text) {
            if (character >= '0' && character <= '9') {
                port = port * 10 + (character - '0');
            }
        }
        ASSERT_GT(port, 0);
        server_url_ = "http://127.0.0.1:" + std::to_string(port);
    }

    void TearDown() override {
        if (server_ != nullptr && server_->pid() != 0) {
            std::string error;
            static_cast<void>(server_->kill(error));
        }
        server_.reset();
    }

    TempDir temp_;
    std::filesystem::path server_out_;
    std::filesystem::path server_stdout_;
    std::filesystem::path server_stderr_;
    std::unique_ptr<ChildProcess> server_;
    std::string server_url_;
};

TEST_F(SoakSmoke, Jobs150) {
    const std::filesystem::path out = temp_.path() / "run";
    const std::filesystem::path db = temp_.path() / "queue.db";
    const std::filesystem::path stdout_path = temp_.path() / "harness.stdout.txt";
    const std::filesystem::path stderr_path = temp_.path() / "harness.stderr.txt";
    const auto run = run_harness_sync({"--db",
                                       flowget::test::to_utf8(db),
                                       "--out",
                                       flowget::test::to_utf8(out),
                                       "--server",
                                       server_url_,
                                       "--seed",
                                       "11",
                                       "--phase",
                                       "steady",
                                       "--jobs",
                                       "150",
                                       "--sample-sec",
                                       "0.2",
                                       "--max-concurrent",
                                       "4"},
                                      stdout_path,
                                      stderr_path,
                                      std::chrono::seconds{240});
    ASSERT_TRUE(run.exited) << run.start_error;
    EXPECT_EQ(run.exit_code, 0) << run.err;
    EXPECT_FALSE(contains_secret(run.out));
    EXPECT_FALSE(contains_secret(run.err));

    const auto raw_jobs = read_csv(out / "jobs.csv");
    ASSERT_FALSE(raw_jobs.empty());
    ASSERT_EQ(raw_jobs[0].size(), 8U);
    EXPECT_EQ(join_csv(raw_jobs[0]), kJobsHeader);
    const auto raw_intents = read_csv(out / "intents.csv");
    ASSERT_FALSE(raw_intents.empty());
    EXPECT_EQ(join_csv(raw_intents[0]), kIntentsHeader);
    const std::vector<JobRow> jobs = parse_jobs(out / "jobs.csv");
    ASSERT_EQ(jobs.size(), 150U);
    std::set<std::int64_t> ids;
    std::int64_t expected_failed = 0;
    std::int64_t completed = 0;
    std::int64_t cancelled = 0;
    std::int64_t removed = 0;
    for (const JobRow& job : jobs) {
        EXPECT_TRUE(ids.insert(job.id).second) << "duplicate job_id " << job.id;
        EXPECT_GT(job.size, 0);
        EXPECT_GT(job.finished_ms, 0);
        if (job.behavior == "notfound") {
            if (job.state == "failed") {
                ++expected_failed;
            } else {
                ADD_FAILURE() << "notfound job " << job.id << " ended as " << job.state;
            }
            EXPECT_EQ(job.hash, "skipped");
        } else if (job.state == "completed") {
            ++completed;
            EXPECT_EQ(job.hash, "ok") << "job " << job.id << " hash mismatch\n" << run.err;
            EXPECT_EQ(job.completed_logs, 1) << "job " << job.id;
            EXPECT_GE(job.attempts, 1) << "job " << job.id;
        } else if (job.state == "cancelled") {
            ++cancelled;
            EXPECT_EQ(job.hash, "skipped");
        } else if (job.state == "removed") {
            ++removed;
            EXPECT_EQ(job.hash, "skipped");
        } else {
            ADD_FAILURE() << "unexpected state " << job.state << " for job " << job.id
                          << " behavior " << job.behavior;
        }
    }
    EXPECT_EQ(completed + expected_failed + cancelled + removed, 150);
    EXPECT_GT(completed, 100);
    // jobs.csv carries the persistent soak id, not the SQLite rowid (which can be reused after a
    // remove); a clean --jobs 150 run therefore records exactly 1..150.
    for (std::int64_t expected_id = 1; expected_id <= 150; ++expected_id) {
        EXPECT_TRUE(ids.contains(expected_id)) << "missing soak job_id " << expected_id;
    }

    const auto raw_samples = read_csv(out / "samples.csv");
    ASSERT_GE(raw_samples.size(), 3U);
    ASSERT_EQ(raw_samples[0].size(), 29U);
    EXPECT_EQ(join_csv(raw_samples[0]), kSamplesHeader);
    EXPECT_GT(parse_i64(raw_samples[1][kColMemBytes]), 0);
    EXPECT_EQ(raw_samples[1][kColKind], "start");
    EXPECT_EQ(raw_samples[1][kColIncarnation], "1");
    EXPECT_FALSE(raw_samples[1][kColLockMs].empty());
    EXPECT_TRUE(std::any_of(raw_samples.begin() + 1, raw_samples.end(), [](const auto& row) {
        return row.size() == 29U && row[kColKind] == "periodic";
    }));
    const auto& final_row = raw_samples.back();
    ASSERT_EQ(final_row.size(), 29U);
    EXPECT_EQ(final_row[kColKind], "final");
    EXPECT_EQ(final_row[kColPhase], "steady");
    EXPECT_EQ(final_row[kColIntegrity], "ok");
    EXPECT_EQ(parse_i64(final_row[kColRunning]), 0);
    EXPECT_EQ(parse_i64(final_row[kColTracked]), 0);
    EXPECT_EQ(final_row[kColLockFree], "1");
    EXPECT_EQ(final_row[kColOrphans], "0");
    for (const auto& row : raw_samples) {
        if (row.size() == 29U && row[0] != "wall_ms") {
            EXPECT_EQ(row[kColPhase], "steady");
            EXPECT_NE(row[kColIntegrity], "fail");
        }
    }
    EXPECT_TRUE(std::filesystem::exists(out / "final.json"));

    // Secret regression: the 5% Authorization header must be present in job_headers but never in
    // the log events or any harness/server output.
    EXPECT_GT(count_job_headers(db, "authorization"), 0);
    std::string where;
    EXPECT_TRUE(scan_db_log_events_for_secret(db, where)) << where;
    EXPECT_TRUE(scan_directory_for_secret(out, where)) << where;
    EXPECT_TRUE(scan_directory_for_secret(server_out_, where)) << where;
    EXPECT_FALSE(contains_secret(flowget::test::read_text_file(server_stdout_)));
    EXPECT_FALSE(contains_secret(flowget::test::read_text_file(server_stderr_)));
}

TEST_F(SoakSmoke, PausedJobDoesNotBlockDrain) {
    // Regression: a pause issued right before a drain used to be missed by the cached job state,
    // leaving one job paused and the drain loop waiting forever.
    const std::filesystem::path out = temp_.path() / "drain_pause_run";
    const std::filesystem::path db = temp_.path() / "drain_pause.db";
    const auto run = run_harness_sync({"--db",
                                       flowget::test::to_utf8(db),
                                       "--out",
                                       flowget::test::to_utf8(out),
                                       "--server",
                                       server_url_,
                                       "--seed",
                                       "1",
                                       "--phase",
                                       "steady",
                                       "--duration-min",
                                       "0.05",
                                       "--sample-sec",
                                       "0.1",
                                       "--drain-every-min",
                                       "0.01",
                                       "--max-concurrent",
                                       "4",
                                       "--size-min-kib",
                                       "4",
                                       "--size-max-kib",
                                       "32"},
                                      temp_.path() / "drain_pause.stdout.txt",
                                      temp_.path() / "drain_pause.stderr.txt",
                                      std::chrono::seconds{120});
    ASSERT_TRUE(run.exited) << run.start_error;
    EXPECT_EQ(run.exit_code, 0) << run.err;
    const auto samples = read_csv(out / "samples.csv");
    const int quiescent =
        static_cast<int>(std::count_if(samples.begin(), samples.end(), [](const auto& row) {
            return row.size() == 29U && row[kColKind] == "quiescent";
        }));
    EXPECT_GE(quiescent, 2);
    const auto& final_row = samples.back();
    ASSERT_EQ(final_row.size(), 29U);
    EXPECT_EQ(final_row[kColKind], "final");
    EXPECT_EQ(parse_i64(final_row[kColRunning]), 0);
    EXPECT_EQ(parse_i64(final_row[kColTracked]), 0);
    EXPECT_EQ(final_row[kColLockFree], "1");
    EXPECT_EQ(final_row[kColOrphans], "0");
}

TEST_F(SoakSmoke, CorruptInjectionFlagsHashMismatch) {
    const std::filesystem::path out = temp_.path() / "corrupt_run";
    const std::filesystem::path db = temp_.path() / "corrupt.db";
    const auto run = run_harness_sync({"--db",
                                       flowget::test::to_utf8(db),
                                       "--out",
                                       flowget::test::to_utf8(out),
                                       "--server",
                                       server_url_,
                                       "--seed",
                                       "3",
                                       "--phase",
                                       "steady",
                                       "--jobs",
                                       "20",
                                       "--sample-sec",
                                       "0.2",
                                       "--max-concurrent",
                                       "2",
                                       "--inject-corrupt-every",
                                       "5",
                                       "--size-min-kib",
                                       "4",
                                       "--size-max-kib",
                                       "64"},
                                      temp_.path() / "corrupt.stdout.txt",
                                      temp_.path() / "corrupt.stderr.txt",
                                      std::chrono::seconds{120});
    ASSERT_TRUE(run.exited) << run.start_error;
    EXPECT_EQ(run.exit_code, 0) << run.err;
    const auto jobs = parse_jobs(out / "jobs.csv");
    ASSERT_EQ(jobs.size(), 20U);
    std::int64_t mismatches = 0;
    std::int64_t ok = 0;
    for (const JobRow& job : jobs) {
        if (job.state == "completed") {
            if (job.hash == "mismatch") {
                ++mismatches;
            } else if (job.hash == "ok") {
                ++ok;
            }
        }
    }
    EXPECT_GE(mismatches, 1);
    EXPECT_GE(ok, 1);
    EXPECT_GT(mismatches, 0) << "verifier must flag injected corruption";
}

TEST_F(SoakSmoke, ChaosRestartIncrementsIncarnationAndCompletesRows) {
    const std::filesystem::path out = temp_.path() / "chaos_run";
    const std::filesystem::path db = temp_.path() / "chaos.db";
    const std::string db_utf8 = flowget::test::to_utf8(db);
    const std::string out_utf8 = flowget::test::to_utf8(out);
    const std::filesystem::path first_stdout = temp_.path() / "first.stdout.txt";
    const std::filesystem::path first_stderr = temp_.path() / "first.stderr.txt";
    ChildProcess first;
    std::string error;
    ASSERT_TRUE(first.start_program(soak_exe(),
                                    {"--db",
                                     db_utf8,
                                     "--out",
                                     out_utf8,
                                     "--server",
                                     server_url_,
                                     "--seed",
                                     "7",
                                     "--phase",
                                     "chaos",
                                     "--duration-min",
                                     "5",
                                     "--sample-sec",
                                     "0.2",
                                     "--max-concurrent",
                                     "2",
                                     "--size-min-kib",
                                     "4",
                                     "--size-max-kib",
                                     "128"},
                                    first_stdout,
                                    first_stderr,
                                    true,
                                    error))
        << error;
    ASSERT_TRUE(wait_for_jobs_rows(out / "jobs.csv", 3U, first, std::chrono::seconds{30}, error))
        << error;
    ASSERT_TRUE(first.kill(error)) << error;

    const auto second = run_harness_sync({"--db",
                                          db_utf8,
                                          "--out",
                                          out_utf8,
                                          "--server",
                                          server_url_,
                                          "--seed",
                                          "7",
                                          "--phase",
                                          "chaos",
                                          "--jobs",
                                          "30",
                                          "--sample-sec",
                                          "0.2",
                                          "--max-concurrent",
                                          "2",
                                          "--size-min-kib",
                                          "4",
                                          "--size-max-kib",
                                          "128"},
                                         temp_.path() / "second.stdout.txt",
                                         temp_.path() / "second.stderr.txt",
                                         std::chrono::seconds{120});
    ASSERT_TRUE(second.exited) << second.start_error;
    EXPECT_EQ(second.exit_code, 0) << second.err;

    const auto jobs = parse_jobs(out / "jobs.csv");
    ASSERT_GE(jobs.size(), 30U);
    std::set<std::int64_t> ids;
    for (const JobRow& job : jobs) {
        EXPECT_TRUE(ids.insert(job.id).second) << "duplicate job_id " << job.id;
        if (job.behavior == "notfound") {
            EXPECT_EQ(job.state, "failed");
        } else if (job.state == "completed") {
            EXPECT_EQ(job.hash, "ok") << "job " << job.id;
            // A kill between the DB commit and the log line can legitimately drop one log row;
            // duplicates (>1) are the failure condition in analyzer criterion 4.
            EXPECT_LE(job.completed_logs, 1) << "job " << job.id;
        } else {
            EXPECT_TRUE(job.state == "cancelled" || job.state == "removed")
                << "unexpected state " << job.state << " for job " << job.id;
        }
    }

    const auto samples = read_csv(out / "samples.csv");
    ASSERT_GE(samples.size(), 3U);
    bool saw_incarnation_two_start = false;
    for (const auto& row : samples) {
        if (row.size() == 29U && row[kColKind] == "start" && row[kColIncarnation] == "2") {
            saw_incarnation_two_start = true;
            EXPECT_FALSE(row[kColLockMs].empty());
            EXPECT_LE(parse_i64(row[kColLockMs]), 2000);
        }
    }
    EXPECT_TRUE(saw_incarnation_two_start);
    const auto& final_row = samples.back();
    ASSERT_EQ(final_row.size(), 29U);
    EXPECT_EQ(final_row[kColKind], "final");
    EXPECT_EQ(final_row[kColIncarnation], "2");
    EXPECT_EQ(final_row[kColIntegrity], "ok");
    EXPECT_EQ(final_row[kColLockFree], "1");
    EXPECT_EQ(final_row[kColOrphans], "0");
    EXPECT_EQ(parse_i64(final_row[kColRunning]), 0);
    EXPECT_EQ(parse_i64(final_row[kColTracked]), 0);
}

} // namespace
