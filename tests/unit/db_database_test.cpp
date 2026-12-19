#include <flowget/db/database.h>

#include "support/temp_dir.h"
#include "support/timing.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::OpenOptions;
using flowget::db::Statement;
using flowget::db::StepOutcome;
using flowget::db::Transaction;

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

std::filesystem::path from_utf8(std::string_view utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

std::string utf8_string(std::u8string_view text) {
    return {text.begin(), text.end()};
}

std::unique_ptr<Database> open_database(const std::filesystem::path& path,
                                        const OpenOptions& options = {}) {
    std::unique_ptr<Database> database;
    const DbResult result = Database::open(to_utf8(path), database, options);
    EXPECT_TRUE(result.ok()) << flowget::db::db_error_code_name(result.error().code) << ": "
                             << result.error().message;
    return database;
}

std::int64_t query_int(Database& database, std::string_view sql) {
    Statement statement;
    if (!database.prepare(sql, statement).ok()) {
        return -1;
    }
    if (statement.step() != StepOutcome::row) {
        return -1;
    }
    return statement.column_int64(0);
}

std::string query_text(Database& database, std::string_view sql) {
    Statement statement;
    if (!database.prepare(sql, statement).ok()) {
        return {};
    }
    if (statement.step() != StepOutcome::row) {
        return {};
    }
    return statement.column_text(0);
}

double elapsed_ms(std::chrono::steady_clock::time_point start) {
    const auto elapsed = std::chrono::steady_clock::now() - start;
    return std::chrono::duration<double, std::milli>{elapsed}.count();
}

} // namespace

TEST(Database, FreshDatabaseHasLatestSchemaAndVerifiedPragmas) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    const auto database = open_database(path);
    ASSERT_NE(database, nullptr);

    EXPECT_EQ(database->schema_version(),
              flowget::db::latest_schema_version(flowget::db::default_migrations()));
    EXPECT_EQ(database->schema_version(), 4);

    EXPECT_EQ(query_int(*database,
                        "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND name IN "
                        "('downloads', 'settings', 'log_events', 'job_options', 'job_headers')"),
              5);
    EXPECT_EQ(query_int(*database,
                        "SELECT count(*) FROM pragma_table_info('downloads') WHERE name IN "
                        "('error_code', 'error_message', 'rate_limit_bps')"),
              3);
    EXPECT_EQ(query_int(*database,
                        "SELECT count(*) FROM sqlite_master WHERE type = 'index' AND name = "
                        "'downloads_by_state_priority'"),
              1);

    // Case-insensitive comparison: SQLite reports the canonical lower-case mode.
    EXPECT_EQ(query_text(*database, "PRAGMA journal_mode"), "wal");
    EXPECT_EQ(query_int(*database, "PRAGMA busy_timeout"), 5000);
    EXPECT_EQ(query_int(*database, "PRAGMA foreign_keys"), 1);
    EXPECT_EQ(query_int(*database, "PRAGMA synchronous"), 2); // FULL
    EXPECT_EQ(query_int(*database, "PRAGMA trusted_schema"), 0);

    const DbResult verified = database->verify_pragmas();
    EXPECT_TRUE(verified.ok()) << flowget::db::db_error_code_name(verified.error().code) << ": "
                               << verified.error().message;
}

TEST(Database, ReopeningIsIdempotentAndKeepsData) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    {
        const auto database = open_database(path);
        ASSERT_NE(database, nullptr);
        EXPECT_TRUE(
            database->execute("INSERT INTO settings (key, value) VALUES ('kb', '20')").ok());
    }

    const auto reopened = open_database(path);
    ASSERT_NE(reopened, nullptr);
    EXPECT_EQ(reopened->schema_version(), 4);
    EXPECT_EQ(query_text(*reopened, "SELECT value FROM settings WHERE key = 'kb'"), "20");
    EXPECT_EQ(query_int(*reopened,
                        "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND name IN "
                        "('downloads', 'settings', 'log_events', 'job_options', 'job_headers')"),
              5);
}

