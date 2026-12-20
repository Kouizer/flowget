#include <flowget/db/log_repository.h>
#include <flowget/secret_mask.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flowget::db {
namespace {

constexpr int kLogLevelMin = 0;
constexpr int kLogLevelMax = 4;
constexpr std::int64_t kLogMaxEventsMin = 100;
constexpr std::int64_t kLogMaxEventsMax = 1'000'000;
constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
constexpr std::int64_t kRotationHeadroomDivisor = 10;

DbError make_error(DbErrorCode code, std::string message) {
    return DbError{code, 0, std::move(message)};
}

DbError internal_error(std::string message) {
    return make_error(DbErrorCode::internal, std::move(message));
}

DbError invalid_argument_error(std::string message) {
    return make_error(DbErrorCode::invalid_argument, std::move(message));
}

DbError corrupt_error(std::string message) {
    return make_error(DbErrorCode::corrupt, std::move(message));
}

// The message passes the same two masking gates as every other log/error surface (ADR-0009),
// then is cut to kLogMessageMaxBytes on a UTF-8 boundary with a trailing ellipsis.
std::string sanitize_message(std::string_view message) {
    std::string masked = mask_sensitive_headers_in_text(mask_urls_in_text(message));
    if (masked.size() <= kLogMessageMaxBytes) {
        return masked;
    }
    std::size_t keep = kLogMessageMaxBytes - kEllipsis.size();
    while (keep > 0 && (static_cast<unsigned char>(masked[keep]) & 0xC0U) == 0x80U) {
        --keep;
    }
    masked.resize(keep);
    masked.append(kEllipsis);
    return masked;
}

DbResult delete_oldest(Database& database, std::int64_t count) {
    Statement remove;
    DbResult prepared = database.prepare("DELETE FROM log_events WHERE id IN "
                                         "(SELECT id FROM log_events ORDER BY id ASC LIMIT ?)",
                                         remove);
    if (!prepared.ok()) {
        return prepared;
    }
    DbResult bound = remove.bind_int64(1, count);
    if (!bound.ok()) {
        return bound;
    }
    if (remove.step() != StepOutcome::done) {
        return DbResult{remove.last_error()};
    }
    return DbResult{};
}

} // namespace

const char* log_level_name(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::trace:
        return "trace";
    case LogLevel::debug:
        return "debug";
    case LogLevel::info:
        return "info";
    case LogLevel::warn:
        return "warn";
    case LogLevel::error:
        return "error";
    }
    return "unknown"; // unreachable: the switch covers every LogLevel value
}

std::optional<LogLevel> log_level_from_int(int value) noexcept {
    if (value < kLogLevelMin || value > kLogLevelMax) {
        return std::nullopt;
    }
    return static_cast<LogLevel>(value);
}

LogRepository::LogRepository(Database* database,
                             int min_level,
                             std::int64_t max_events,
                             std::int64_t row_count) noexcept
    : database_(database), min_level_(min_level), max_events_(max_events), row_count_(row_count) {}

DbResult LogRepository::create(Database& database,
                               const LogSettings& settings,
                               std::unique_ptr<LogRepository>& out) {
    out.reset();
    if (!database.is_open()) {
        return DbResult{internal_error("database is not open")};
    }
    const int level = settings.level.value_or(kDefaultLogLevel);
    if (level < kLogLevelMin || level > kLogLevelMax) {
        return DbResult{invalid_argument_error("log level must be between 0 and 4")};
    }
    const std::int64_t max_events = settings.max_events.value_or(kDefaultLogMaxEvents);
    if (max_events < kLogMaxEventsMin || max_events > kLogMaxEventsMax) {
        return DbResult{invalid_argument_error("log max events must be between 100 and 1000000")};
    }

    Statement count;
    DbResult prepared = database.prepare("SELECT COUNT(*) FROM log_events", count);
    if (!prepared.ok()) {
        return prepared;
    }
    const StepOutcome stepped = count.step();
    if (stepped != StepOutcome::row) {
        return DbResult{stepped == StepOutcome::error
                            ? count.last_error()
                            : internal_error("log event count returned no row")};
    }
    const std::int64_t rows = count.column_int64(0);
    if (rows < 0) {
        return DbResult{internal_error("log event count is invalid")};
    }
    out = std::unique_ptr<LogRepository>(new LogRepository(&database, level, max_events, rows));
    return DbResult{};
}

