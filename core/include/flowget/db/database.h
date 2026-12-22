#ifndef FLOWGET_DB_DATABASE_H
#define FLOWGET_DB_DATABASE_H

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

struct sqlite3;
struct sqlite3_stmt;

// SQLite foundation for the M2 queue (ADR-0003, ADR-0008, ADR-0009).
//
// Design rules, all enforced by tests in tests/unit/db_*_test.cpp:
//   * No exceptions. Every operation reports a DbResult (success or DbError) or a StepOutcome.
//   * RAII. Database owns the connection and closes it with sqlite3_close_v2; Statement finalises
//     the prepared query; Transaction rolls back unless commit() was called.
//   * One connection = one thread. Connections are opened with SQLITE_OPEN_NOMUTEX, so sharing a
//     Database or a Statement between threads is a data race, not a serialised call. A second
//     thread opens its own Database (ADR-0003: one writer thread plus reader connections).
//   * Paths are UTF-8 (sqlite3_open_v2 expects UTF-8 on every platform). They go through the same
//     convention as IStorage, so Turkish/Cyrillic file names survive on Windows.
//   * SQLite messages are masked before they leave this layer: they may echo SQL text or bound
//     values, so only the short code/message is surfaced and it passes through mask_urls_in_text.
namespace flowget::db {

// Error taxonomy of the database layer. `open_failed` covers "the file could not be opened"
// (missing directory, permissions, cannot create) and failed pragma verification; `busy` is a lock
// timeout (SQLITE_BUSY/SQLITE_LOCKED); `corrupt` is SQLITE_CORRUPT/SQLITE_NOTADB; `io` covers
// SQLITE_IOERR/READONLY/FULL; `constraint` covers every SQLITE_CONSTRAINT variant.
enum class DbErrorCode {
    open_failed = 0,
    busy,
    corrupt,
    schema_too_new,
    migration_failed,
    constraint,
    invalid_argument,
    not_found,
    io,
    internal,
};

const char* db_error_code_name(DbErrorCode code) noexcept;

struct DbError {
    DbErrorCode code = DbErrorCode::internal;
    // Primary or extended SQLite result code (e.g. SQLITE_CONSTRAINT_FOREIGNKEY). 0 when the
    // failure did not come from SQLite. Kept as `int` because SQLite uses plain ints.
    int sqlite_code = 0;
    // Short, masked text. Never contains the SQL statement or the bound values.
    std::string message;
};

// Success-or-error, without exceptions (the same shape as StorageResult, minus the value).
class DbResult {
public:
    DbResult() noexcept = default;
    explicit DbResult(DbError error);

    [[nodiscard]] bool ok() const noexcept {
        return ok_;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return ok_;
    }

    [[nodiscard]] const DbError& error() const noexcept {
        return error_;
    }

private:
    DbError error_;
    bool ok_ = true;
};

// One forward-only schema step. `version` must be 1, 2, 3, ... with no gap; `sql` may contain
// several statements (SQLite executes them in order and stops at the first error).
struct Migration {
    int version = 0;
    std::string_view sql;
};

// The production list. S9a ships v1, S9b appends v2 and S9d appends v3. Tests inject their own
// lists to simulate an upgrade and to break a migration on purpose.
[[nodiscard]] std::span<const Migration> default_migrations() noexcept;

// Highest version in `migrations`; 0 for an empty list.
[[nodiscard]] int latest_schema_version(std::span<const Migration> migrations) noexcept;

struct OpenOptions {
    // SQLITE_BUSY timeout in milliseconds. Production uses 5000 (ADR-0003); tests shorten it so a
    // lock conflict fails fast.
    std::chrono::milliseconds busy_timeout{5'000};
    // Empty -> default_migrations().
    std::span<const Migration> migrations;
};

// Per-user queue database path (ADR-0009): %LOCALAPPDATA%\FlowGet\flowget.db on Windows,
// $XDG_DATA_HOME/flowget/flowget.db or $HOME/.local/share/flowget/flowget.db on POSIX. Returns an
// empty string when the environment does not provide a profile directory. Creates nothing.
[[nodiscard]] std::string default_queue_database_path();

// Creates the parent directory of default_queue_database_path() when missing and returns the
// database path. The profile directory is owner-only on POSIX (0700); on Windows it inherits the
// user's profile ACL under %LOCALAPPDATA%. Returns an empty string and fills `error` when the
// environment has no profile directory or the directory cannot be created/secured.
[[nodiscard]] std::string prepare_default_queue_database_path(std::string& error);

enum class StepOutcome {
    // A row is available; read it with the column_* accessors.
    row,
    // Statement finished. Call reset() to run it again.
    done,
    // SQLITE_BUSY/LOCKED/IO/etc. See Statement::last_error().
    error,
};

class Database;

// A prepared statement. It borrows the connection and must not outlive its Database: finalising a
// statement after sqlite3_close_v2 would touch freed memory. Move-only, like Database.
class Statement {
public:
    Statement() noexcept = default;
    ~Statement();

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;

