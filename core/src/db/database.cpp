#include <flowget/db/database.h>
#include <flowget/secret_mask.h>

#include <chrono>
#include <cstdlib>
#include <limits>
#include <utility>

#include <sqlite3.h>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace flowget::db {

std::string default_queue_database_path() {
#ifdef _WIN32
    char* raw = nullptr;
    std::size_t size = 0;
    std::string base;
    if (::_dupenv_s(&raw, &size, "LOCALAPPDATA") == 0 && raw != nullptr) {
        base = raw;
        std::free(raw);
    }
    if (base.empty()) {
        return {};
    }
    if (base.back() != '\\' && base.back() != '/') {
        base.push_back('\\');
    }
    base += "FlowGet\\flowget.db";
    return base;
#else
    const auto read_env = [](const char* name) {
        const char* value = std::getenv(name);
        return value == nullptr ? std::string{} : std::string{value};
    };
    const std::string xdg = read_env("XDG_DATA_HOME");
    if (!xdg.empty()) {
        std::string path = xdg;
        if (path.back() != '/') {
            path.push_back('/');
        }
        path += "flowget/flowget.db";
        return path;
    }
    const std::string home = read_env("HOME");
    if (home.empty()) {
        return {};
    }
    std::string path = home;
    if (path.back() != '/') {
        path.push_back('/');
    }
    path += ".local/share/flowget/flowget.db";
    return path;
#endif
}

namespace {

DbErrorCode classify_sqlite(int code, DbErrorCode unmapped) {
    switch (code & 0xFF) {
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
        return DbErrorCode::busy;
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB:
        return DbErrorCode::corrupt;
    case SQLITE_CONSTRAINT:
        return DbErrorCode::constraint;
    case SQLITE_IOERR:
    case SQLITE_READONLY:
    case SQLITE_FULL:
        return DbErrorCode::io;
    default:
        return unmapped;
    }
}

// SQLite text is whatever the caller put into the statement; passing it through the one masking
// gate keeps a URL with a password in it out of an error line (ADR-0009).
std::string sqlite_message(sqlite3* connection) {
    if (connection == nullptr) {
        return "database is not open";
    }
    return mask_urls_in_text(sqlite3_errmsg(connection));
}

DbError error_from(sqlite3* connection, int sqlite_code, DbErrorCode unmapped) {
    return DbError{classify_sqlite(sqlite_code, unmapped), sqlite_code, sqlite_message(connection)};
}

DbError internal_error(const char* message) {
    return DbError{DbErrorCode::internal, 0, message};
}

// Small RAII wrapper for the reads in verify_pragmas()/schema_version(), which are const and cannot
// go through Database::prepare().
class RawStatement {
public:
    RawStatement(sqlite3* connection, const char* sql) {
        if (sqlite3_prepare_v2(connection, sql, -1, &handle_, nullptr) != SQLITE_OK) {
            handle_ = nullptr;
        }
    }

    ~RawStatement() {
        if (handle_ != nullptr) {
            sqlite3_finalize(handle_);
        }
    }

    RawStatement(const RawStatement&) = delete;
    RawStatement& operator=(const RawStatement&) = delete;
    RawStatement(RawStatement&&) = delete;
    RawStatement& operator=(RawStatement&&) = delete;

    [[nodiscard]] bool prepared() const noexcept {
        return handle_ != nullptr;
    }

