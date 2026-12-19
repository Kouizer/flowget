#include <flowget/db/settings_repository.h>
#include <flowget/proxy_url.h>
#include <flowget/retry_policy.h>

#include <charconv>
#include <optional>
#include <system_error>
#include <vector>

namespace flowget::db {
namespace {

DbResult invalid_argument_error(const char* message) {
    return DbResult{DbError{DbErrorCode::invalid_argument, 0, message}};
}

DbResult corrupt_error(const char* message) {
    return DbResult{DbError{DbErrorCode::corrupt, 0, message}};
}

DbResult internal_error(const char* message) {
    return DbResult{DbError{DbErrorCode::internal, 0, message}};
}

DbError invalid_error(const char* message) {
    return DbError{DbErrorCode::invalid_argument, 0, message};
}

bool has_forbidden_control(std::string_view value) noexcept {
    return value.find('\r') != std::string_view::npos ||
           value.find('\n') != std::string_view::npos || value.find('\0') != std::string_view::npos;
}

template <typename T>
bool within_range(const std::optional<T>& value, T low, T high) noexcept {
    return !value.has_value() || (*value >= low && *value <= high);
}

DbResult write_setting(Database& database, std::string_view key, std::string_view value) {
    Statement statement;
    DbResult prepared =
        database.prepare("INSERT OR REPLACE INTO settings (key, value) VALUES (?, ?)", statement);
    if (!prepared.ok()) {
        return prepared;
    }
    DbResult bound = statement.bind_text(1, key);
    if (bound.ok()) {
        bound = statement.bind_text(2, value);
    }
    if (!bound.ok()) {
        return bound;
    }
    if (statement.step() != StepOutcome::done) {
        return DbResult{statement.last_error()};
    }
    return DbResult{};
}

DbResult delete_setting(Database& database, std::string_view key) {
    Statement statement;
    DbResult prepared = database.prepare("DELETE FROM settings WHERE key = ?", statement);
    if (!prepared.ok()) {
        return prepared;
    }
    DbResult bound = statement.bind_text(1, key);
    if (!bound.ok()) {
        return bound;
    }
    if (statement.step() != StepOutcome::done) {
        return DbResult{statement.last_error()};
    }
    return DbResult{};
}

std::optional<DbError> validate_network_settings(const NetworkSettings& value) {
    if (value.user_agent.has_value() && has_forbidden_control(*value.user_agent)) {
        return invalid_error("network user agent contains a forbidden control character");
    }
    if (value.proxy.has_value() && !value.proxy->empty() && !is_valid_proxy_url(*value.proxy)) {
        return invalid_error("network proxy URL is invalid");
    }
    if (!within_range(value.connections, 1, 64)) {
        return invalid_error("network connections must be between 1 and 64");
    }
    if (!within_range(value.max_no_progress_attempts, 1, 20)) {
        return invalid_error("retry max no-progress attempts must be between 1 and 20");
    }
    if (!within_range(value.base_backoff_ms, 50, 60'000)) {
        return invalid_error("retry base backoff must be between 50 and 60000 ms");
    }
    if (!within_range(value.backoff_cap_ms, 50, 600'000)) {
        return invalid_error("retry backoff cap must be between 50 and 600000 ms");
    }
    if (!within_range(value.stall_timeout_ms, 1'000, 600'000)) {
        return invalid_error("retry stall timeout must be between 1000 and 600000 ms");
    }
    const RetrySettings defaults;
    const int base =
        value.base_backoff_ms.value_or(static_cast<int>(defaults.base_backoff.count()));
    const int cap = value.backoff_cap_ms.value_or(static_cast<int>(defaults.backoff_cap.count()));
    if (cap < base) {
        return invalid_error("retry backoff cap must be at least the base backoff");
    }
    return std::nullopt;
}

std::optional<DbError> validate_log_settings(const LogSettings& value) {
    if (!within_range(value.level, 0, 4)) {
        return invalid_error("log level must be between 0 and 4");
    }
    if (!within_range(value.max_events, 100, 1'000'000)) {
        return invalid_error("log max events must be between 100 and 1000000");
    }
    return std::nullopt;
}

} // namespace

SettingsRepository::SettingsRepository(Database& database) noexcept : database_(&database) {}

DbResult SettingsRepository::get(std::string_view key, std::optional<std::string>& out) {
    out.reset();
    if (key.empty()) {
        return invalid_argument_error("setting key must not be empty");
    }
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    Statement statement;
    DbResult prepared = database_->prepare("SELECT value FROM settings WHERE key = ?", statement);
    if (!prepared.ok()) {
        return prepared;
    }
    DbResult bound = statement.bind_text(1, key);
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
    out = statement.column_text(0);
    return DbResult{};
}

DbResult SettingsRepository::get_int64(std::string_view key, std::optional<std::int64_t>& out) {
    out.reset();
    std::optional<std::string> raw;
    DbResult read = get(key, raw);
    if (!read.ok()) {
        return read;
    }
    if (!raw.has_value()) {
        return DbResult{};
    }
    if (raw->empty()) {
        return corrupt_error("stored setting is not a valid integer");
    }
    std::int64_t parsed = 0;
    const char* begin = raw->data();
    const char* end = begin + raw->size();
    const std::from_chars_result converted = std::from_chars(begin, end, parsed);
    if (converted.ec != std::errc{} || converted.ptr != end) {
        return corrupt_error("stored setting is not a valid integer");
    }
    out = parsed;
    return DbResult{};
}

DbResult SettingsRepository::get_bool(std::string_view key, std::optional<bool>& out) {
    out.reset();
    std::optional<std::string> raw;
    DbResult read = get(key, raw);
    if (!read.ok()) {
        return read;
    }
    if (!raw.has_value()) {
        return DbResult{};
    }
    if (*raw == "1") {
        out = true;
        return DbResult{};
    }
    if (*raw == "0") {
        out = false;
        return DbResult{};
    }
    return corrupt_error("stored setting is not a valid boolean");
}

DbResult SettingsRepository::set(std::string_view key, std::string_view value) {
    if (key.empty()) {
        return invalid_argument_error("setting key must not be empty");
    }
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    Transaction transaction;
    DbResult begun = database_->begin(transaction);
    if (!begun.ok()) {
        return begun;
    }
    DbResult written = write_setting(*database_, key, value);
    if (!written.ok()) {
        return written;
    }
    return transaction.commit();
}

DbResult
SettingsRepository::set_batch(const std::vector<std::pair<std::string, std::string>>& entries) {
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    Transaction transaction;
    DbResult begun = database_->begin(transaction);
    if (!begun.ok()) {
        return begun;
    }
    for (const auto& [key, value] : entries) {
        if (key.empty()) {
            return invalid_argument_error("setting key must not be empty");
        }
        DbResult written = write_setting(*database_, key, value);
        if (!written.ok()) {
            return written;
        }
    }
    return transaction.commit();
}

DbResult SettingsRepository::list_prefix(std::string_view prefix,
                                         std::vector<std::pair<std::string, std::string>>& out) {
    out.clear();
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    Statement statement;
    // substr/length compares the prefix literally; LIKE would treat '_' and '%' as wildcards.
    DbResult prepared = database_->prepare(
        "SELECT key, value FROM settings WHERE substr(key, 1, length(?)) = ? ORDER BY key ASC",
        statement);
    if (!prepared.ok()) {
        return prepared;
    }
    DbResult bound = statement.bind_text(1, prefix);
    if (bound.ok()) {
        bound = statement.bind_text(2, prefix);
    }
    if (!bound.ok()) {
        return bound;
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
        out.emplace_back(statement.column_text(0), statement.column_text(1));
    }
    return DbResult{};
}

DbResult SettingsRepository::erase(std::string_view key) {
    if (key.empty()) {
        return invalid_argument_error("setting key must not be empty");
    }
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    Transaction transaction;
    DbResult begun = database_->begin(transaction);
    if (!begun.ok()) {
        return begun;
    }
    {
        Statement statement;
        DbResult prepared = database_->prepare("DELETE FROM settings WHERE key = ?", statement);
        if (!prepared.ok()) {
            return prepared;
        }
        DbResult bound = statement.bind_text(1, key);
        if (!bound.ok()) {
            return bound;
        }
        if (statement.step() != StepOutcome::done) {
            return DbResult{statement.last_error()};
        }
    }
    return transaction.commit();
}

DbResult SettingsRepository::get_network_settings(NetworkSettings& out) {
    out = NetworkSettings{};
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    NetworkSettings loaded;

    DbResult read = get(settings_keys::kNetUserAgent, loaded.user_agent);
    if (!read.ok()) {
        return read;
    }
    if (loaded.user_agent.has_value() && has_forbidden_control(*loaded.user_agent)) {
        return corrupt_error("stored network user agent is invalid");
    }

    read = get(settings_keys::kNetProxy, loaded.proxy);
    if (!read.ok()) {
        return read;
    }
    if (loaded.proxy.has_value() && !loaded.proxy->empty() && !is_valid_proxy_url(*loaded.proxy)) {
        return corrupt_error("stored network proxy is invalid");
    }

    const auto read_int = [this](std::string_view key,
                                 std::optional<int>& field,
                                 std::int64_t low,
                                 std::int64_t high,
                                 const char* message) -> DbResult {
        std::optional<std::int64_t> number;
        DbResult result = get_int64(key, number);
        if (!result.ok()) {
            return result;
        }
        if (number.has_value()) {
            if (*number < low || *number > high) {
                return corrupt_error(message);
            }
            field = static_cast<int>(*number);
        }
        return DbResult{};
    };

    read = read_int(settings_keys::kNetConnections,
                    loaded.connections,
                    1,
                    64,
                    "stored network connections are invalid");
    if (!read.ok()) {
        return read;
    }
    read = read_int(settings_keys::kRetryMaxNoProgressAttempts,
                    loaded.max_no_progress_attempts,
                    1,
                    20,
                    "stored retry max no-progress attempts are invalid");
    if (!read.ok()) {
        return read;
    }
    read = read_int(settings_keys::kRetryBaseBackoffMs,
                    loaded.base_backoff_ms,
                    50,
                    60'000,
                    "stored retry base backoff is invalid");
    if (!read.ok()) {
        return read;
    }
    read = read_int(settings_keys::kRetryBackoffCapMs,
                    loaded.backoff_cap_ms,
                    50,
                    600'000,
                    "stored retry backoff cap is invalid");
    if (!read.ok()) {
        return read;
    }
    read = read_int(settings_keys::kRetryStallTimeoutMs,
                    loaded.stall_timeout_ms,
                    1'000,
                    600'000,
                    "stored retry stall timeout is invalid");
    if (!read.ok()) {
        return read;
    }

    const RetrySettings defaults;
    const int base =
        loaded.base_backoff_ms.value_or(static_cast<int>(defaults.base_backoff.count()));
    const int cap = loaded.backoff_cap_ms.value_or(static_cast<int>(defaults.backoff_cap.count()));
    if (cap < base) {
        return corrupt_error("stored retry backoff cap is below the base backoff");
    }

    out = std::move(loaded);
    return DbResult{};
}

DbResult SettingsRepository::set_network_settings(const NetworkSettings& value) {
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    if (const std::optional<DbError> invalid = validate_network_settings(value);
        invalid.has_value()) {
        return DbResult{*invalid};
    }

    Transaction transaction;
    DbResult begun = database_->begin(transaction);
    if (!begun.ok()) {
        return begun;
    }
    const auto apply_text = [this](std::string_view key,
                                   const std::optional<std::string>& field) -> DbResult {
        return field.has_value() ? write_setting(*database_, key, *field)
                                 : delete_setting(*database_, key);
    };
    const auto apply_int = [this](std::string_view key,
                                  const std::optional<int>& field) -> DbResult {
        return field.has_value() ? write_setting(*database_, key, std::to_string(*field))
                                 : delete_setting(*database_, key);
    };
    DbResult written = apply_text(settings_keys::kNetUserAgent, value.user_agent);
    if (written.ok()) {
        written = apply_text(settings_keys::kNetProxy, value.proxy);
    }
    if (written.ok()) {
        written = apply_int(settings_keys::kNetConnections, value.connections);
    }
    if (written.ok()) {
        written =
            apply_int(settings_keys::kRetryMaxNoProgressAttempts, value.max_no_progress_attempts);
    }
    if (written.ok()) {
        written = apply_int(settings_keys::kRetryBaseBackoffMs, value.base_backoff_ms);
    }
    if (written.ok()) {
        written = apply_int(settings_keys::kRetryBackoffCapMs, value.backoff_cap_ms);
    }
    if (written.ok()) {
        written = apply_int(settings_keys::kRetryStallTimeoutMs, value.stall_timeout_ms);
    }
    if (!written.ok()) {
        return written;
    }
    return transaction.commit();
}

DbResult SettingsRepository::get_log_settings(LogSettings& out) {
    out = LogSettings{};
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    LogSettings loaded;
    const auto read_int = [this](std::string_view key,
                                 std::optional<int>& field,
                                 std::int64_t low,
                                 std::int64_t high,
                                 const char* message) -> DbResult {
        std::optional<std::int64_t> number;
        DbResult result = get_int64(key, number);
        if (!result.ok()) {
            return result;
        }
        if (number.has_value()) {
            if (*number < low || *number > high) {
                return corrupt_error(message);
            }
            field = static_cast<int>(*number);
        }
        return DbResult{};
    };
    DbResult read =
        read_int(settings_keys::kLogLevel, loaded.level, 0, 4, "stored log level is invalid");
    if (!read.ok()) {
        return read;
    }
    read = read_int(settings_keys::kLogMaxEvents,
                    loaded.max_events,
                    100,
                    1'000'000,
                    "stored log max events is invalid");
    if (!read.ok()) {
        return read;
    }
    out = std::move(loaded);
    return DbResult{};
}

DbResult SettingsRepository::set_log_settings(const LogSettings& value) {
    if (!database_->is_open()) {
        return internal_error("database is not open");
    }
    if (const std::optional<DbError> invalid = validate_log_settings(value); invalid.has_value()) {
        return DbResult{*invalid};
    }
    Transaction transaction;
    DbResult begun = database_->begin(transaction);
    if (!begun.ok()) {
        return begun;
    }
    const auto apply = [this](std::string_view key, const std::optional<int>& field) -> DbResult {
        return field.has_value() ? write_setting(*database_, key, std::to_string(*field))
                                 : delete_setting(*database_, key);
    };
    DbResult written = apply(settings_keys::kLogLevel, value.level);
    if (written.ok()) {
        written = apply(settings_keys::kLogMaxEvents, value.max_events);
    }
    if (!written.ok()) {
        return written;
    }
    return transaction.commit();
}

} // namespace flowget::db
