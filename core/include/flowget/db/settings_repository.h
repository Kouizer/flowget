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
} // namespace settings_keys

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

private:
    Database* database_ = nullptr;
};

} // namespace flowget::db

#endif /* FLOWGET_DB_SETTINGS_REPOSITORY_H */