    [[nodiscard]] sqlite3_stmt* handle() const noexcept {
        return handle_;
    }

private:
    sqlite3_stmt* handle_ = nullptr;
};

DbResult read_int_pragma(sqlite3* connection, const char* sql, std::int64_t& value) {
    const RawStatement statement{connection, sql};
    if (!statement.prepared()) {
        return DbResult{
            error_from(connection, sqlite3_extended_errcode(connection), DbErrorCode::internal)};
    }
    if (sqlite3_step(statement.handle()) != SQLITE_ROW) {
        return DbResult{
            error_from(connection, sqlite3_extended_errcode(connection), DbErrorCode::internal)};
    }
    value = sqlite3_column_int64(statement.handle(), 0);
    return DbResult{};
}

DbResult read_text_pragma(sqlite3* connection, const char* sql, std::string& value) {
    const RawStatement statement{connection, sql};
    if (!statement.prepared()) {
        return DbResult{
            error_from(connection, sqlite3_extended_errcode(connection), DbErrorCode::internal)};
    }
    if (sqlite3_step(statement.handle()) != SQLITE_ROW) {
        return DbResult{
            error_from(connection, sqlite3_extended_errcode(connection), DbErrorCode::internal)};
    }
    const auto* text = sqlite3_column_text(statement.handle(), 0);
    if (text == nullptr) {
        value.clear();
        return DbResult{};
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): SQLite hands out UTF-8 bytes
    value = std::string{reinterpret_cast<const char*>(text),
                        static_cast<std::size_t>(sqlite3_column_bytes(statement.handle(), 0))};
    return DbResult{};
}

char lower_ascii(char value) {
    return value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a') : value;
}

bool ascii_case_equal(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (lower_ascii(left[i]) != lower_ascii(right[i])) {
            return false;
        }
    }
    return true;
}

DbResult pragma_mismatch(const char* name) {
    return DbResult{
        DbError{DbErrorCode::open_failed, 0, std::string{"pragma was not applied: "} + name}};
}

DbResult read_user_version(sqlite3* connection, int& version) {
    std::int64_t value = 0;
    DbResult read = read_int_pragma(connection, "PRAGMA user_version", value);
    if (!read.ok()) {
        return read;
    }
    version = static_cast<int>(value);
    return DbResult{};
}

} // namespace

const char* db_error_code_name(DbErrorCode code) noexcept {
    switch (code) {
    case DbErrorCode::open_failed:
        return "open_failed";
    case DbErrorCode::busy:
        return "busy";
    case DbErrorCode::corrupt:
        return "corrupt";
    case DbErrorCode::schema_too_new:
        return "schema_too_new";
    case DbErrorCode::migration_failed:
        return "migration_failed";
    case DbErrorCode::constraint:
        return "constraint";
    case DbErrorCode::invalid_argument:
        return "invalid_argument";
    case DbErrorCode::not_found:
        return "not_found";
    case DbErrorCode::io:
        return "io";
    case DbErrorCode::internal:
        return "internal";
    }
    return "unknown"; // unreachable: the switch covers every DbErrorCode value
}

int latest_schema_version(std::span<const Migration> migrations) noexcept {
    int latest = 0;
    for (const Migration& migration : migrations) {
        latest = migration.version > latest ? migration.version : latest;
    }
    return latest;
}

DbResult::DbResult(DbError error) : error_(std::move(error)), ok_(false) {}

Statement::~Statement() {
    if (handle_ != nullptr) {
        sqlite3_finalize(handle_);
    }
}

Statement::Statement(Statement&& other) noexcept
    : handle_(other.handle_), connection_(other.connection_),
      last_error_(std::move(other.last_error_)) {
    other.handle_ = nullptr;
    other.connection_ = nullptr;
}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        if (handle_ != nullptr) {
            sqlite3_finalize(handle_);
        }
        handle_ = other.handle_;
        connection_ = other.connection_;
        last_error_ = std::move(other.last_error_);
        other.handle_ = nullptr;
        other.connection_ = nullptr;
    }
    return *this;
}

DbResult Statement::bind_int64(int index, std::int64_t value) {
    if (handle_ == nullptr) {
        last_error_ = internal_error("statement is not prepared");
        return DbResult{last_error_};
    }
    const int result = sqlite3_bind_int64(handle_, index, value);
    if (result != SQLITE_OK) {
        last_error_ = error_from(connection_, result, DbErrorCode::internal);
        return DbResult{last_error_};
    }
    last_error_ = DbError{};
    return DbResult{};
}

