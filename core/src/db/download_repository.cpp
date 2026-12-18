#include <flowget/db/download_repository.h>
#include <flowget/secret_mask.h>

#include "../download_util.h"
#include "../resume_sidecar.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flowget::db {

namespace {

constexpr const char* kListJobsSql =
    "SELECT id, url, output_path, state, priority, created_at, updated_at, error_code, "
    "error_message, rate_limit_bps FROM downloads ORDER BY priority DESC, created_at ASC, id ASC";
constexpr const char* kListJobsByStateSql =
    "SELECT id, url, output_path, state, priority, created_at, updated_at, error_code, "
    "error_message, rate_limit_bps FROM downloads WHERE state = ? "
    "ORDER BY priority DESC, created_at ASC, id ASC";

DbError make_error(DbErrorCode code, std::string message) {
    return DbError{code, 0, std::move(message)};
}

DbError internal_error(std::string message) {
    return make_error(DbErrorCode::internal, std::move(message));
}

DbError invalid_argument_error(std::string message) {
    return make_error(DbErrorCode::invalid_argument, std::move(message));
}

DbError not_found_error(std::string message) {
    return make_error(DbErrorCode::not_found, std::move(message));
}

DbError corrupt_error(std::string message) {
    return make_error(DbErrorCode::corrupt, std::move(message));
}

bool is_valid_state(DownloadState state) noexcept {
    const auto parsed = download_state_from_int(static_cast<int>(state));
    return parsed.has_value() && *parsed == state;
}

bool is_valid_error_code(ErrorCode code) noexcept {
    const int value = static_cast<int>(code);
    return value >= 0 && value <= static_cast<int>(ErrorCode::internal);
}

// Read-side copy of the write-side error invariant (validate_update): a row edited by hand, by a
// migration tool or by a future writer that skipped the repository must not surface as a job whose
// state and error fields contradict each other.
bool error_fields_agree(DownloadState state,
                        ErrorCode code,
                        std::string_view raw_message) noexcept {
    if (state == DownloadState::failed) {
        return code != ErrorCode::ok && code != ErrorCode::cancelled;
    }
    if (state == DownloadState::cancelled) {
        return code == ErrorCode::cancelled;
    }
    return code == ErrorCode::ok && raw_message.empty();
}

// Reads the current row of `statement` (columns in the SELECT list order). The stored error
// message is masked on the way out too (ADR-0009): even a row written by an older build or a
// migration tool never surfaces an unmasked URL.
DbResult read_job_row(const Statement& statement, DownloadJob& out) {
    out = DownloadJob{};
    out.id = statement.column_int64(0);
    out.url = statement.column_text(1);
    out.output_path = statement.column_text(2);
    const int state_value = static_cast<int>(statement.column_int64(3));
    const auto state = download_state_from_int(state_value);
    if (!state.has_value()) {
        return DbResult{corrupt_error("stored job state is invalid")};
    }
    out.state = *state;
    out.priority = static_cast<int>(statement.column_int64(4));
    out.created_at_ms = statement.column_int64(5);
    out.updated_at_ms = statement.column_int64(6);
    const std::string code_text = statement.column_text(7);
    if (code_text.empty()) {
        out.error_code = ErrorCode::ok;
    } else {
        const auto code = error_code_from_name(code_text);
        if (!code.has_value()) {
            return DbResult{corrupt_error("stored job error code is invalid")};
        }
        out.error_code = *code;
    }
    const std::string raw_message = statement.column_text(8);
    if (!error_fields_agree(*state, out.error_code, raw_message)) {
        return DbResult{corrupt_error("stored job state and error fields disagree")};
    }
    out.error_message = mask_urls_in_text(raw_message);
    const std::int64_t rate_limit = statement.column_int64(9);
    if (rate_limit < 0) {
        return DbResult{corrupt_error("stored job rate limit is invalid")};
    }
    out.rate_limit_bps = static_cast<std::uint64_t>(rate_limit);
    return DbResult{};
}

DbResult query_jobs(Database& database,
                    std::string_view sql,
                    std::optional<DownloadState> state,
                    std::vector<DownloadJob>& out) {
    out.clear();
    if (!database.is_open()) {
        return DbResult{internal_error("database is not open")};
    }
    Statement statement;
    DbResult prepared = database.prepare(sql, statement);
    if (!prepared.ok()) {
        return prepared;
    }
    if (state.has_value()) {
        DbResult bound = statement.bind_int64(1, static_cast<int>(*state));
        if (!bound.ok()) {
            return bound;
        }
    }
    while (true) {
        const StepOutcome outcome = statement.step();
        if (outcome == StepOutcome::done) {
            break;
        }
        if (outcome == StepOutcome::error) {
            out.clear();
            return DbResult{statement.last_error()};
        }
        DownloadJob job;
        DbResult read = read_job_row(statement, job);
        if (!read.ok()) {
            out.clear();
            return read;
        }
        out.push_back(std::move(job));
    }
    return DbResult{};
}

// Validates a transition payload and produces the masked message to store. Returns nullopt when the
// payload satisfies the state/error invariants.
std::optional<DbError> validate_update(const JobUpdate& update, std::string& masked_message) {
    if (!is_valid_state(update.state)) {
        return invalid_argument_error("job state is invalid");
    }
    if (!is_valid_error_code(update.error_code)) {
        return invalid_argument_error("job error code is invalid");
    }
    if (update.state == DownloadState::failed) {
        if (update.error_code == ErrorCode::ok || update.error_code == ErrorCode::cancelled) {
            return invalid_argument_error("failed job needs a failure error code");
        }
        masked_message = mask_urls_in_text(update.error_message);
        return std::nullopt;
    }
    if (update.state == DownloadState::cancelled) {
        if (update.error_code != ErrorCode::cancelled) {
            return invalid_argument_error("cancelled job needs the cancelled error code");
        }
        masked_message = mask_urls_in_text(update.error_message);
        return std::nullopt;
    }
    if (update.error_code != ErrorCode::ok) {
        return invalid_argument_error("only failed or cancelled jobs carry an error code");
    }
    if (!update.error_message.empty()) {
        return invalid_argument_error("only failed or cancelled jobs carry an error message");
    }
    masked_message.clear();
    return std::nullopt;
}

std::string stored_error_code(DownloadState state, ErrorCode code) {
    if (state == DownloadState::failed || state == DownloadState::cancelled) {
        return error_code_name(code);
    }
    return {};
}

} // namespace

