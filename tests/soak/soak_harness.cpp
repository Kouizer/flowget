#include "soak/soak_harness.h"

#include <flowget/db/database.h>
#include <flowget/download_job.h>
#include <flowget/download_manager.h>
#include <flowget/instance_lock.h>

#include "soak/soak_content.h"
#include "soak/soak_sampler.h"
#include "soak/soak_server.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <sqlite3.h>

namespace flowget::soak {
namespace {

constexpr const char* kJobsHeader =
    "job_id,behavior,size_bytes,final_state,hash_result,completed_log_count,attempts,"
    "finished_wall_ms";
constexpr const char* kIntentsHeader = "job_id,size_bytes,behavior,wall_ms";
constexpr const char* kFakeSecret = "S3CR3T-xyz";
constexpr std::int64_t kTerminalRowsKeep = 2000;
constexpr std::int64_t kControlHoldMs = 150;
constexpr int kPollMs = 5;

volatile std::sig_atomic_t g_harness_signal = 0;

// The engine keeps `failed` outside download_state_is_terminal because a failed job can be
// resumed by hand. For the soak workload a failed row is final: the server never recovers a 404.
bool harness_terminal(DownloadState state) {
    return state == DownloadState::completed || state == DownloadState::failed ||
           state == DownloadState::cancelled;
}

// Removes the output plus any resume sidecar/temp file of a finished job so a clean drain has no
// orphan files under work/.
void remove_job_artifacts(const std::string& output_path_utf8) {
    for (const char* suffix : {"", ".flowget", ".flowget.tmp"}) {
        std::error_code error;
        std::filesystem::remove(test::path_from_utf8(output_path_utf8 + suffix), error);
    }
}

void handle_harness_signal(int) {
    g_harness_signal = 1;
}

std::int64_t wall_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::int64_t mono_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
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

bool parse_i64(std::string_view text, std::int64_t& out) {
    if (text.empty()) {
        return false;
    }
    bool negative = false;
    std::size_t index = 0;
    if (text[0] == '-') {
        negative = true;
        index = 1;
        if (text.size() == 1) {
            return false;
        }
    }
    std::uint64_t value = 0;
    for (; index < text.size(); ++index) {
        const char character = text[index];
        if (character < '0' || character > '9') {
            return false;
        }
        const auto digit = static_cast<std::uint64_t>(character - '0');
        if (value > (static_cast<std::uint64_t>(INT64_MAX) - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
    }
    out = negative ? -static_cast<std::int64_t>(value) : static_cast<std::int64_t>(value);
    return true;
}

// Reads complete lines after dropping an unterminated trailing line left by a kill.
std::vector<std::string> read_and_prune_lines(const std::filesystem::path& path, bool& existed) {
    std::vector<std::string> lines;
    std::error_code error;
    existed = std::filesystem::exists(path, error) && !error;
    if (!existed) {
        return lines;
    }
    std::ifstream input(path, std::ios::binary);
    const std::string content{std::istreambuf_iterator<char>(input),
                              std::istreambuf_iterator<char>()};
    input.close();
    std::size_t good_end = content.size();
    if (!content.empty() && content.back() != '\n') {
        const std::size_t newline = content.rfind('\n');
        good_end = newline == std::string::npos ? 0U : newline + 1U;
        std::filesystem::resize_file(path, good_end, error);
        if (error) {
            return lines;
        }
    }
    std::size_t start = 0;
    while (start < good_end) {
        const std::size_t newline = content.find('\n', start);
        const std::size_t end =
            newline == std::string::npos || newline > good_end ? good_end : newline;
        std::string line = content.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            lines.push_back(std::move(line));
        }
        if (end >= good_end) {
            break;
        }
        start = newline + 1U;
    }
    return lines;
}

class ReadOnlyDb {
public:
    ReadOnlyDb() = default;

    ~ReadOnlyDb() {
        close();
    }

    ReadOnlyDb(const ReadOnlyDb&) = delete;
    ReadOnlyDb& operator=(const ReadOnlyDb&) = delete;

    bool open(const std::string& utf8_path, std::string& error) {
        const int code = sqlite3_open_v2(utf8_path.c_str(), &db_, SQLITE_OPEN_READONLY, nullptr);
        if (code != SQLITE_OK) {
            error = db_ != nullptr ? std::string(sqlite3_errmsg(db_)) : "sqlite open failed";
            close();
            return false;
        }
        sqlite3_busy_timeout(db_, 5000);
        return true;
    }

    void close() {
        if (db_ != nullptr) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
    }

    [[nodiscard]] bool integrity_ok() const {
        if (db_ == nullptr) {
            return false;
        }
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(db_, "PRAGMA integrity_check;", -1, &statement, nullptr) !=
            SQLITE_OK) {
            return false;
        }
        bool got_row = false;
        bool ok = true;
        int rows = 0;
        int code = SQLITE_ROW;
        while ((code = sqlite3_step(statement)) == SQLITE_ROW) {
            ++rows;
            got_row = true;
            const unsigned char* text = sqlite3_column_text(statement, 0);
            if (text == nullptr || std::string_view(reinterpret_cast<const char*>(text)) != "ok") {
                ok = false;
            }
        }
        sqlite3_finalize(statement);
        return code == SQLITE_DONE && got_row && ok && rows == 1;
    }

    struct Row {
        std::int64_t id = 0;
        std::string url;
        std::string output_path;
        int state = 0;
        std::int64_t updated_at = 0;
    };

    bool downloads(std::vector<Row>& out, std::string& error) const {
        out.clear();
        sqlite3_stmt* statement = nullptr;
        const char* sql =
            "SELECT id, url, output_path, state, updated_at FROM downloads ORDER BY id;";
        if (!prepare(sql, &statement, error)) {
            return false;
        }
        int code = SQLITE_ROW;
        while ((code = sqlite3_step(statement)) == SQLITE_ROW) {
            Row row;
            row.id = sqlite3_column_int64(statement, 0);
            const unsigned char* url = sqlite3_column_text(statement, 1);
            const unsigned char* path = sqlite3_column_text(statement, 2);
            row.url = url != nullptr ? reinterpret_cast<const char*>(url) : "";
            row.output_path = path != nullptr ? reinterpret_cast<const char*>(path) : "";
            row.state = sqlite3_column_int(statement, 3);
            row.updated_at = sqlite3_column_int64(statement, 4);
            out.push_back(std::move(row));
        }
        sqlite3_finalize(statement);
        if (code != SQLITE_DONE) {
            error = db_ != nullptr ? sqlite3_errmsg(db_) : "sqlite step failed";
            return false;
        }
        return true;
    }

    bool count_logs(std::int64_t job_id,
                    const char* sql,
                    std::int64_t& count,
                    std::string& error) const {
        count = 0;
        sqlite3_stmt* statement = nullptr;
        if (!prepare(sql, &statement, error)) {
            return false;
        }
        sqlite3_bind_int64(statement, 1, job_id);
        const int code = sqlite3_step(statement);
        if (code == SQLITE_ROW) {
            count = sqlite3_column_int64(statement, 0);
        }
        sqlite3_finalize(statement);
        if (code != SQLITE_ROW) {
            error = db_ != nullptr ? sqlite3_errmsg(db_) : "sqlite step failed";
            return false;
        }
        return true;
    }

    std::int64_t completed_log_count(std::int64_t job_id) const {
        std::int64_t count = 0;
        std::string error;
        if (!count_logs(job_id,
                        "SELECT COUNT(*) FROM log_events WHERE download_id = ?1 AND "
                        "message LIKE 'job completed:%';",
                        count,
                        error)) {
            return 0;
        }
        return count;
    }

    // The manager publishes the terminal snapshot just before it writes the "job completed" log
    // line, so a live completion may need a moment before the log row is visible to this reader.
    std::int64_t completed_log_count_when_visible(std::int64_t job_id) const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
        for (;;) {
            const std::int64_t count = completed_log_count(job_id);
            if (count > 0 || std::chrono::steady_clock::now() >= deadline) {
                return count;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
    }

    std::int64_t started_log_count(std::int64_t job_id) const {
        std::int64_t count = 0;
        std::string error;
        if (!count_logs(job_id,
                        "SELECT COUNT(*) FROM log_events WHERE download_id = ?1 AND "
                        "message = 'job started';",
                        count,
                        error)) {
            return 0;
        }
        return count;
    }

    std::int64_t terminal_count() const {
        sqlite3_stmt* statement = nullptr;
        std::string error;
        if (!prepare(
                "SELECT COUNT(*) FROM downloads WHERE state IN (3, 4, 5);", &statement, error)) {
            return 0;
        }
        std::int64_t count = 0;
        if (sqlite3_step(statement) == SQLITE_ROW) {
            count = sqlite3_column_int64(statement, 0);
        }
        sqlite3_finalize(statement);
        return count;
    }

    bool oldest_terminal_ids(std::int64_t limit,
                             std::vector<std::int64_t>& out,
                             std::string& error) const {
        out.clear();
        sqlite3_stmt* statement = nullptr;
        if (!prepare("SELECT id FROM downloads WHERE state IN (3, 4, 5) ORDER BY id ASC "
                     "LIMIT ?1;",
                     &statement,
                     error)) {
            return false;
        }
        sqlite3_bind_int64(statement, 1, limit);
        int code = SQLITE_ROW;
        while ((code = sqlite3_step(statement)) == SQLITE_ROW) {
            out.push_back(sqlite3_column_int64(statement, 0));
        }
        sqlite3_finalize(statement);
        if (code != SQLITE_DONE) {
            error = db_ != nullptr ? sqlite3_errmsg(db_) : "sqlite step failed";
            return false;
        }
        return true;
    }

private:
    bool prepare(const char* sql, sqlite3_stmt** statement, std::string& error) const {
        if (db_ == nullptr) {
            error = "read-only database is not open";
            return false;
        }
        if (sqlite3_prepare_v2(db_, sql, -1, statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db_);
            *statement = nullptr;
            return false;
        }
        return true;
    }

    sqlite3* db_ = nullptr;
};

struct Totals {
    std::int64_t completed = 0;
    std::int64_t failed = 0;
    std::int64_t cancelled = 0;
    std::int64_t removed = 0;
    std::int64_t hash_mismatches = 0;
};

struct Stats {
    std::int64_t queued = 0;
    std::int64_t running = 0;
    std::int64_t paused = 0;
    std::int64_t completed_total = 0;
    std::int64_t failed_total = 0;
    std::int64_t cancelled_total = 0;
    std::int64_t tracked_jobs = 0;
    std::int64_t max_concurrent = 0;
};

struct TrackedJob {
    SoakTarget target;
    std::string output_path;
    std::filesystem::path output_fs;
    int attempts = 0;
    DownloadState last_state = DownloadState::queued;
};

struct PendingIntent {
    std::int64_t job_id = 0;
    std::uint64_t size = 0;
    SoakBehavior behavior = SoakBehavior::ok;
    std::int64_t wall_ms = 0;
};

class Harness {
public:
    explicit Harness(HarnessOptions options) : options_(std::move(options)) {}

    int run(std::string& error);

private:
    bool prepare_output_files(std::string& error);
    bool reconcile(std::string& error);
    bool poll_tracked(std::string& error);
    bool handle_terminal(std::int64_t id, DownloadState state, std::string& error);
    bool record_completed(std::int64_t id,
                          TrackedJob& job,
                          std::int64_t finished_ms,
                          std::int64_t attempts,
                          std::string& error);
    bool verify_and_record_completed(std::int64_t id,
                                     const SoakTarget& target,
                                     const std::filesystem::path& output_fs,
                                     std::int64_t finished_ms,
                                     std::int64_t attempts);
    void append_job_row(const SoakTarget& target,
                        const char* final_state,
                        const char* hash_result,
                        std::int64_t completed_logs,
                        std::int64_t attempts,
                        std::int64_t finished_ms);
    void trim_terminal_rows();
    void apply_leak_injection();
    static void corrupt_file(const std::filesystem::path& path);
    void refresh_stats();
    [[nodiscard]] SampleExtra extra_snapshot(const std::string& integrity,
                                             std::int64_t lock_ms,
                                             std::int64_t lock_free,
                                             std::int64_t orphans);
    bool enqueue_job(std::mt19937_64& rng, std::string& error);
    void maybe_control(std::mt19937_64& rng,
                       std::int64_t mono_ms,
                       std::vector<std::pair<std::int64_t, std::int64_t>>& pending_resume,
                       bool& queue_paused,
                       std::int64_t& queue_resume_at,
                       bool& max_lowered,
                       std::int64_t& max_restore_at,
                       bool& rate_raised,
                       std::int64_t& rate_restore_at);
    void begin_drain(bool final_drain,
                     std::vector<std::pair<std::int64_t, std::int64_t>>& pending_resume,
                     bool& queue_paused,
                     bool& max_lowered,
                     bool& rate_raised);
    std::int64_t count_orphans() const;
    bool write_final_json(const std::string& integrity,
                          std::int64_t lock_ms,
                          std::int64_t lock_free,
                          std::int64_t orphans,
                          std::int64_t incarnation,
                          std::string& error) const;

    HarnessOptions options_;
    std::filesystem::path db_fs_;
    std::filesystem::path work_dir_;
    std::filesystem::path jobs_path_;
    std::filesystem::path intents_path_;
    std::filesystem::path samples_path_;
    std::filesystem::path final_json_path_;
    std::filesystem::path incarnation_path_;

    std::ofstream jobs_out_;
    std::ofstream intents_out_;
    ReadOnlyDb ro_;

    // Soak ids (persistent URL/file id) already recorded in jobs.csv, not database rowids.
    std::unordered_set<std::int64_t> recorded_ids_;
    std::vector<PendingIntent> intents_;
    Totals totals_;
    std::unordered_map<std::int64_t, TrackedJob> tracked_;
    std::uint64_t next_file_id_ = 1;

    std::mutex stats_mutex_;
    Stats stats_;
    std::int64_t current_max_concurrent_ = 0;

    std::unique_ptr<SoakSampler> sampler_;
    std::unique_ptr<DownloadManager> manager_;
    std::int64_t incarnation_ = 1;
    std::int64_t lock_ms_ = 0;
    std::vector<char> leaked_memory_;
};

bool Harness::prepare_output_files(std::string& error) {
    std::error_code filesystem_error;
    std::filesystem::create_directories(options_.out_dir, filesystem_error);
    if (filesystem_error) {
        error = "cannot create output directory: " + filesystem_error.message();
        return false;
    }
    work_dir_ = options_.out_dir / "work";
    std::filesystem::create_directories(work_dir_, filesystem_error);
    if (filesystem_error) {
        error = "cannot create work directory: " + filesystem_error.message();
        return false;
    }
    jobs_path_ = options_.out_dir / "jobs.csv";
    intents_path_ = options_.out_dir / "intents.csv";
    samples_path_ = options_.out_dir / "samples.csv";
    final_json_path_ = options_.out_dir / "final.json";
    incarnation_path_ = options_.out_dir / "incarnation.txt";

    bool existed = false;
    const std::vector<std::string> job_lines = read_and_prune_lines(jobs_path_, existed);
    if (job_lines.empty()) {
        jobs_out_.open(jobs_path_, std::ios::out | std::ios::app | std::ios::binary);
        if (!jobs_out_.is_open()) {
            error = "cannot open jobs.csv";
            return false;
        }
        jobs_out_ << kJobsHeader << '\n';
        jobs_out_.flush();
    } else {
        if (job_lines.front() != kJobsHeader) {
            error = "jobs.csv header mismatch";
            return false;
        }
        for (std::size_t index = 1; index < job_lines.size(); ++index) {
            const std::vector<std::string> cells = split_csv(job_lines[index]);
            std::int64_t job_id = 0;
            if (cells.size() != 8U || !parse_i64(cells[0], job_id)) {
                error = "malformed jobs.csv row";
                return false;
            }
            if (!recorded_ids_.insert(job_id).second) {
                error = "duplicate job id in jobs.csv";
                return false;
            }
            if (cells[3] == "completed") {
                ++totals_.completed;
                if (cells[4] != "ok") {
                    ++totals_.hash_mismatches;
                }
            } else if (cells[3] == "failed") {
                ++totals_.failed;
            } else if (cells[3] == "cancelled") {
                ++totals_.cancelled;
            } else if (cells[3] == "removed") {
                ++totals_.removed;
            } else {
                error = "unknown final_state in jobs.csv";
                return false;
            }
        }
        jobs_out_.open(jobs_path_, std::ios::out | std::ios::app | std::ios::binary);
        if (!jobs_out_.is_open()) {
            error = "cannot open jobs.csv for append";
            return false;
        }
    }

    bool intents_existed = false;
    const std::vector<std::string> intent_lines =
        read_and_prune_lines(intents_path_, intents_existed);
    if (intent_lines.empty()) {
        intents_out_.open(intents_path_, std::ios::out | std::ios::app | std::ios::binary);
        if (!intents_out_.is_open()) {
            error = "cannot open intents.csv";
            return false;
        }
        intents_out_ << kIntentsHeader << '\n';
        intents_out_.flush();
    } else {
        intents_out_.open(intents_path_, std::ios::out | std::ios::app | std::ios::binary);
        if (!intents_out_.is_open()) {
            error = "cannot open intents.csv for append";
            return false;
        }
        for (std::size_t index = 1; index < intent_lines.size(); ++index) {
            const std::vector<std::string> cells = split_csv(intent_lines[index]);
            PendingIntent intent;
            std::int64_t size = 0;
            if (cells.size() != 4U || !parse_i64(cells[0], intent.job_id) ||
                !parse_i64(cells[1], size) || size < 0 || !parse_i64(cells[3], intent.wall_ms)) {
                continue;
            }
            intent.size = static_cast<std::uint64_t>(size);
            if (cells[2] == "ok") {
                intent.behavior = SoakBehavior::ok;
            } else if (cells[2] == "flaky") {
                intent.behavior = SoakBehavior::flaky;
            } else if (cells[2] == "notfound") {
                intent.behavior = SoakBehavior::notfound;
            } else {
                continue;
            }
            intents_.push_back(intent);
        }
    }
    return true;
}

void Harness::append_job_row(const SoakTarget& target,
                             const char* final_state,
                             const char* hash_result,
                             std::int64_t completed_logs,
                             std::int64_t attempts,
                             std::int64_t finished_ms) {
    // Use the persistent soak id from the URL, not the database rowid: SQLite may reuse a deleted
    // highest rowid, which would make two different jobs share an id in jobs.csv.
    jobs_out_ << target.job_id << ',' << soak_behavior_name(target.behavior) << ',' << target.size
              << ',' << final_state << ',' << hash_result << ',' << completed_logs << ','
              << attempts << ',' << finished_ms << '\n';
    jobs_out_.flush();
}

void Harness::apply_leak_injection() {
    if (options_.inject_leak_kib_per_job <= 0) {
        return;
    }
    const auto bytes = static_cast<std::size_t>(options_.inject_leak_kib_per_job) * 1024U;
    const std::size_t old_size = leaked_memory_.size();
    leaked_memory_.resize(old_size + bytes, static_cast<char>(0x5A));
}

void Harness::corrupt_file(const std::filesystem::path& path) {
    std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
    if (!file.is_open()) {
        return;
    }
    file.seekg(0, std::ios::beg);
    char byte = '\0';
    if (!file.get(byte)) {
        return;
    }
    file.clear();
    file.seekp(0, std::ios::beg);
    const char flipped = static_cast<char>(static_cast<unsigned char>(byte) ^ 0xFFU);
    file.put(flipped);
    file.flush();
}

bool Harness::verify_and_record_completed(std::int64_t id,
                                          const SoakTarget& target,
                                          const std::filesystem::path& output_fs,
                                          std::int64_t finished_ms,
                                          std::int64_t attempts) {
    ++totals_.completed;
    const bool inject_corrupt =
        options_.inject_corrupt_every > 0 &&
        static_cast<std::uint64_t>(totals_.completed) % options_.inject_corrupt_every == 0;
    if (inject_corrupt) {
        corrupt_file(output_fs);
    }
    const std::string expected = expected_sha256_hex(target.file_id, target.size);
    const std::string actual = file_sha256_hex(output_fs);
    const bool ok = !actual.empty() && actual == expected;
    if (!ok) {
        ++totals_.hash_mismatches;
    }
    const std::int64_t completed_logs = ro_.completed_log_count_when_visible(id);
    append_job_row(
        target, "completed", ok ? "ok" : "mismatch", completed_logs, attempts, finished_ms);
    apply_leak_injection();
    remove_job_artifacts(test::utf8_path(output_fs));
    return true;
}

bool Harness::record_completed(std::int64_t id,
                               TrackedJob& job,
                               std::int64_t finished_ms,
                               std::int64_t attempts,
                               std::string& error) {
    (void)error;
    verify_and_record_completed(id, job.target, job.output_fs, finished_ms, attempts);
    return true;
}

bool Harness::handle_terminal(std::int64_t id, DownloadState state, std::string& error) {
    const auto found = tracked_.find(id);
    if (found == tracked_.end()) {
        return true;
    }
    TrackedJob job = std::move(found->second);
    const std::int64_t started_logs = ro_.started_log_count(id);
    const std::int64_t observed = job.attempts;
    const std::int64_t attempts = std::max(observed, started_logs);
    const std::int64_t now = wall_now_ms();
    if (state == DownloadState::completed) {
        const std::int64_t effective_attempts = std::max<std::int64_t>(1, attempts);
        record_completed(id, job, now, effective_attempts, error);
        tracked_.erase(found);
        trim_terminal_rows();
        refresh_stats();
        return true;
    }
    if (state == DownloadState::failed) {
        remove_job_artifacts(job.output_path);
        append_job_row(
            job.target, "failed", "skipped", 0, std::max<std::int64_t>(1, attempts), now);
        ++totals_.failed;
    } else if (state == DownloadState::cancelled) {
        remove_job_artifacts(job.output_path);
        append_job_row(job.target, "cancelled", "skipped", 0, attempts, now);
        ++totals_.cancelled;
    } else {
        return true;
    }
    tracked_.erase(found);
    trim_terminal_rows();
    refresh_stats();
    return true;
}

void Harness::trim_terminal_rows() {
    const std::int64_t count = ro_.terminal_count();
    if (count <= kTerminalRowsKeep) {
        return;
    }
    std::vector<std::int64_t> ids;
    std::string error;
    if (!ro_.oldest_terminal_ids(count - kTerminalRowsKeep, ids, error)) {
        return;
    }
    for (const std::int64_t id : ids) {
        const db::DbResult removed = manager_->remove(id, false);
        if (!removed.ok()) {
            break;
        }
    }
}

void Harness::refresh_stats() {
    Stats next;
    for (const auto& [id, job] : tracked_) {
        static_cast<void>(id);
        if (job.last_state == DownloadState::queued) {
            ++next.queued;
        } else if (job.last_state == DownloadState::running) {
            ++next.running;
        } else if (job.last_state == DownloadState::paused) {
            ++next.paused;
        }
    }
    next.completed_total = totals_.completed;
    next.failed_total = totals_.failed;
    next.cancelled_total = totals_.cancelled;
    next.tracked_jobs = static_cast<std::int64_t>(tracked_.size());
    next.max_concurrent = current_max_concurrent_;
    std::lock_guard<std::mutex> guard(stats_mutex_);
    stats_ = next;
}

SampleExtra Harness::extra_snapshot(const std::string& integrity,
                                    std::int64_t lock_ms,
                                    std::int64_t lock_free,
                                    std::int64_t orphans) {
    SampleExtra extra;
    {
        std::lock_guard<std::mutex> guard(stats_mutex_);
        extra.queued = stats_.queued;
        extra.running = stats_.running;
        extra.paused = stats_.paused;
        extra.completed_total = stats_.completed_total;
        extra.failed_total = stats_.failed_total;
        extra.cancelled_total = stats_.cancelled_total;
        extra.tracked_jobs = stats_.tracked_jobs;
        extra.max_concurrent = stats_.max_concurrent;
    }
    extra.integrity = integrity;
    extra.lock_ms = lock_ms;
    extra.lock_free = lock_free;
    extra.orphans = orphans;
    return extra;
}

bool Harness::reconcile(std::string& error) {
    std::vector<ReadOnlyDb::Row> rows;
    if (!ro_.downloads(rows, error)) {
        return false;
    }

    struct ParsedRow {
        ReadOnlyDb::Row row;
        SoakTarget target;
    };

    std::vector<ParsedRow> parsed_rows;
    parsed_rows.reserve(rows.size());
    std::unordered_set<std::uint64_t> db_soak_ids;
    db_soak_ids.reserve(rows.size());
    for (const auto& row : rows) {
        const std::size_t soak_path = row.url.find("/soak?");
        if (soak_path == std::string::npos) {
            error = "database row has a non-soak URL";
            return false;
        }
        std::string parse_error;
        const std::optional<SoakTarget> parsed =
            parse_soak_target(std::string_view(row.url).substr(soak_path), parse_error);
        if (!parsed.has_value()) {
            error = "cannot parse soak URL from database: " + parse_error;
            return false;
        }
        db_soak_ids.insert(parsed->job_id);
        parsed_rows.push_back(ParsedRow{row, *parsed});
    }

    // A kill after the remove() row vanished but before its jobs.csv line is recovered from the
    // intent journal. An intent whose row still exists means the remove did not happen.
    for (const PendingIntent& intent : intents_) {
        if (recorded_ids_.contains(intent.job_id) ||
            db_soak_ids.contains(static_cast<std::uint64_t>(intent.job_id))) {
            continue;
        }
        SoakTarget target;
        target.job_id = static_cast<std::uint64_t>(intent.job_id);
        target.file_id = static_cast<std::uint64_t>(intent.job_id);
        target.size = intent.size;
        target.behavior = intent.behavior;
        append_job_row(target, "removed", "skipped", 0, 0, intent.wall_ms);
        recorded_ids_.insert(intent.job_id);
        ++totals_.removed;
    }

    std::uint64_t max_file_id = 0;
    for (auto& parsed_row : parsed_rows) {
        const ReadOnlyDb::Row& row = parsed_row.row;
        const SoakTarget& target = parsed_row.target;
        max_file_id = std::max(max_file_id, target.file_id);
        const auto state = download_state_from_int(row.state);
        if (!state.has_value()) {
            error = "database row has an unknown state";
            return false;
        }
        if (harness_terminal(*state)) {
            const std::filesystem::path output_fs = test::path_from_utf8(row.output_path);
            if (recorded_ids_.contains(static_cast<std::int64_t>(target.file_id))) {
                // A kill between the jobs.csv append and the artifact cleanup leaves an output or
                // sidecar behind; clean it up so it is not counted as an orphan on the next run.
                remove_job_artifacts(row.output_path);
                continue;
            }
            const std::int64_t started = ro_.started_log_count(row.id);
            const std::int64_t attempts =
                std::max<std::int64_t>(*state == DownloadState::completed ? 1 : 0, started);
            if (*state == DownloadState::completed) {
                verify_and_record_completed(
                    row.id, target, output_fs, row.updated_at, std::max<std::int64_t>(1, attempts));
            } else if (*state == DownloadState::failed) {
                remove_job_artifacts(row.output_path);
                append_job_row(target,
                               "failed",
                               "skipped",
                               0,
                               std::max<std::int64_t>(1, attempts),
                               row.updated_at);
                ++totals_.failed;
            } else {
                remove_job_artifacts(row.output_path);
                append_job_row(target, "cancelled", "skipped", 0, attempts, row.updated_at);
                ++totals_.cancelled;
            }
            recorded_ids_.insert(static_cast<std::int64_t>(target.file_id));
            continue;
        }
        TrackedJob job;
        job.target = target;
        job.output_path = row.output_path;
        job.output_fs = test::path_from_utf8(row.output_path);
        job.last_state =
            *state == DownloadState::paused ? DownloadState::paused : DownloadState::queued;
        tracked_.emplace(row.id, std::move(job));
    }
    for (const std::int64_t recorded : recorded_ids_) {
        if (recorded > 0) {
            max_file_id = std::max(max_file_id, static_cast<std::uint64_t>(recorded));
        }
    }
    next_file_id_ = max_file_id + 1U;

    recorded_ids_.clear();
    intents_.clear();

    // Control operations are transient; after a kill restart them from a clean slate.
    for (auto& [id, job] : tracked_) {
        if (job.last_state == DownloadState::paused) {
            const db::DbResult resumed = manager_->resume(id);
            if (!resumed.ok()) {
                error = "cannot resume paused job after restart";
                return false;
            }
            job.last_state = DownloadState::queued;
        }
    }
    const db::DbResult queue = manager_->set_queue_paused(false);
    if (!queue.ok()) {
        error = "cannot clear persisted queue pause on startup";
        return false;
    }
    const db::DbResult rate = manager_->set_global_rate(0);
    if (!rate.ok()) {
        error = "cannot reset global rate on startup";
        return false;
    }
    current_max_concurrent_ = options_.max_concurrent;
    refresh_stats();
    return true;
}

bool Harness::poll_tracked(std::string& error) {
    (void)error;
    std::vector<std::pair<std::int64_t, DownloadState>> terminals;
    bool changed = false;
    for (auto& [id, job] : tracked_) {
        const std::optional<JobSnapshot> snapshot = manager_->snapshot(id);
        if (!snapshot.has_value()) {
            continue;
        }
        const DownloadState state = snapshot->job.state;
        if (state != job.last_state) {
            if (state == DownloadState::running) {
                ++job.attempts;
            }
            job.last_state = state;
            changed = true;
        }
        if (harness_terminal(state)) {
            terminals.emplace_back(id, state);
        }
    }
    for (const auto& [id, state] : terminals) {
        handle_terminal(id, state, error);
        changed = true;
    }
    if (changed) {
        refresh_stats();
    }
    return true;
}

bool Harness::enqueue_job(std::mt19937_64& rng, std::string& error) {
    const std::uint64_t soak_id = next_file_id_;
    ++next_file_id_;
    SoakTarget target;
    target.job_id = soak_id;
    target.file_id = soak_id;
    target.size = choose_soak_size(options_, rng);
    target.behavior = choose_soak_behavior(rng);
    const std::filesystem::path output_fs = work_dir_ / ("job_" + std::to_string(soak_id) + ".bin");

    NewJob new_job;
    new_job.url = make_soak_url(options_.server_url, target);
    new_job.output_path = test::utf8_path(output_fs);
    if (rng() % 100U < 5U) {
        new_job.options.headers.emplace_back("authorization", std::string("Bearer ") + kFakeSecret);
    }
    db::JobId job_id = 0;
    const db::DbResult result = manager_->enqueue(new_job, job_id);
    if (!result.ok()) {
        error = "enqueue failed: " + result.error().message;
        return false;
    }
    TrackedJob job;
    job.target = target;
    job.output_path = new_job.output_path;
    job.output_fs = output_fs;
    job.last_state = DownloadState::queued;
    tracked_.emplace(job_id, std::move(job));
    refresh_stats();
    return true;
}

void Harness::maybe_control(std::mt19937_64& rng,
                            std::int64_t mono_ms,
                            std::vector<std::pair<std::int64_t, std::int64_t>>& pending_resume,
                            bool& queue_paused,
                            std::int64_t& queue_resume_at,
                            bool& max_lowered,
                            std::int64_t& max_restore_at,
                            bool& rate_raised,
                            std::int64_t& rate_restore_at) {
    if (tracked_.empty() || rng() % 100U >= 5U) {
        return;
    }
    const std::uint64_t kind = rng() % 6U;
    const auto pick = [this, &rng]() -> std::optional<std::int64_t> {
        if (tracked_.empty()) {
            return std::nullopt;
        }
        const auto offset =
            static_cast<std::ptrdiff_t>(rng() % static_cast<std::uint64_t>(tracked_.size()));
        auto it = tracked_.begin();
        std::advance(it, offset);
        return it->first;
    };

    if (kind == 0U) {
        std::vector<std::int64_t> candidates;
        for (const auto& [id, job] : tracked_) {
            if (job.last_state != DownloadState::paused) {
                candidates.push_back(id);
            }
        }
        if (candidates.empty()) {
            return;
        }
        const auto index =
            static_cast<std::size_t>(rng() % static_cast<std::uint64_t>(candidates.size()));
        const std::int64_t id = candidates[index];
        if (manager_->pause(id).ok()) {
            pending_resume.emplace_back(id, mono_ms + kControlHoldMs);
        }
    } else if (kind == 1U) {
        const std::optional<std::int64_t> id = pick();
        if (id.has_value()) {
            static_cast<void>(manager_->cancel(*id, true));
        }
    } else if (kind == 2U) {
        const std::optional<std::int64_t> id = pick();
        if (!id.has_value()) {
            return;
        }
        const auto found = tracked_.find(*id);
        if (found == tracked_.end()) {
            return;
        }
        const TrackedJob job = found->second;
        const std::int64_t started = ro_.started_log_count(*id);
        const std::int64_t attempts = std::max<std::int64_t>(job.attempts, started);
        const std::int64_t intent_wall = wall_now_ms();
        intents_out_ << job.target.job_id << ',' << job.target.size << ','
                     << soak_behavior_name(job.target.behavior) << ',' << intent_wall << '\n';
        intents_out_.flush();
        if (manager_->remove(*id, true).ok()) {
            append_job_row(job.target, "removed", "skipped", 0, attempts, wall_now_ms());
            ++totals_.removed;
            tracked_.erase(found);
            refresh_stats();
        }
    } else if (kind == 3U) {
        if (max_lowered) {
            return;
        }
        const int next =
            1 + static_cast<int>(rng() % static_cast<std::uint64_t>(options_.max_concurrent));
        if (manager_->set_max_concurrent(next).ok()) {
            current_max_concurrent_ = next;
            max_lowered = next != options_.max_concurrent;
            max_restore_at = mono_ms + kControlHoldMs;
            refresh_stats();
        }
    } else if (kind == 4U) {
        if (queue_paused) {
            return;
        }
        if (manager_->set_queue_paused(true).ok()) {
            queue_paused = true;
            queue_resume_at = mono_ms + kControlHoldMs;
        }
    } else {
        if (rate_raised) {
            return;
        }
        constexpr std::array<std::uint64_t, 3> kRates = {
            0, 8ULL * 1024ULL * 1024ULL, 32ULL * 1024ULL * 1024ULL};
        const std::uint64_t rate = kRates[static_cast<std::size_t>(rng() % kRates.size())];
        if (manager_->set_global_rate(rate).ok() && rate != 0U) {
            rate_raised = true;
            rate_restore_at = mono_ms + kControlHoldMs;
        }
    }
}

void Harness::begin_drain(bool final_drain,
                          std::vector<std::pair<std::int64_t, std::int64_t>>& pending_resume,
                          bool& queue_paused,
                          bool& max_lowered,
                          bool& rate_raised) {
    (void)final_drain;
    (void)pending_resume;
    // Resume every tracked job, not only those whose cached state says paused: a pause issued by
    // maybe_control may have reached the manager while the cache still shows queued/running, and a
    // paused job left in tracked_ makes the drain wait forever.
    for (auto& [id, job] : tracked_) {
        if (manager_->resume(id).ok()) {
            job.last_state = DownloadState::queued;
        }
    }
    pending_resume.clear();
    if (queue_paused) {
        static_cast<void>(manager_->set_queue_paused(false));
        queue_paused = false;
    }
    if (max_lowered) {
        static_cast<void>(manager_->set_max_concurrent(options_.max_concurrent));
        current_max_concurrent_ = options_.max_concurrent;
        max_lowered = false;
    }
    if (rate_raised) {
        static_cast<void>(manager_->set_global_rate(0));
        rate_raised = false;
    }
    refresh_stats();
}

std::int64_t Harness::count_orphans() const {
    std::error_code error;
    if (!std::filesystem::exists(work_dir_, error) || error) {
        return 0;
    }
    std::int64_t files = 0;
    std::filesystem::recursive_directory_iterator it(
        work_dir_, std::filesystem::directory_options::skip_permission_denied, error);
    const std::filesystem::recursive_directory_iterator end{};
    while (!error && it != end) {
        if (it->is_regular_file(error)) {
            ++files;
        }
        it.increment(error);
    }
    return error ? -1 : files;
}

bool Harness::write_final_json(const std::string& integrity,
                               std::int64_t lock_ms,
                               std::int64_t lock_free,
                               std::int64_t orphans,
                               std::int64_t incarnation,
                               std::string& error) const {
    std::ofstream out(final_json_path_, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out.is_open()) {
        error = "cannot write final.json";
        return false;
    }
    const std::int64_t rows =
        totals_.completed + totals_.failed + totals_.cancelled + totals_.removed;
    out << "{\n"
        << "  \"incarnation\": " << incarnation << ",\n"
        << "  \"phase\": \"" << soak_phase_name(options_.phase) << "\",\n"
        << "  \"jobs_rows\": " << rows << ",\n"
        << "  \"completed\": " << totals_.completed << ",\n"
        << "  \"failed\": " << totals_.failed << ",\n"
        << "  \"cancelled\": " << totals_.cancelled << ",\n"
        << "  \"removed\": " << totals_.removed << ",\n"
        << "  \"hash_mismatches\": " << totals_.hash_mismatches << ",\n"
        << "  \"lock_ms\": " << lock_ms << ",\n"
        << "  \"lock_free\": " << (lock_free == 1 ? "true" : "false") << ",\n"
        << "  \"orphans\": " << orphans << ",\n"
        << "  \"integrity\": \"" << integrity << "\"\n"
        << "}\n";
    out.flush();
    if (!out.good()) {
        error = "cannot flush final.json";
        return false;
    }
    return true;
}

int Harness::run(std::string& error) {
    g_harness_signal = 0;
    std::signal(SIGINT, handle_harness_signal);
    std::signal(SIGTERM, handle_harness_signal);

    db_fs_ = test::path_from_utf8(options_.db_path);
    if (!prepare_output_files(error)) {
        return 2;
    }

    InstanceLock lock;
    InstanceLockResult lock_result;
    const auto lock_start = std::chrono::steady_clock::now();
    for (;;) {
        lock_result = InstanceLock::acquire(options_.db_path, lock);
        if (lock_result.locked()) {
            break;
        }
        if (!lock_result.busy()) {
            error = "instance lock I/O error: " + lock_result.error;
            return 3;
        }
        if (std::chrono::steady_clock::now() - lock_start > std::chrono::seconds{15}) {
            error = "instance lock still busy after 15 s";
            return 3;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    lock_ms_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - lock_start)
                   .count();

    std::int64_t prior_incarnation = 0;
    {
        std::ifstream marker(incarnation_path_);
        std::string line;
        if (std::getline(marker, line)) {
            std::int64_t value = 0;
            if (parse_i64(line, value) && value > prior_incarnation) {
                prior_incarnation = value;
            }
        }
    }
    {
        std::ifstream samples_in(samples_path_, std::ios::binary);
        std::string line;
        bool header_seen = false;
        while (std::getline(samples_in, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (!header_seen) {
                header_seen = true;
                continue;
            }
            const std::vector<std::string> cells = split_csv(line);
            std::int64_t value = 0;
            if (cells.size() >= 6U && parse_i64(cells[5], value) && value > prior_incarnation) {
                prior_incarnation = value;
            }
        }
    }
    incarnation_ = prior_incarnation + 1;
    {
        std::ofstream marker(incarnation_path_, std::ios::out | std::ios::trunc | std::ios::binary);
        marker << incarnation_ << '\n';
        marker.flush();
    }

    const std::int64_t period_ms = std::max<std::int64_t>(
        1, static_cast<std::int64_t>(std::llround(options_.sample_sec * 1000.0)));
    sampler_ = std::make_unique<SoakSampler>(samples_path_, db_fs_, period_ms);
    sampler_->set_incarnation(incarnation_);
    sampler_->set_phase(soak_phase_name(options_.phase));

    ManagerOptions manager_options;
    manager_options.db_path = options_.db_path;
    manager_options.max_concurrent = options_.max_concurrent;
    manager_options.max_concurrent_override = options_.max_concurrent;
    manager_ = std::make_unique<DownloadManager>(std::move(manager_options));
    const db::DbResult started = manager_->start();
    if (!started.ok()) {
        error = "manager start failed: " + started.error().message;
        lock.release();
        return 3;
    }

    if (!ro_.open(options_.db_path, error)) {
        manager_->stop();
        lock.release();
        return 3;
    }
    const bool reconciled = reconcile(error);
    if (!reconciled) {
        ro_.close();
        manager_->stop();
        lock.release();
        return 3;
    }

    const std::int64_t start_extra_lock = lock_ms_;
    {
        SampleExtra start_extra = extra_snapshot("", start_extra_lock, -1, -1);
        if (!sampler_->sample_now("start", start_extra)) {
            error = "cannot write start sample";
            ro_.close();
            manager_->stop();
            lock.release();
            return 3;
        }
    }
    sampler_->start([this] { return extra_snapshot("", -1, -1, -1); });

    std::mt19937_64 rng(options_.seed ^
                        (static_cast<std::uint64_t>(incarnation_) * 0x9e3779b97f4a7c15ULL));
    std::vector<std::pair<std::int64_t, std::int64_t>> pending_resume;
    bool queue_paused = false;
    std::int64_t queue_resume_at = 0;
    bool max_lowered = false;
    std::int64_t max_restore_at = 0;
    bool rate_raised = false;
    std::int64_t rate_restore_at = 0;

    const auto loop_start = std::chrono::steady_clock::now();
    const std::int64_t duration_ms =
        options_.has_duration
            ? static_cast<std::int64_t>(std::llround(options_.duration_min * 60'000.0))
            : 0;
    const std::int64_t drain_every_ms =
        options_.has_duration
            ? static_cast<std::int64_t>(std::llround(options_.drain_every_min * 60'000.0))
            : 0;
    std::int64_t next_drain_elapsed_ms = drain_every_ms;
    std::int64_t jobs_created = 0;
    const std::int64_t jobs_target =
        options_.has_jobs ? static_cast<std::int64_t>(options_.jobs) : 0;
    const std::size_t queue_depth =
        static_cast<std::size_t>(std::max(2, options_.max_concurrent * 2));
    const double max_feed_tokens = static_cast<double>(queue_depth);
    double feed_tokens = options_.jobs_per_min > 0.0 ? max_feed_tokens : 0.0;
    std::int64_t feed_refill_ms = mono_now_ms();
    bool draining = false;
    bool drain_final = false;
    bool stop_requested = false;
    std::int64_t last_mono = feed_refill_ms;

    for (;;) {
        last_mono = mono_now_ms();
        if (options_.jobs_per_min > 0.0 && last_mono > feed_refill_ms) {
            const double added =
                static_cast<double>(last_mono - feed_refill_ms) * options_.jobs_per_min / 60'000.0;
            feed_tokens = std::min(max_feed_tokens, feed_tokens + added);
            feed_refill_ms = last_mono;
        }
        const std::int64_t elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::steady_clock::now() - loop_start)
                                            .count();
        if (g_harness_signal != 0) {
            stop_requested = true;
        }
        if (!draining) {
            if (!stop_requested && options_.has_jobs && jobs_created >= jobs_target) {
                stop_requested = true;
            }
            if (!stop_requested && options_.has_duration && elapsed_ms >= duration_ms) {
                stop_requested = true;
            }
            if (stop_requested) {
                // Local flags keep the helper signature simple.
                draining = true;
                drain_final = true;
                begin_drain(true, pending_resume, queue_paused, max_lowered, rate_raised);
                // begin_drain sets the members; keep the local mirror in sync.
                drain_final = true;
            } else if (options_.has_duration && drain_every_ms > 0 &&
                       elapsed_ms >= next_drain_elapsed_ms) {
                draining = true;
                drain_final = false;
                begin_drain(false, pending_resume, queue_paused, max_lowered, rate_raised);
                drain_final = false;
            }
        }

        if (!poll_tracked(error)) {
            break;
        }

        // Pending control operations restore themselves after a short hold.
        if (!draining) {
            std::vector<std::pair<std::int64_t, std::int64_t>> remaining;
            for (const auto& [id, resume_at] : pending_resume) {
                if (last_mono >= resume_at) {
                    const auto found = tracked_.find(id);
                    if (found != tracked_.end() &&
                        found->second.last_state == DownloadState::paused) {
                        static_cast<void>(manager_->resume(id));
                    }
                } else {
                    remaining.emplace_back(id, resume_at);
                }
            }
            pending_resume.swap(remaining);
        }
        if (queue_paused && !draining && last_mono >= queue_resume_at) {
            static_cast<void>(manager_->set_queue_paused(false));
            queue_paused = false;
        }
        if (max_lowered && !draining && last_mono >= max_restore_at) {
            static_cast<void>(manager_->set_max_concurrent(options_.max_concurrent));
            current_max_concurrent_ = options_.max_concurrent;
            max_lowered = false;
            refresh_stats();
        }
        if (rate_raised && !draining && last_mono >= rate_restore_at) {
            static_cast<void>(manager_->set_global_rate(0));
            rate_raised = false;
        }

        if (draining) {
            // A pause that became visible only after begin_drain must not keep the drain waiting.
            for (auto& [id, job] : tracked_) {
                if (job.last_state == DownloadState::paused) {
                    if (manager_->resume(id).ok()) {
                        job.last_state = DownloadState::queued;
                    }
                }
            }
            if (tracked_.empty()) {
                if (drain_final) {
                    break;
                }
                const std::string integrity = ro_.integrity_ok() ? "ok" : "fail";
                SampleExtra extra = extra_snapshot(integrity, -1, -1, -1);
                if (!sampler_->sample_now("quiescent", extra)) {
                    error = "cannot write quiescent sample";
                    break;
                }
                draining = false;
                drain_final = false;
                stop_requested = false;
                next_drain_elapsed_ms = elapsed_ms + drain_every_ms;
            }
        } else {
            while (tracked_.size() < queue_depth &&
                   (!options_.has_jobs || jobs_created < jobs_target) &&
                   (options_.jobs_per_min <= 0.0 || feed_tokens >= 1.0)) {
                if (!enqueue_job(rng, error)) {
                    break;
                }
                if (options_.jobs_per_min > 0.0) {
                    feed_tokens -= 1.0;
                }
                ++jobs_created;
                maybe_control(rng,
                              last_mono,
                              pending_resume,
                              queue_paused,
                              queue_resume_at,
                              max_lowered,
                              max_restore_at,
                              rate_raised,
                              rate_restore_at);
            }
            if (!error.empty()) {
                break;
            }
        }
        if (error.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds{kPollMs});
        } else {
            break;
        }
    }

    if (!error.empty()) {
        sampler_->stop();
        ro_.close();
        manager_->stop();
        lock.release();
        return 3;
    }

    sampler_->stop();
    const std::string integrity = ro_.integrity_ok() ? "ok" : "fail";
    ro_.close();
    manager_->stop();
    lock.release();

    std::int64_t lock_free = 0;
    {
        InstanceLock probe;
        const InstanceLockResult probe_result = InstanceLock::acquire(options_.db_path, probe);
        if (probe_result.locked()) {
            lock_free = 1;
            probe.release();
        }
    }
    const std::int64_t orphans = count_orphans();
    refresh_stats();
    SampleExtra final_extra = extra_snapshot(integrity, -1, lock_free, orphans);
    if (!sampler_->sample_now("final", final_extra)) {
        error = "cannot write final sample";
        return 3;
    }
    if (!write_final_json(integrity, lock_ms_, lock_free, orphans, incarnation_, error)) {
        return 3;
    }
    return 0;
}

} // namespace

int run_harness(const HarnessOptions& options, std::string& error) {
    error.clear();
    Harness harness(options);
    return harness.run(error);
}

} // namespace flowget::soak
