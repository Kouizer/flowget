#ifndef FLOWGET_DB_SETTINGS_REPOSITORY_H
#define FLOWGET_DB_SETTINGS_REPOSITORY_H

#include <flowget/db/database.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flowget::db {

// Persisted setting names (schema v1 `settings` table; no migration needed for S9d).
namespace settings_keys {
inline constexpr std::string_view kQueueMaxConcurrent = "queue.max_concurrent";
inline constexpr std::string_view kQueuePaused = "queue.paused";
inline constexpr std::string_view kRateGlobalBps = "rate.global_bps";
inline constexpr std::string_view kScheduleEnabled = "schedule.enabled";
inline constexpr std::string_view kScheduleStartMin = "schedule.start_min";
inline constexpr std::string_view kScheduleEndMin = "schedule.end_min";
inline constexpr std::string_view kScheduleDaysMask = "schedule.days_mask";
// S9e global settings. Absent means "not set" (the default OptionsProvider then uses the built-in
// default or ManagerOptions); `net.proxy` is the exception that distinguishes absent (environment)
// from an engaged empty value (explicitly disabled) and any other valid proxy URL.
inline constexpr std::string_view kNetUserAgent = "net.user_agent";
inline constexpr std::string_view kNetProxy = "net.proxy";
inline constexpr std::string_view kNetConnections = "net.connections";
inline constexpr std::string_view kRetryMaxNoProgressAttempts = "retry.max_no_progress_attempts";
inline constexpr std::string_view kRetryBaseBackoffMs = "retry.base_backoff_ms";
inline constexpr std::string_view kRetryBackoffCapMs = "retry.backoff_cap_ms";
inline constexpr std::string_view kRetryStallTimeoutMs = "retry.stall_timeout_ms";
inline constexpr std::string_view kLogLevel = "log.level";
inline constexpr std::string_view kLogMaxEvents = "log.max_events";
} // namespace settings_keys

// Global network/retry defaults (S9e). Every field is optional: nullopt means the key is absent
// ("not set"). set_network_settings persists the complete desired state in one transaction:
// present values are validated and written, absent ones erase their key. get_network_settings
// applies the same validation on read: a stored value outside its range is corrupt, never a
// silently defaulted value. Ranges: connections 1..64; max_no_progress_attempts 1..20;
// base_backoff_ms 50..60000; backoff_cap_ms >= base and <= 600000 (missing base defaults to the
// RetrySettings default 500 ms, missing cap to 30000 ms); stall_timeout_ms 1000..600000;
// proxy empty or a valid proxy URL; user_agent without CR/LF/NUL.
struct NetworkSettings {
    std::optional<std::string> user_agent;
    std::optional<std::string> proxy;
    std::optional<int> connections;
    std::optional<int> max_no_progress_attempts;
    std::optional<int> base_backoff_ms;
    std::optional<int> backoff_cap_ms;
    std::optional<int> stall_timeout_ms;
};

// Logging knobs (S9e). `level` is 0..4 (trace..error); `max_events` is 100..1_000_000 and its
// built-in default (when absent) is 10_000. Same complete-state/erase semantics as NetworkSettings.
struct LogSettings {
    std::optional<int> level;
    std::optional<int> max_events;
};

// Key-value persistence on the existing `settings(key, value)` table.
//
// Single-writer rule (ADR-0003): this class never opens a connection. Construct it on the manager
// thread around `DownloadRepository::connection()`, so settings writes share the one writer
// connection with job writes. Like DownloadRepository it is neither thread-safe nor meant to cross
// threads; reader threads open their own Database and use Database/Statement directly.
//
// Typed getters are strict: a stored value that does not parse returns DbErrorCode::corrupt, never
// a silent default. Booleans are stored as the exact strings "0" and "1". Empty keys are rejected
// with DbErrorCode::invalid_argument. Keys and stored values never appear in error messages (they
// may hold user data).
class SettingsRepository {
public:
    explicit SettingsRepository(Database& database) noexcept;

    SettingsRepository(const SettingsRepository&) = delete;
    SettingsRepository& operator=(const SettingsRepository&) = delete;
    SettingsRepository(SettingsRepository&&) = delete;
    SettingsRepository& operator=(SettingsRepository&&) = delete;
    ~SettingsRepository() = default;

    // `out` is reset to nullopt when the key is absent; on any error it is left empty.
    DbResult get(std::string_view key, std::optional<std::string>& out);
    DbResult get_int64(std::string_view key, std::optional<std::int64_t>& out);
    DbResult get_bool(std::string_view key, std::optional<bool>& out);

    // Insert or overwrite, one transaction. Empty key -> invalid_argument.
    DbResult set(std::string_view key, std::string_view value);
    // Writes every entry in one BEGIN IMMEDIATE transaction; the first failing entry rolls the
    // whole batch back so none of its keys survive.
    DbResult set_batch(const std::vector<std::pair<std::string, std::string>>& entries);
    // Keys whose name starts with `prefix`, ordered by key ascending. An empty prefix lists every
    // setting. `out` is cleared first and on error.
    DbResult list_prefix(std::string_view prefix,
                         std::vector<std::pair<std::string, std::string>>& out);
    // Deletes the key if present. Succeeds when the key is already absent.
    DbResult erase(std::string_view key);

    // S9e global settings. See NetworkSettings/LogSettings for range and erase semantics. A
    // stored value outside its range (or a corrupt integer) makes the getter fail with corrupt and
    // leaves `out` cleared; a present value outside its range makes the setter fail with
    // invalid_argument before any key is touched. Each setter/erase pair runs in one transaction.
    DbResult get_network_settings(NetworkSettings& out);
    DbResult set_network_settings(const NetworkSettings& value);
    DbResult get_log_settings(LogSettings& out);
    DbResult set_log_settings(const LogSettings& value);

private:
    Database* database_ = nullptr;
};

} // namespace flowget::db

#endif /* FLOWGET_DB_SETTINGS_REPOSITORY_H */