DbResult load_job(Database& database, JobId id, std::optional<DownloadJob>& out) {
    out.reset();
    if (!database.is_open()) {
        return DbResult{internal_error("database is not open")};
    }
    Statement statement;
    DbResult prepared = database.prepare(
        "SELECT id, url, output_path, state, priority, created_at, updated_at, error_code, "
        "error_message, rate_limit_bps FROM downloads WHERE id = ?",
        statement);
    if (!prepared.ok()) {
        return prepared;
    }
    DbResult bound = statement.bind_int64(1, id);
    if (!bound.ok()) {
        return bound;
    }
    const StepOutcome outcome = statement.step();
    if (outcome == StepOutcome::done) {
        return DbResult{};
    }
    if (outcome == StepOutcome::error) {
        return DbResult{statement.last_error()};
    }
    DownloadJob job;
    DbResult read = read_job_row(statement, job);
    if (!read.ok()) {
        return read;
    }
    out = std::move(job);
    return DbResult{};
}

DbResult list_jobs(Database& database, std::vector<DownloadJob>& out) {
    return query_jobs(database, kListJobsSql, std::nullopt, out);
}

DbResult
list_jobs_in_state(Database& database, DownloadState state, std::vector<DownloadJob>& out) {
    return query_jobs(database, kListJobsByStateSql, state, out);
}

DownloadBatch::DownloadBatch(Database* database, Transaction transaction) noexcept
    : database_(database), transaction_(std::move(transaction)) {}

DownloadBatch::~DownloadBatch() = default;