DbResult Statement::bind_text(int index, std::string_view value) {
    if (handle_ == nullptr) {
        last_error_ = internal_error("statement is not prepared");
        return DbResult{last_error_};
    }
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        last_error_ = internal_error("text value is too long");
        return DbResult{last_error_};
    }
    const int result = sqlite3_bind_text(handle_,
                                         index,
                                         value.empty() ? "" : value.data(),
                                         static_cast<int>(value.size()),
                                         SQLITE_TRANSIENT);
    if (result != SQLITE_OK) {
        last_error_ = error_from(connection_, result, DbErrorCode::internal);
        return DbResult{last_error_};
    }
    last_error_ = DbError{};
    return DbResult{};
}

DbResult Statement::bind_null(int index) {
    if (handle_ == nullptr) {
        last_error_ = internal_error("statement is not prepared");
        return DbResult{last_error_};
    }
    const int result = sqlite3_bind_null(handle_, index);
    if (result != SQLITE_OK) {
        last_error_ = error_from(connection_, result, DbErrorCode::internal);
        return DbResult{last_error_};
    }
    last_error_ = DbError{};
    return DbResult{};
}

StepOutcome Statement::step() {
    if (handle_ == nullptr) {
        last_error_ = internal_error("statement is not prepared");
        return StepOutcome::error;
    }
    const int result = sqlite3_step(handle_);
    if (result == SQLITE_ROW) {
        last_error_ = DbError{};
        return StepOutcome::row;
    }
    if (result == SQLITE_DONE) {
        last_error_ = DbError{};
        return StepOutcome::done;
    }
    last_error_ = error_from(connection_, result, DbErrorCode::internal);
    return StepOutcome::error;
}

DbResult Statement::reset() {
    if (handle_ == nullptr) {
        last_error_ = internal_error("statement is not prepared");
        return DbResult{last_error_};
    }
    // sqlite3_reset returns the error code of the previous step, if any. The statement is reusable
    // either way; only a real failure is surfaced.
    const int result = sqlite3_reset(handle_);
    sqlite3_clear_bindings(handle_);
    if (result != SQLITE_OK) {
        last_error_ = error_from(connection_, result, DbErrorCode::internal);
        return DbResult{last_error_};
    }
    last_error_ = DbError{};
    return DbResult{};
}

std::int64_t Statement::column_int64(int index) const noexcept {
    return handle_ == nullptr ? 0 : sqlite3_column_int64(handle_, index);
}

std::string Statement::column_text(int index) const {
    if (handle_ == nullptr) {
        return {};
    }
    const auto* text = sqlite3_column_text(handle_, index);
    if (text == nullptr) {
        return {};
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): SQLite hands out UTF-8 bytes
    return std::string{reinterpret_cast<const char*>(text),
                       static_cast<std::size_t>(sqlite3_column_bytes(handle_, index))};
}

bool Statement::column_is_null(int index) const noexcept {
    return handle_ == nullptr || sqlite3_column_type(handle_, index) == SQLITE_NULL;
}

int Statement::column_count() const noexcept {
    return handle_ == nullptr ? 0 : sqlite3_column_count(handle_);
}

Transaction::~Transaction() {
    roll_back();
}

Transaction::Transaction(Transaction&& other) noexcept
    : connection_(other.connection_), database_(other.database_) {
    other.connection_ = nullptr;
    other.database_ = nullptr;
}

Transaction& Transaction::operator=(Transaction&& other) noexcept {
    if (this != &other) {
        roll_back();
        connection_ = other.connection_;
        database_ = other.database_;
        other.connection_ = nullptr;
        other.database_ = nullptr;
    }
    return *this;
}