DbResult LogRepository::append(std::int64_t ts_ms,
                               LogLevel level,
                               std::optional<JobId> download_id,
                               std::string_view message) {
    const auto parsed_level = log_level_from_int(static_cast<int>(level));
    if (!parsed_level.has_value() || *parsed_level != level) {
        return DbResult{invalid_argument_error("log level is invalid")};
    }
    if (static_cast<int>(level) < min_level_) {
        return DbResult{};
    }
    if (database_ == nullptr || !database_->is_open()) {
        return DbResult{internal_error("database is not open")};
    }

    const std::string sanitized = sanitize_message(message);
    Transaction transaction;
    DbResult begun = database_->begin(transaction);
    if (!begun.ok()) {
        return begun;
    }

    Statement insert;
    DbResult prepared = database_->prepare(
        "INSERT INTO log_events (ts, level, download_id, message) VALUES (?, ?, ?, ?)", insert);
    if (!prepared.ok()) {
        return prepared;
    }
    DbResult bound = insert.bind_int64(1, ts_ms);
    bound = bound.ok() ? insert.bind_int64(2, static_cast<std::int64_t>(level)) : bound;
    bound = bound.ok() ? (download_id.has_value() ? insert.bind_int64(3, *download_id)
                                                  : insert.bind_null(3))
                       : bound;
    bound = bound.ok() ? insert.bind_text(4, sanitized) : bound;
    if (!bound.ok()) {
        return bound;
    }
    if (insert.step() != StepOutcome::done) {
        return DbResult{insert.last_error()};
    }

    const std::int64_t next_count = row_count_ + 1;
    std::int64_t deleted = 0;
    if (next_count > max_events_) {
        const std::int64_t excess = next_count - max_events_;
        const std::int64_t batch =
            excess + std::max<std::int64_t>(1, max_events_ / kRotationHeadroomDivisor);
        deleted = std::min(next_count, batch);
        DbResult removed = delete_oldest(*database_, deleted);
        if (!removed.ok()) {
            return removed;
        }
    }

    DbResult committed = transaction.commit();
    if (!committed.ok()) {
        return committed;
    }
    row_count_ = next_count - deleted;
    return DbResult{};
}

DbResult LogRepository::list(int limit,
                             std::int64_t after_id,
                             std::optional<JobId> download_id,
                             std::vector<LogEvent>& out) {
    out.clear();
    if (limit < 1 || limit > kLogListMaxLimit) {
        return DbResult{invalid_argument_error("log list limit must be between 1 and 1000")};
    }
    if (after_id < 0) {
        return DbResult{invalid_argument_error("log list after_id must not be negative")};
    }
    if (database_ == nullptr || !database_->is_open()) {
        return DbResult{internal_error("database is not open")};
    }

    const bool filtered = download_id.has_value();
    Statement query;
    DbResult prepared =
        database_->prepare(filtered ? "SELECT id, ts, level, download_id, message FROM log_events "
                                      "WHERE id > ? AND download_id = ? ORDER BY id ASC LIMIT ?"
                                    : "SELECT id, ts, level, download_id, message FROM log_events "
                                      "WHERE id > ? ORDER BY id ASC LIMIT ?",
                           query);
    if (!prepared.ok()) {
        return prepared;
    }
    DbResult bound = query.bind_int64(1, after_id);
    if (bound.ok() && filtered) {
        bound = query.bind_int64(2, *download_id);
    }
    if (bound.ok()) {
        bound = query.bind_int64(filtered ? 3 : 2, static_cast<std::int64_t>(limit));
    }
    if (!bound.ok()) {
        return bound;
    }

    std::vector<LogEvent> events;
    for (;;) {
        const StepOutcome stepped = query.step();
        if (stepped == StepOutcome::done) {
            break;
        }
        if (stepped == StepOutcome::error) {
            return DbResult{query.last_error()};
        }
        LogEvent event;
        event.id = query.column_int64(0);
        event.ts_ms = query.column_int64(1);
        const std::int64_t raw_level = query.column_int64(2);
        if (raw_level < kLogLevelMin || raw_level > kLogLevelMax) {
            return DbResult{corrupt_error("stored log level is invalid")};
        }
        event.level = static_cast<LogLevel>(raw_level);
        if (!query.column_is_null(3)) {
            event.download_id = query.column_int64(3);
        }
        event.message = query.column_text(4);
        events.push_back(std::move(event));
    }
    out = std::move(events);
    return DbResult{};
}

} // namespace flowget::db