DownloadBatch::DownloadBatch(DownloadBatch&& other) noexcept
    : database_(other.database_), transaction_(std::move(other.transaction_)),
      poisoned_(other.poisoned_), poison_error_(std::move(other.poison_error_)) {
    other.database_ = nullptr;
    other.poisoned_ = false;
}

DownloadBatch& DownloadBatch::operator=(DownloadBatch&& other) noexcept {
    if (this != &other) {
        database_ = other.database_;
        transaction_ = std::move(other.transaction_);
        poisoned_ = other.poisoned_;
        poison_error_ = std::move(other.poison_error_);
        other.database_ = nullptr;
        other.poisoned_ = false;
    }
    return *this;
}

bool DownloadBatch::active() const noexcept {
    return database_ != nullptr && transaction_.active();
}

void DownloadBatch::poison(DbError error) {
    if (!poisoned_) {
        poisoned_ = true;
        poison_error_ = std::move(error);
    }
}

DbResult DownloadBatch::fail(DbError error) {
    poison(error);
    return DbResult{std::move(error)};
}

DbResult DownloadBatch::enqueue(std::int64_t now_ms, const NewJob& job, JobId& out_id) {
    out_id = 0;
    if (poisoned_) {
        return DbResult{poison_error_};
    }
    if (!active()) {
        return DbResult{internal_error("batch is not active")};
    }
    if (job.url.empty()) {
        return fail(invalid_argument_error("job url is empty"));
    }
    if (job.output_path.empty()) {
        return fail(invalid_argument_error("job output path is empty"));
    }
    if (job.rate_limit_bps > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return fail(invalid_argument_error("job rate limit is too large"));
    }

    Statement insert;
    DbResult prepared = database_->prepare(
        "INSERT INTO downloads (url, output_path, state, priority, created_at, updated_at, "
        "error_code, error_message, rate_limit_bps) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
        insert);
    if (!prepared.ok()) {
        return fail(prepared.error());
    }
    const auto state_value = static_cast<std::int64_t>(DownloadState::queued);
    DbResult bound = insert.bind_text(1, job.url);
    bound = bound.ok() ? insert.bind_text(2, job.output_path) : bound;
    bound = bound.ok() ? insert.bind_int64(3, state_value) : bound;
    bound = bound.ok() ? insert.bind_int64(4, job.priority) : bound;
    bound = bound.ok() ? insert.bind_int64(5, now_ms) : bound;
    bound = bound.ok() ? insert.bind_int64(6, now_ms) : bound;
    bound = bound.ok() ? insert.bind_text(7, "") : bound;
    bound = bound.ok() ? insert.bind_text(8, "") : bound;
    bound =
        bound.ok() ? insert.bind_int64(9, static_cast<std::int64_t>(job.rate_limit_bps)) : bound;
    if (!bound.ok()) {
        return fail(bound.error());
    }
    const StepOutcome inserted = insert.step();
    if (inserted != StepOutcome::done) {
        return fail(insert.last_error());
    }

    Statement last_id;
    prepared = database_->prepare("SELECT last_insert_rowid()", last_id);
    if (!prepared.ok()) {
        return fail(prepared.error());
    }
    const StepOutcome id_outcome = last_id.step();
    if (id_outcome == StepOutcome::error) {
        return fail(last_id.last_error());
    }
    if (id_outcome != StepOutcome::row) {
        return fail(internal_error("inserted job id is unavailable"));
    }
    out_id = last_id.column_int64(0);
    if (out_id <= 0) {
        return fail(internal_error("inserted job id is invalid"));
    }
    return DbResult{};
}