DbResult Transaction::commit() {
    if (connection_ == nullptr || database_ == nullptr) {
        return DbResult{internal_error("no active transaction")};
    }
    Database* database = database_;
    sqlite3* connection = connection_;
    connection_ = nullptr;
    database_ = nullptr;

    const int result = sqlite3_exec(connection, "COMMIT", nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) {
        // A failed COMMIT leaves the transaction open in SQLite; roll it back here so the
        // connection is never handed back in an ambiguous state.
        sqlite3_exec(connection, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    database->in_transaction_ = false;
    if (result != SQLITE_OK) {
        return DbResult{error_from(connection, result, DbErrorCode::internal)};
    }
    return DbResult{};
}

void Transaction::roll_back() noexcept {
    if (connection_ != nullptr && database_ != nullptr) {
        sqlite3_exec(connection_, "ROLLBACK", nullptr, nullptr, nullptr);
        database_->in_transaction_ = false;
    }
    connection_ = nullptr;
    database_ = nullptr;
}

Database::~Database() {
    close();
}

Database::Database(Database&& other) noexcept
    : connection_(other.connection_), busy_timeout_ms_(other.busy_timeout_ms_),
      in_transaction_(other.in_transaction_) {
    other.connection_ = nullptr;
    other.busy_timeout_ms_ = 0;
    other.in_transaction_ = false;
}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        close();
        connection_ = other.connection_;
        busy_timeout_ms_ = other.busy_timeout_ms_;
        in_transaction_ = other.in_transaction_;
        other.connection_ = nullptr;
        other.busy_timeout_ms_ = 0;
        other.in_transaction_ = false;
    }
    return *this;
}