TEST(Database, CorruptFileIsRejectedWithoutCrash) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "corrupt.db";
    {
        std::ofstream file{path, std::ios::binary};
        ASSERT_TRUE(file.good());
        const std::string garbage(4096, 'Z');
        file.write(garbage.data(), static_cast<std::streamsize>(garbage.size()));
    }

    std::unique_ptr<Database> database;
    const DbResult result = Database::open(to_utf8(path), database);
    ASSERT_FALSE(result.ok());
    EXPECT_TRUE(result.error().code == DbErrorCode::corrupt ||
                result.error().code == DbErrorCode::open_failed);
    EXPECT_EQ(database, nullptr);
    EXPECT_FALSE(result.error().message.empty());
}

TEST(Database, MissingDirectoryIsOpenFailedWithoutPathInMessage) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "no-such-dir" / "queue.db";

    std::unique_ptr<Database> database;
    const DbResult result = Database::open(to_utf8(path), database);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::open_failed);
    EXPECT_EQ(database, nullptr);
    EXPECT_FALSE(result.error().message.empty());
    // A path can contain a query token when a caller passes something that is not a file name; the
    // message stays short and never echoes the path.
    EXPECT_EQ(result.error().message.find(to_utf8(path)), std::string::npos);
    EXPECT_LT(result.error().message.size(), std::size_t{200});
}

TEST(Database, ForeignKeysAreEnforced) {
    flowget::test::TempDir directory;
    const auto database = open_database(directory.path() / "queue.db");
    ASSERT_NE(database, nullptr);

    Statement statement;
    ASSERT_TRUE(database
                    ->prepare("INSERT INTO log_events (ts, level, download_id, message) VALUES "
                              "(?, ?, ?, ?)",
                              statement)
                    .ok());
    ASSERT_TRUE(statement.bind_int64(1, 1).ok());
    ASSERT_TRUE(statement.bind_int64(2, 2).ok());
    ASSERT_TRUE(statement.bind_int64(3, 999).ok()); // no such download
    ASSERT_TRUE(statement.bind_text(4, "orphan").ok());

    EXPECT_EQ(statement.step(), StepOutcome::error);
    EXPECT_EQ(statement.last_error().code, DbErrorCode::constraint);
    EXPECT_NE(statement.last_error().sqlite_code & 0xFF, 0); // a real SQLite result code
}

TEST(Database, WalReaderIsNotBlockedAndSecondWriterTimesOut) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    const auto writer = open_database(path);
    ASSERT_NE(writer, nullptr);
    ASSERT_TRUE(writer->execute("INSERT INTO settings (key, value) VALUES ('a', '1')").ok());

    OpenOptions short_timeout;
    short_timeout.busy_timeout = 150ms;
    const auto reader = open_database(path, short_timeout);
    const auto blocked = open_database(path, short_timeout);
    ASSERT_NE(reader, nullptr);
    ASSERT_NE(blocked, nullptr);

    Transaction write_transaction;
    ASSERT_TRUE(writer->begin(write_transaction).ok());
    ASSERT_TRUE(writer->execute("INSERT INTO settings (key, value) VALUES ('b', '2')").ok());

    // WAL: a read connection is not blocked by a writer holding an uncommitted transaction.
    EXPECT_EQ(query_text(*reader, "SELECT value FROM settings WHERE key = 'a'"), "1");

    Transaction second_writer;
    const auto start = std::chrono::steady_clock::now();
    const DbResult begin_result = blocked->begin(second_writer);
    const double waited_ms = elapsed_ms(start);

    ASSERT_FALSE(begin_result.ok());
    EXPECT_EQ(begin_result.error().code, DbErrorCode::busy);
    EXPECT_FALSE(second_writer.active());
    // The timeout is honoured: a zero timeout would return immediately. The upper bound is the
    // project formula (tasks/lessons.md 2026-12-03), not a loosened threshold.
    EXPECT_GE(waited_ms, 100.0);
    EXPECT_LE(waited_ms, static_cast<double>(flowget::test::expected_upper_bound(150)));

    EXPECT_TRUE(write_transaction.commit().ok());
    EXPECT_EQ(query_int(*reader, "SELECT count(*) FROM settings"), 2);
}