DbResult DownloadBatch::update(const JobUpdate& change) {
    if (poisoned_) {
        return DbResult{poison_error_};
    }
    if (!active()) {
        return DbResult{internal_error("batch is not active")};
    }
    std::string masked_message;
    if (const std::optional<DbError> invalid = validate_update(change, masked_message);
        invalid.has_value()) {
        return fail(*invalid);
    }

    Statement current;
    DbResult prepared = database_->prepare("SELECT state FROM downloads WHERE id = ?", current);
    if (!prepared.ok()) {
        return fail(prepared.error());
    }
    DbResult bound = current.bind_int64(1, change.id);
    if (!bound.ok()) {
        return fail(bound.error());
    }
    const StepOutcome looked_up = current.step();
    if (looked_up == StepOutcome::done) {
        return fail(not_found_error("job was not found"));
    }
    if (looked_up == StepOutcome::error) {
        return fail(current.last_error());
    }
    const int stored_state = static_cast<int>(current.column_int64(0));
    const auto current_state = download_state_from_int(stored_state);
    if (!current_state.has_value()) {
        return fail(corrupt_error("stored job state is invalid"));
    }
    if (!is_valid_state_transition(*current_state, change.state)) {
        return fail(invalid_argument_error("job state transition is not allowed"));
    }

    Statement apply;
    prepared = database_->prepare(
        "UPDATE downloads SET state = ?, error_code = ?, error_message = ?, updated_at = ? "
        "WHERE id = ?",
        apply);
    if (!prepared.ok()) {
        return fail(prepared.error());
    }
    const std::string code_text = stored_error_code(change.state, change.error_code);
    bound = apply.bind_int64(1, static_cast<std::int64_t>(change.state));
    bound = bound.ok() ? apply.bind_text(2, code_text) : bound;
    bound = bound.ok() ? apply.bind_text(3, masked_message) : bound;
    bound = bound.ok() ? apply.bind_int64(4, change.updated_at_ms) : bound;
    bound = bound.ok() ? apply.bind_int64(5, change.id) : bound;
    if (!bound.ok()) {
        return fail(bound.error());
    }
    const StepOutcome updated = apply.step();
    if (updated != StepOutcome::done) {
        return fail(apply.last_error());
    }
    return DbResult{};
}

DbResult
DownloadBatch::record_result(JobId id, const DownloadSummary& summary, std::int64_t now_ms) {
    if (poisoned_) {
        return DbResult{poison_error_};
    }
    if (!active()) {
        return DbResult{internal_error("batch is not active")};
    }
    const DownloadJobResult mapped = job_result_from_summary(summary);
    JobUpdate change;
    change.id = id;
    change.state = mapped.state;
    change.error_code = mapped.error_code;
    change.error_message = mapped.error_message;
    change.updated_at_ms = now_ms;
    return update(change);
}

DbResult DownloadBatch::remove(JobId id) {
    if (poisoned_) {
        return DbResult{poison_error_};
    }
    if (!active()) {
        return DbResult{internal_error("batch is not active")};
    }

    Statement existing;
    DbResult prepared = database_->prepare("SELECT id FROM downloads WHERE id = ?", existing);
    if (!prepared.ok()) {
        return fail(prepared.error());
    }
    DbResult bound = existing.bind_int64(1, id);
    if (!bound.ok()) {
        return fail(bound.error());
    }
    const StepOutcome looked_up = existing.step();
    if (looked_up == StepOutcome::done) {
        return fail(not_found_error("job was not found"));
    }
    if (looked_up == StepOutcome::error) {
        return fail(existing.last_error());
    }

    Statement erase;
    prepared = database_->prepare("DELETE FROM downloads WHERE id = ?", erase);
    if (!prepared.ok()) {
        return fail(prepared.error());
    }
    bound = erase.bind_int64(1, id);
    if (!bound.ok()) {
        return fail(bound.error());
    }
    const StepOutcome removed = erase.step();
    if (removed != StepOutcome::done) {
        return fail(erase.last_error());
    }
    return DbResult{};
}

DbResult DownloadBatch::commit() {
    if (database_ == nullptr) {
        return DbResult{internal_error("batch is not active")};
    }
    if (poisoned_) {
        DbError error = poison_error_;
        transaction_ = Transaction{};
        database_ = nullptr;
        return DbResult{std::move(error)};
    }
    DbResult committed = transaction_.commit();
    database_ = nullptr;
    return committed;
}

DownloadRepository::DownloadRepository(std::unique_ptr<Database> database) noexcept
    : database_(std::move(database)) {}