DbResult Database::open(std::string_view utf8_path,
                        std::unique_ptr<Database>& out,
                        const OpenOptions& options) {
    out.reset();
    if (utf8_path.empty()) {
        return DbResult{DbError{DbErrorCode::open_failed, 0, "path is empty"}};
    }

    auto database = std::make_unique<Database>();
    const std::string path{utf8_path};
#ifndef _WIN32
    // SQLite creates a database with 0644 (minus umask). ADR-0009 requires the profile database to
    // be owner-only on POSIX, so create a missing file ourselves with 0600 before SQLite opens it.
    // An existing file keeps its current mode; ":memory:" must not become a file on disk.
    if (path != ":memory:") {
        const int created = ::open(path.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
        if (created >= 0) {
            static_cast<void>(::close(created));
        }
    }
#endif
    sqlite3* connection = nullptr;
    // SQLITE_OPEN_NOMUTEX: one connection belongs to one thread (see the header), so SQLite's
    // serialised mode would only add locking to every call.
    const int opened =
        sqlite3_open_v2(path.c_str(),
                        &connection,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX,
                        nullptr);
    database->connection_ = connection;
    if (opened != SQLITE_OK) {
        // Whatever happened, the handle may exist and owns the message; read it before closing.
        const DbError error{DbErrorCode::open_failed, opened, sqlite_message(connection)};
        database->close();
        return DbResult{error};
    }
    sqlite3_extended_result_codes(connection, 1);

    int defensive = 0;
    const int configured = sqlite3_db_config(connection, SQLITE_DBCONFIG_DEFENSIVE, 1, &defensive);
    if (configured != SQLITE_OK || defensive != 1) {
        database->close();
        return DbResult{DbError{
            DbErrorCode::open_failed, configured, "could not enable SQLITE_DBCONFIG_DEFENSIVE"}};
    }

    const std::span<const Migration> migrations =
        options.migrations.empty() ? default_migrations() : options.migrations;
    const int latest = latest_schema_version(migrations);

    // The busy timeout is a connection setting, not a schema change, so it is safe to install
    // before the first read. Doing it here (rather than in apply_pragmas) matters: the user_version
    // read below can race another connection creating the WAL index, and without a timeout that
    // returns SQLITE_BUSY immediately.
    DbResult timeout = database->configure_busy_timeout(options.busy_timeout);
    if (!timeout.ok()) {
        database->close();
        return timeout;
    }

    // Read the version before any pragma can write: a file written by a newer FlowGet must be
    // rejected with its bytes untouched.
    int version = 0;
    DbResult version_read = read_user_version(connection, version);
    if (!version_read.ok()) {
        database->close();
        return version_read;
    }
    if (version > latest) {
        const DbError error{
            DbErrorCode::schema_too_new, 0, "database schema is newer than this build"};
        database->close();
        return DbResult{error};
    }

    DbResult pragmas = database->apply_pragmas();
    if (!pragmas.ok()) {
        database->close();
        return pragmas;
    }
    DbResult migrated = database->migrate(migrations);
    if (!migrated.ok()) {
        database->close();
        return migrated;
    }

    out = std::move(database);
    return DbResult{};
}

DbResult Database::execute(std::string_view sql) {
    if (connection_ == nullptr) {
        return DbResult{internal_error("database is not open")};
    }
    const std::string statement{sql};
    const int result = sqlite3_exec(connection_, statement.c_str(), nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) {
        return DbResult{make_error(result, DbErrorCode::internal)};
    }
    return DbResult{};
}

DbResult Database::prepare(std::string_view sql, Statement& out) {
    if (connection_ == nullptr) {
        return DbResult{internal_error("database is not open")};
    }
    if (out.prepared()) {
        return DbResult{internal_error("statement is already prepared")};
    }
    if (sql.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return DbResult{internal_error("statement is too long")};
    }
    sqlite3_stmt* handle = nullptr;
    const int result =
        sqlite3_prepare_v2(connection_, sql.data(), static_cast<int>(sql.size()), &handle, nullptr);
    if (result != SQLITE_OK) {
        return DbResult{make_error(result, DbErrorCode::internal)};
    }
    out.handle_ = handle;
    out.connection_ = connection_;
    out.last_error_ = DbError{};
    return DbResult{};
}

DbResult Database::begin(Transaction& out) {
    if (connection_ == nullptr) {
        return DbResult{internal_error("database is not open")};
    }
    if (out.active()) {
        return DbResult{internal_error("transaction is already active")};
    }
    if (in_transaction_) {
        return DbResult{internal_error("nested transactions are not supported")};
    }
    const int result = sqlite3_exec(connection_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) {
        return DbResult{make_error(result, DbErrorCode::internal)};
    }
    in_transaction_ = true;
    out.connection_ = connection_;
    out.database_ = this;
    return DbResult{};
}

int Database::schema_version() const noexcept {
    if (connection_ == nullptr) {
        return 0;
    }
    // No error object on this path: it is noexcept and error_from() allocates a message.
    const RawStatement statement{connection_, "PRAGMA user_version"};
    if (!statement.prepared() || sqlite3_step(statement.handle()) != SQLITE_ROW) {
        return 0;
    }
    return static_cast<int>(sqlite3_column_int64(statement.handle(), 0));
}

DbResult Database::verify_pragmas() const {
    if (connection_ == nullptr) {
        return DbResult{internal_error("database is not open")};
    }

    std::string journal_mode;
    if (!read_text_pragma(connection_, "PRAGMA journal_mode", journal_mode).ok()) {
        return pragma_mismatch("journal_mode");
    }
    if (!ascii_case_equal(journal_mode, "wal")) {
        return pragma_mismatch("journal_mode");
    }

    std::int64_t busy_timeout = 0;
    if (!read_int_pragma(connection_, "PRAGMA busy_timeout", busy_timeout).ok() ||
        busy_timeout != busy_timeout_ms_) {
        return pragma_mismatch("busy_timeout");
    }

    std::int64_t foreign_keys = 0;
    if (!read_int_pragma(connection_, "PRAGMA foreign_keys", foreign_keys).ok() ||
        foreign_keys != 1) {
        return pragma_mismatch("foreign_keys");
    }

    std::int64_t synchronous = 0;
    if (!read_int_pragma(connection_, "PRAGMA synchronous", synchronous).ok() ||
        synchronous != 2) { // 2 = FULL
        return pragma_mismatch("synchronous");
    }

    std::int64_t trusted_schema = 0;
    if (!read_int_pragma(connection_, "PRAGMA trusted_schema", trusted_schema).ok() ||
        trusted_schema != 0) {
        return pragma_mismatch("trusted_schema");
    }

    int defensive = 0;
    const int result = sqlite3_db_config(connection_, SQLITE_DBCONFIG_DEFENSIVE, -1, &defensive);
    if (result != SQLITE_OK || defensive != 1) {
        return pragma_mismatch("defensive");
    }

    return DbResult{};
}

DbError Database::make_error(int sqlite_code, DbErrorCode fallback) const {
    return error_from(connection_, sqlite_code, fallback);
}

DbResult Database::configure_busy_timeout(std::chrono::milliseconds busy_timeout) {
    if (busy_timeout.count() < 0 ||
        busy_timeout.count() > static_cast<std::int64_t>(std::numeric_limits<int>::max())) {
        return DbResult{DbError{DbErrorCode::open_failed, 0, "busy timeout out of range"}};
    }
    busy_timeout_ms_ = static_cast<int>(busy_timeout.count());
    if (sqlite3_busy_timeout(connection_, busy_timeout_ms_) != SQLITE_OK) {
        return DbResult{DbError{DbErrorCode::open_failed, 0, "could not set busy_timeout"}};
    }
    return DbResult{};
}

DbResult Database::apply_pragmas() {
    // WAL lets a reader connection work while a writer holds a transaction (ADR-0003). synchronous
    // FULL makes every state transition durable before it is reported: the queue must not lose a
    // "completed" mark on power loss. trusted_schema=OFF and DBCONFIG_DEFENSIVE stop a crafted
    // schema from running functions or attaching databases; the file is user data, not code.
    for (const char* statement : {"PRAGMA journal_mode = WAL",
                                  "PRAGMA foreign_keys = ON",
                                  "PRAGMA synchronous = FULL",
                                  "PRAGMA trusted_schema = OFF"}) {
        const DbResult result = execute(statement);
        if (!result.ok()) {
            return DbResult{DbError{
                DbErrorCode::open_failed, result.error().sqlite_code, result.error().message}};
        }
    }
    return verify_pragmas();
}

DbResult Database::migrate(std::span<const Migration> migrations) {
    if (!migrations.empty() && migrations.front().version != 1) {
        return DbResult{
            DbError{DbErrorCode::migration_failed, 0, "migration list must start at version 1"}};
    }
    for (std::size_t i = 1; i < migrations.size(); ++i) {
        if (migrations[i].version != migrations[i - 1].version + 1) {
            return DbResult{DbError{
                DbErrorCode::migration_failed, 0, "migration versions must be consecutive"}};
        }
    }

    int current = 0;
    const DbResult read = read_user_version(connection_, current);
    if (!read.ok()) {
        return DbResult{
            DbError{DbErrorCode::migration_failed, read.error().sqlite_code, read.error().message}};
    }

    for (const Migration& migration : migrations) {
        if (migration.version <= current) {
            continue;
        }
        Transaction transaction;
        const DbResult begun = begin(transaction);
        if (!begun.ok()) {
            return DbResult{DbError{
                DbErrorCode::migration_failed, begun.error().sqlite_code, begun.error().message}};
        }
        const DbResult applied = execute(migration.sql);
        const std::string version_statement =
            "PRAGMA user_version = " + std::to_string(migration.version);
        const DbResult versioned = applied.ok() ? execute(version_statement) : DbResult{applied};
        if (!versioned.ok()) {
            // The Transaction destructor rolls back, so neither the partial schema nor the
            // user_version bump survives.
            return DbResult{DbError{DbErrorCode::migration_failed,
                                    versioned.error().sqlite_code,
                                    versioned.error().message}};
        }
        const DbResult committed = transaction.commit();
        if (!committed.ok()) {
            return DbResult{DbError{DbErrorCode::migration_failed,
                                    committed.error().sqlite_code,
                                    committed.error().message}};
        }
        current = migration.version;
    }
    return DbResult{};
}

void Database::close() noexcept {
    if (connection_ != nullptr) {
        // close_v2 always releases the handle; an unfinalised statement keeps a small zombie until
        // it is finalised, which the lifetime rule in the header forbids.
        sqlite3_close_v2(connection_);
        connection_ = nullptr;
    }
    busy_timeout_ms_ = 0;
    in_transaction_ = false;
}

} // namespace flowget::db
