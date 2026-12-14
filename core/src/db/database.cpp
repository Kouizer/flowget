#include <flowget/db/database.h>

#include <utility>

namespace flowget::db {

namespace {

DbError not_implemented() {
    return DbError{DbErrorCode::internal, 0, "database layer is not implemented yet"};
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

Statement::~Statement() = default;

Statement::Statement(Statement&& other) noexcept
    : handle_(other.handle_), connection_(other.connection_),
      last_error_(std::move(other.last_error_)) {
    other.handle_ = nullptr;
    other.connection_ = nullptr;
}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        handle_ = other.handle_;
        connection_ = other.connection_;
        last_error_ = std::move(other.last_error_);
        other.handle_ = nullptr;
        other.connection_ = nullptr;
    }
    return *this;
}

DbResult Statement::bind_int64(int index, std::int64_t value) {
    static_cast<void>(index);
    static_cast<void>(value);
    last_error_ = not_implemented();
    return DbResult{last_error_};
}

DbResult Statement::bind_text(int index, std::string_view value) {
    static_cast<void>(index);
    static_cast<void>(value);
    last_error_ = not_implemented();
    return DbResult{last_error_};
}

DbResult Statement::bind_null(int index) {
    static_cast<void>(index);
    last_error_ = not_implemented();
    return DbResult{last_error_};
}

StepOutcome Statement::step() {
    last_error_ = not_implemented();
    return StepOutcome::error;
}

DbResult Statement::reset() {
    last_error_ = not_implemented();
    return DbResult{last_error_};
}

std::int64_t Statement::column_int64(int index) const noexcept {
    static_cast<void>(index);
    return 0;
}

std::string Statement::column_text(int index) const {
    static_cast<void>(index);
    return {};
}

bool Statement::column_is_null(int index) const noexcept {
    static_cast<void>(index);
    return true;
}

int Statement::column_count() const noexcept {
    return 0;
}

Transaction::~Transaction() = default;

Transaction::Transaction(Transaction&& other) noexcept
    : connection_(other.connection_), database_(other.database_) {
    other.connection_ = nullptr;
    other.database_ = nullptr;
}

Transaction& Transaction::operator=(Transaction&& other) noexcept {
    if (this != &other) {
        connection_ = other.connection_;
        database_ = other.database_;
        other.connection_ = nullptr;
        other.database_ = nullptr;
    }
    return *this;
}

DbResult Transaction::commit() {
    return DbResult{not_implemented()};
}

Database::~Database() {
    close();
}

Database::Database(Database&& other) noexcept
    : connection_(other.connection_), in_transaction_(other.in_transaction_) {
    other.connection_ = nullptr;
    other.in_transaction_ = false;
}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        close();
        connection_ = other.connection_;
        in_transaction_ = other.in_transaction_;
        other.connection_ = nullptr;
        other.in_transaction_ = false;
    }
    return *this;
}

DbResult Database::open(std::string_view utf8_path,
                        std::unique_ptr<Database>& out,
                        const OpenOptions& options) {
    static_cast<void>(utf8_path);
    static_cast<void>(out);
    static_cast<void>(options);
    return DbResult{not_implemented()};
}

DbResult Database::execute(std::string_view sql) {
    static_cast<void>(sql);
    return DbResult{not_implemented()};
}

DbResult Database::prepare(std::string_view sql, Statement& out) {
    static_cast<void>(sql);
    static_cast<void>(out);
    return DbResult{not_implemented()};
}

DbResult Database::begin(Transaction& out) {
    static_cast<void>(out);
    return DbResult{not_implemented()};
}

int Database::schema_version() const noexcept {
    return 0;
}

DbResult Database::verify_pragmas() const {
    return DbResult{not_implemented()};
}

std::string Database::error_message() const {
    return {};
}

DbError Database::make_error(int sqlite_code, DbErrorCode fallback) const {
    return DbError{fallback, sqlite_code, error_message()};
}

DbResult Database::apply_pragmas() {
    return DbResult{not_implemented()};
}

DbResult Database::migrate(std::span<const Migration> migrations) {
    static_cast<void>(migrations);
    return DbResult{not_implemented()};
}

void Database::close() noexcept {}

} // namespace flowget::db