DownloadRepository::~DownloadRepository() = default;

DbResult DownloadRepository::open(std::string_view utf8_path,
                                  std::unique_ptr<DownloadRepository>& out,
                                  const OpenOptions& options) {
    out.reset();
    std::unique_ptr<Database> database;
    DbResult opened = Database::open(utf8_path, database, options);
    if (!opened.ok()) {
        return opened;
    }
    out = std::make_unique<DownloadRepository>(std::move(database));
    return DbResult{};
}

DbResult DownloadRepository::open_default(std::unique_ptr<DownloadRepository>& out,
                                          const OpenOptions& options) {
    out.reset();
    const std::string path = default_queue_database_path();
    if (path.empty()) {
        return DbResult{make_error(DbErrorCode::open_failed, "profile directory is unavailable")};
    }
    std::string error;
    if (!detail::ensure_parent_directory(path, error)) {
        return DbResult{make_error(DbErrorCode::open_failed, mask_urls_in_text(error))};
    }
    return open(path, out, options);
}

DbResult DownloadRepository::begin_batch(DownloadBatch& out) {
    if (!is_open()) {
        return DbResult{internal_error("repository is not open")};
    }
    Transaction transaction;
    DbResult begun = database_->begin(transaction);
    if (!begun.ok()) {
        return begun;
    }
    out = DownloadBatch(database_.get(), std::move(transaction));
    return DbResult{};
}

DbResult DownloadRepository::enqueue(std::int64_t now_ms, const NewJob& job, JobId& out_id) {
    out_id = 0;
    DownloadBatch batch;
    DbResult begun = begin_batch(batch);
    if (!begun.ok()) {
        return begun;
    }
    DbResult added = batch.enqueue(now_ms, job, out_id);
    if (!added.ok()) {
        out_id = 0;
        return added;
    }
    DbResult committed = batch.commit();
    if (!committed.ok()) {
        out_id = 0;
    }
    return committed;
}

DbResult DownloadRepository::enqueue_many(std::int64_t now_ms,
                                          std::span<const NewJob> jobs,
                                          std::vector<JobId>& out_ids) {
    out_ids.clear();
    DownloadBatch batch;
    DbResult begun = begin_batch(batch);
    if (!begun.ok()) {
        return begun;
    }
    std::vector<JobId> ids;
    ids.reserve(jobs.size());
    for (const NewJob& job : jobs) {
        JobId id = 0;
        DbResult added = batch.enqueue(now_ms, job, id);
        if (!added.ok()) {
            return added;
        }
        ids.push_back(id);
    }
    DbResult committed = batch.commit();
    if (!committed.ok()) {
        return committed;
    }
    out_ids = std::move(ids);
    return DbResult{};
}

DbResult DownloadRepository::update(const JobUpdate& change) {
    DownloadBatch batch;
    DbResult begun = begin_batch(batch);
    if (!begun.ok()) {
        return begun;
    }
    DbResult updated = batch.update(change);
    if (!updated.ok()) {
        return updated;
    }
    return batch.commit();
}

DbResult
DownloadRepository::record_result(JobId id, const DownloadSummary& summary, std::int64_t now_ms) {
    DownloadBatch batch;
    DbResult begun = begin_batch(batch);
    if (!begun.ok()) {
        return begun;
    }
    DbResult recorded = batch.record_result(id, summary, now_ms);
    if (!recorded.ok()) {
        return recorded;
    }
    return batch.commit();
}

DbResult DownloadRepository::remove(JobId id) {
    DownloadBatch batch;
    DbResult begun = begin_batch(batch);
    if (!begun.ok()) {
        return begun;
    }
    DbResult removed = batch.remove(id);
    if (!removed.ok()) {
        return removed;
    }
    return batch.commit();
}

