#ifndef FLOWGET_DB_LOG_REPOSITORY_H
#define FLOWGET_DB_LOG_REPOSITORY_H

#include <flowget/db/database.h>
#include <flowget/db/settings_repository.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flowget::db {

// Same job identifier as DownloadRepository (sqlite INTEGER PRIMARY KEY).
using JobId = std::int64_t;

// Event levels matching spdlog's numeric order and the `log.level` setting (0..4).
enum class LogLevel : int {
    trace = 0,
    debug = 1,
    info = 2,
    warn = 3,
    error = 4,
};

inline constexpr int kLogLevelCount = 5;

const char* log_level_name(LogLevel level) noexcept;
std::optional<LogLevel> log_level_from_int(int value) noexcept;

// Stored / returned message size limit. A longer message is cut on a UTF-8 boundary and ends with
// U+2026 HORIZONTAL ELLIPSIS (3 bytes), so the result never exceeds this many bytes.
inline constexpr std::size_t kLogMessageMaxBytes = 2048;
inline constexpr int kLogListMaxLimit = 1000;
// Built-in defaults when the corresponding LogSettings field is absent.
inline constexpr int kDefaultLogLevel = static_cast<int>(LogLevel::info);
inline constexpr std::int64_t kDefaultLogMaxEvents = 10'000;

struct LogEvent {
    std::int64_t id = 0;
    std::int64_t ts_ms = 0;
    LogLevel level = LogLevel::info;
    std::optional<JobId> download_id;
    std::string message;
};

// Append-only event log on the existing `log_events` table (schema v1; no migration).
//
// Single writer (ADR-0003): this class never opens a connection. Construct it on the manager
// thread around DownloadRepository::connection() so log rows share the one writer connection
// with job and setting writes. Like SettingsRepository it is neither thread-safe nor meant to
// cross threads; reader threads open their own Database and query log_events directly.
//
// LogSettings: absent fields fall back to kDefaultLogLevel (info) and kDefaultLogMaxEvents
// (10 000). A present value outside 0..4 (level) or 100..1 000 000 (max_events) is rejected with
// invalid_argument, mirroring SettingsRepository.
class LogRepository {
public:
    LogRepository(const LogRepository&) = delete;
    LogRepository& operator=(const LogRepository&) = delete;
    LogRepository(LogRepository&&) = delete;
    LogRepository& operator=(LogRepository&&) = delete;
    ~LogRepository() = default;

    // The row count is read once here; afterwards the in-memory counter tracks it without a
    // COUNT on every write. `out` is reset to nullptr on any error.
    static DbResult
    create(Database& database, const LogSettings& settings, std::unique_ptr<LogRepository>& out);

    // Filters out levels below the configured threshold (returns ok without a write). Otherwise
    // masks the message (mask_urls_in_text then mask_sensitive_headers_in_text), truncates it to
    // kLogMessageMaxBytes and inserts one row. When the in-memory count exceeds max_events, the
    // oldest rows (lowest ids) are deleted in the same transaction: the excess plus roughly 10%
    // headroom, so rotation is a bulk delete rather than one row per append.
    DbResult append(std::int64_t ts_ms,
                    LogLevel level,
                    std::optional<JobId> download_id,
                    std::string_view message);

    // Returns events with id > after_id in ascending id order, optionally only those linked to
    // `download_id`. `limit` must be 1..kLogListMaxLimit; negative after_id is invalid_argument.
    // `out` is cleared first and on error. A stored level outside 0..4 yields corrupt.
    DbResult list(int limit,
                  std::int64_t after_id,
                  std::optional<JobId> download_id,
                  std::vector<LogEvent>& out);

private:
    LogRepository(Database* database,
                  int min_level,
                  std::int64_t max_events,
                  std::int64_t row_count) noexcept;

    Database* database_ = nullptr;
    int min_level_ = kDefaultLogLevel;
    std::int64_t max_events_ = kDefaultLogMaxEvents;
    std::int64_t row_count_ = 0;
};

} // namespace flowget::db

#endif /* FLOWGET_DB_LOG_REPOSITORY_H */