TEST(Database, NonAsciiDirectoryAndTextRoundTrip) {
    flowget::test::TempDir directory;
    const std::filesystem::path folder =
        directory.path() / from_utf8(utf8_string(u8"Türkçe-Кириллица"));
    ASSERT_TRUE(std::filesystem::create_directories(folder));
    const std::filesystem::path path = folder / from_utf8(utf8_string(u8"kuyruk-ğı.db"));

    const std::string text = utf8_string(u8"İstanbul — Кириллица ✓");
    {
        const auto database = open_database(path);
        ASSERT_NE(database, nullptr);
        Statement statement;
        ASSERT_TRUE(
            database->prepare("INSERT INTO settings (key, value) VALUES (?, ?)", statement).ok());
        ASSERT_TRUE(statement.bind_text(1, "selam").ok());
        ASSERT_TRUE(statement.bind_text(2, text).ok());
        ASSERT_EQ(statement.step(), StepOutcome::done);
    }

    const auto reopened = open_database(path);
    ASSERT_NE(reopened, nullptr);
    EXPECT_EQ(query_text(*reopened, "SELECT value FROM settings WHERE key = 'selam'"), text);
}

TEST(Database, SeparateConnectionsFromTwoThreadsStayConsistent) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    {
        const auto setup = open_database(path);
        ASSERT_NE(setup, nullptr);
    }

    constexpr int kRows = 200;
    std::atomic<bool> writer_done{false};
    std::atomic<bool> failed{false};
    std::string reader_error;

    std::thread writer{[&] {
        const auto database = open_database(path);
        if (database == nullptr) {
            failed = true;
            writer_done = true;
            return;
        }
        Statement insert;
        if (!database->prepare("INSERT INTO settings (key, value) VALUES (?, ?)", insert).ok()) {
            failed = true;
            writer_done = true;
            return;
        }
        for (int i = 0; i < kRows; ++i) {
            if (!insert.bind_text(1, "k" + std::to_string(i)).ok() ||
                !insert.bind_text(2, "v" + std::to_string(i)).ok() ||
                insert.step() != StepOutcome::done || !insert.reset().ok()) {
                failed = true;
                break;
            }
        }
        writer_done = true;
    }};

    std::thread reader{[&] {
        const auto database = open_database(path);
        if (database == nullptr) {
            failed = true;
            return;
        }
        std::int64_t previous = 0;
        while (!writer_done) {
            const std::int64_t count = query_int(*database, "SELECT count(*) FROM settings");
            if (count < previous || count > kRows) {
                reader_error = "non-monotonic row count: " + std::to_string(previous) + " -> " +
                               std::to_string(count);
                failed = true;
                return;
            }
            previous = count;
            std::this_thread::sleep_for(1ms);
        }
        if (query_int(*database, "SELECT count(*) FROM settings") != kRows) {
            reader_error = "final count is not " + std::to_string(kRows);
            failed = true;
        }
    }};

    writer.join();
    reader.join();

    EXPECT_FALSE(failed.load()) << reader_error;
    const auto database = open_database(path);
    ASSERT_NE(database, nullptr);
    EXPECT_EQ(query_int(*database, "SELECT count(*) FROM settings"), kRows);
}

TEST(Database, SabotagedPragmaIsCaughtByVerification) {
    flowget::test::TempDir directory;
    const auto database = open_database(directory.path() / "queue.db");
    ASSERT_NE(database, nullptr);
    ASSERT_TRUE(database->verify_pragmas().ok());

    ASSERT_TRUE(database->execute("PRAGMA foreign_keys = OFF").ok());
    const DbResult verified = database->verify_pragmas();
    ASSERT_FALSE(verified.ok());
    EXPECT_EQ(verified.error().code, DbErrorCode::open_failed);
    EXPECT_FALSE(verified.error().message.empty());
}

TEST(Database, InMemoryDatabaseCannotBeWalAndIsRejected) {
    // The only way to make "PRAGMA journal_mode = WAL" a no-op for a real open is an in-memory
    // database, which answers "memory". A silent downgrade would hide a broken pragma, so open must
    // fail rather than continue.
    std::unique_ptr<Database> database;
    const DbResult result = Database::open(":memory:", database);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::open_failed);
    EXPECT_EQ(database, nullptr);
}