DbResult
DownloadRepository::set_rate_limit(JobId id, std::uint64_t rate_limit_bps, std::int64_t now_ms) {
    if (rate_limit_bps > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return DbResult{invalid_argument_error("job rate limit is too large")};
    }
    if (!is_open()) {
        return DbResult{internal_error("repository is not open")};
    }
    Transaction transaction;
    DbResult begun = database_->begin(transaction);
    if (!begun.ok()) {
        return begun;
    }
    {
        Statement existing;
        DbResult prepared = database_->prepare("SELECT id FROM downloads WHERE id = ?", existing);
        if (!prepared.ok()) {
            return prepared;
        }
        DbResult bound = existing.bind_int64(1, id);
        if (!bound.ok()) {
            return bound;
        }
        const StepOutcome looked_up = existing.step();
        if (looked_up == StepOutcome::done) {
            return DbResult{not_found_error("job was not found")};
        }
        if (looked_up == StepOutcome::error) {
            return DbResult{existing.last_error()};
        }
    }
    {
        Statement apply;
        DbResult prepared = database_->prepare(
            "UPDATE downloads SET rate_limit_bps = ?, updated_at = ? WHERE id = ?", apply);
        if (!prepared.ok()) {
            return prepared;
        }
        DbResult bound = apply.bind_int64(1, static_cast<std::int64_t>(rate_limit_bps));
        bound = bound.ok() ? apply.bind_int64(2, now_ms) : bound;
        bound = bound.ok() ? apply.bind_int64(3, id) : bound;
        if (!bound.ok()) {
            return bound;
        }
        const StepOutcome updated = apply.step();
        if (updated != StepOutcome::done) {
            return DbResult{apply.last_error()};
        }
    }
    return transaction.commit();
}

DbResult DownloadRepository::recover_on_startup(std::int64_t now_ms, RecoveryReport& report) {
    report.requeued.clear();
    if (!is_open()) {
        return DbResult{internal_error("repository is not open")};
    }

    DownloadBatch batch;
    DbResult begun = begin_batch(batch);
    if (!begun.ok()) {
        return begun;
    }

    std::vector<DownloadJob> running;
    DbResult listed = list_jobs_in_state(*database_, DownloadState::running, running);
    if (!listed.ok()) {
        return listed;
    }
    std::sort(running.begin(),
              running.end(),
              [](const DownloadJob& left, const DownloadJob& right) { return left.id < right.id; });

    std::vector<RecoveredJob> recovered;
    recovered.reserve(running.size());
    for (const DownloadJob& job : running) {
        const detail::LoadedSidecar loaded =
            detail::load_sidecar(resume_sidecar_path(job.output_path));
        const bool resumable = loaded.exists && loaded.discard_reason.empty() &&
                               detail::resume_url_matches(loaded.state.url, job.url) &&
                               has_resume_validator(loaded.state);

        JobUpdate change;
        change.id = job.id;
        change.state = DownloadState::queued;
        change.error_code = ErrorCode::ok;
        change.updated_at_ms = now_ms;
        DbResult updated = batch.update(change);
        if (!updated.ok()) {
            return updated;
        }
        RecoveredJob entry;
        entry.id = job.id;
        entry.sidecar_resumable = resumable;
        recovered.push_back(entry);
    }

    DbResult committed = batch.commit();
    if (!committed.ok()) {
        return committed;
    }
    report.requeued = std::move(recovered);
    return DbResult{};
}

DbResult DownloadRepository::load(JobId id, std::optional<DownloadJob>& out) {
    out.reset();
    if (!is_open()) {
        return DbResult{internal_error("repository is not open")};
    }
    return load_job(*database_, id, out);
}

DbResult DownloadRepository::list(std::vector<DownloadJob>& out) {
    out.clear();
    if (!is_open()) {
        return DbResult{internal_error("repository is not open")};
    }
    return list_jobs(*database_, out);
}

DbResult DownloadRepository::list_by_state(DownloadState state, std::vector<DownloadJob>& out) {
    out.clear();
    if (!is_open()) {
        return DbResult{internal_error("repository is not open")};
    }
    return list_jobs_in_state(*database_, state, out);
}

bool DownloadRepository::is_open() const noexcept {
    return database_ != nullptr && database_->is_open();
}

} // namespace flowget::db
