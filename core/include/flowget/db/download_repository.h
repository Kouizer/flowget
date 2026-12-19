#ifndef FLOWGET_DB_DOWNLOAD_REPOSITORY_H
#define FLOWGET_DB_DOWNLOAD_REPOSITORY_H

#include <flowget/db/database.h>
#include <flowget/download_job.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flowget {
struct DownloadSummary;
}

namespace flowget::db {

using JobId = std::int64_t;

// Reader helpers take any Database connection. Each reader thread opens its own connection; WAL
// lets it read a consistent snapshot while the single writer commits batches (ADR-0003).
// Order everywhere: priority DESC, created_at ASC, id ASC (the scheduler's queue order).
DbResult load_job(Database& database, JobId id, std::optional<DownloadJob>& out);
DbResult list_jobs(Database& database, std::vector<DownloadJob>& out);
DbResult list_jobs_in_state(Database& database, DownloadState state, std::vector<DownloadJob>& out);

struct RecoveredJob {
    JobId id = 0;
    // True when a valid sidecar for the same URL exists; the engine will continue from it.
    bool sidecar_resumable = false;
};

struct RecoveryReport {
    // Jobs that were running when the previous process ended, sorted by id.
    std::vector<RecoveredJob> requeued;
};

// An explicit batch transaction. Operations run immediately inside BEGIN IMMEDIATE; nothing is
// durable until commit(). The first failing operation poisons the batch: commit() returns that
// error and the destructor rolls every statement back. Move-only; commit or let it die before the
// repository/batch goes out of scope.
class DownloadBatch {
public:
    DownloadBatch() noexcept = default;
    ~DownloadBatch();

    DownloadBatch(const DownloadBatch&) = delete;
    DownloadBatch& operator=(const DownloadBatch&) = delete;
    DownloadBatch(DownloadBatch&& other) noexcept;
    DownloadBatch& operator=(DownloadBatch&& other) noexcept;

    [[nodiscard]] bool active() const noexcept;

    // Inserts a queued job and returns its id. url and output_path must be non-empty.
    DbResult enqueue(std::int64_t now_ms, const NewJob& job, JobId& out_id);
    // Validates the transition against the stored row, applies the error invariants and masks
    // error_message before writing.
    DbResult update(const JobUpdate& change);
    // Maps a finished DownloadSummary through S8b (classify + describe_error) and applies it.
    DbResult record_result(JobId id, const DownloadSummary& summary, std::int64_t now_ms);

    // Deletes the job row. Foreign-key actions (log_events.download_id ON DELETE SET NULL) run in
    // the same transaction. A missing id poisons the batch with not_found.
    DbResult remove(JobId id);

    DbResult commit();

private:
    friend class DownloadRepository;

    DownloadBatch(Database* database, Transaction transaction) noexcept;

    void poison(DbError error);
    DbResult fail(DbError error);

    Database* database_ = nullptr;
    Transaction transaction_;
    bool poisoned_ = false;
    DbError poison_error_;
};

// Single writer for the queue database. One instance owns one write connection and belongs to the
// dedicated database writer thread (ADR-0003 update, ADR-0008); it is neither thread-safe nor meant
// to be shared. Reader threads open their own Database and use the free helpers above.
class DownloadRepository {
public:
    DownloadRepository() noexcept = default;
    ~DownloadRepository();

    DownloadRepository(const DownloadRepository&) = delete;
    DownloadRepository& operator=(const DownloadRepository&) = delete;
    DownloadRepository(DownloadRepository&&) noexcept = default;
    DownloadRepository& operator=(DownloadRepository&&) noexcept = default;

    static DbResult open(std::string_view utf8_path,
                         std::unique_ptr<DownloadRepository>& out,
                         const OpenOptions& options = {});
    // Opens the per-user profile database (ADR-0009), creating the parent directory when missing.
    static DbResult open_default(std::unique_ptr<DownloadRepository>& out,
                                 const OpenOptions& options = {});

    DbResult begin_batch(DownloadBatch& out);

    // Single-operation convenience wrappers; each is one batch transaction.
    DbResult enqueue(std::int64_t now_ms, const NewJob& job, JobId& out_id);
    DbResult
    enqueue_many(std::int64_t now_ms, std::span<const NewJob> jobs, std::vector<JobId>& out_ids);
    DbResult update(const JobUpdate& change);
    DbResult record_result(JobId id, const DownloadSummary& summary, std::int64_t now_ms);
    DbResult remove(JobId id);
    // Changes the per-download throttle and bumps updated_at in one transaction. A rate that does
    // not fit SQLite's signed 64-bit integer is invalid_argument; a missing id is not_found.
    DbResult set_rate_limit(JobId id, std::uint64_t rate_limit_bps, std::int64_t now_ms);

    // Startup recovery (S9b): every running job becomes queued in one transaction; queued, paused,
    // completed, failed and cancelled rows keep their state. Sidecars are inspected read-only and
    // reported, never modified. Idempotent: a second call changes nothing and returns an empty
    // report.
    DbResult recover_on_startup(std::int64_t now_ms, RecoveryReport& report);

    // Reads on the writer connection (same thread only). Other threads use the free helpers.
    DbResult load(JobId id, std::optional<DownloadJob>& out);
    DbResult list(std::vector<DownloadJob>& out);
    DbResult list_by_state(DownloadState state, std::vector<DownloadJob>& out);

    // Per-job options (schema v4). A job without a job_options row (upgraded v3 rows) loads as
    // neutral defaults. A missing job is not_found; corrupt stored values (bad hash/proxy/header
    // injection) are rejected with corrupt and `out` is cleared.
    DbResult load_job_options(JobId id, JobOptions& out);

    [[nodiscard]] bool is_open() const noexcept;

    // The single writer connection. Sharing it with SettingsRepository on the same (manager) thread
    // respects ADR-0003: no second writer connection is ever opened. Precondition: is_open().
    [[nodiscard]] Database& connection() noexcept {
        return *database_;
    }

    // Prefer open()/open_default(). Public only so make_unique can build the wrapper around an
    // already-opened Database connection.
    explicit DownloadRepository(std::unique_ptr<Database> database) noexcept;

private:
    std::unique_ptr<Database> database_;
};

} // namespace flowget::db

#endif /* FLOWGET_DB_DOWNLOAD_REPOSITORY_H */