    [[nodiscard]] bool prepared() const noexcept {
        return handle_ != nullptr;
    }

    // Bind indexes are 1-based, matching SQLite. bind_text copies the bytes, so the caller's buffer
    // may die immediately.
    DbResult bind_int64(int index, std::int64_t value);
    DbResult bind_text(int index, std::string_view value);
    DbResult bind_null(int index);

    // Runs to the next row or to completion. `error` means last_error() explains why.
    StepOutcome step();

    // Returns the statement to its post-prepare state: resets the cursor and clears all bindings.
    DbResult reset();

    [[nodiscard]] std::int64_t column_int64(int index) const noexcept;
    // Copies the text. A NULL column reads as an empty string; callers that care use
    // column_is_null.
    [[nodiscard]] std::string column_text(int index) const;
    [[nodiscard]] bool column_is_null(int index) const noexcept;
    [[nodiscard]] int column_count() const noexcept;

    // Error of the last prepare/step/bind/reset. Cleared by a successful step.
    [[nodiscard]] const DbError& last_error() const noexcept {
        return last_error_;
    }

private:
    friend class Database;

    sqlite3_stmt* handle_ = nullptr;
    sqlite3* connection_ = nullptr;
    DbError last_error_;
};

// An explicit write transaction. Begins with BEGIN IMMEDIATE (a writer must fail at begin, not
// half-way through an upgrade) and rolls back in the destructor unless commit() succeeded. A failed
// commit() also rolls back: the caller gets the error, the connection is never left in a
// transaction. Nested transactions are rejected: the queue layer batches explicitly instead of
// relying on savepoints.
class Transaction {
public:
    Transaction() noexcept = default;
    ~Transaction();

    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    Transaction(Transaction&& other) noexcept;
    Transaction& operator=(Transaction&& other) noexcept;

    [[nodiscard]] bool active() const noexcept {
        return database_ != nullptr;
    }

    DbResult commit();

private:
    friend class Database;

    void roll_back() noexcept;

    sqlite3* connection_ = nullptr;
    Database* database_ = nullptr;
};

class Database {
public:
    Database() noexcept = default;
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) noexcept;

    // Opens (creating when missing) the database at `utf8_path`, applies and verifies the pragmas,
    // then runs the forward-only migrations. `out` is set only on success. A file whose
    // user_version is higher than the newest known migration is rejected with schema_too_new
    // before any pragma writes or migration runs (the bytes on disk are left alone).
    [[nodiscard]] static DbResult open(std::string_view utf8_path,
                                       std::unique_ptr<Database>& out,
                                       const OpenOptions& options = {});

    // Runs one or more statements without binding. Used by migrations and by tests that need to
    // corrupt a pragma or bump user_version on purpose.
    DbResult execute(std::string_view sql);

    // Prepares `sql` into `out`. `out` must not be prepared already.
    DbResult prepare(std::string_view sql, Statement& out);

    // Starts a write transaction. Fails with internal when this connection already has one.
    DbResult begin(Transaction& out);

    [[nodiscard]] int schema_version() const noexcept;

    // Re-reads journal_mode/busy_timeout/foreign_keys/synchronous/trusted_schema/defensive and
    // returns open_failed describing the first mismatch. open() calls this once; the public entry
    // point exists so a test can sabotage one pragma and prove nothing is silently accepted.
    [[nodiscard]] DbResult verify_pragmas() const;

    [[nodiscard]] bool is_open() const noexcept {
        return connection_ != nullptr;
    }

private:
    friend class Statement;
    friend class Transaction;

    [[nodiscard]] DbError make_error(int sqlite_code, DbErrorCode fallback) const;
    DbResult configure_busy_timeout(std::chrono::milliseconds busy_timeout);
    DbResult apply_pragmas();
    DbResult migrate(std::span<const Migration> migrations);
    void close() noexcept;

    sqlite3* connection_ = nullptr;
    int busy_timeout_ms_ = 0;
    bool in_transaction_ = false;
};

} // namespace flowget::db

#endif /* FLOWGET_DB_DATABASE_H */
