#include <flowget/db/settings_repository.h>

#include <charconv>
#include <system_error>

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

} // namespace flowget::db
