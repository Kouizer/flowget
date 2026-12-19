#include <flowget/db/database.h>
#include <flowget/sha256.h>

#include "support/temp_dir.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::Migration;
using flowget::db::OpenOptions;
using flowget::db::Statement;
using flowget::db::StepOutcome;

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

std::string read_file(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

std::int64_t query_int(Database& database, std::string_view sql) {
    Statement statement;
    if (!database.prepare(sql, statement).ok() || statement.step() != StepOutcome::row) {
        return -1;
    }
    return statement.column_int64(0);
}

std::string query_text(Database& database, std::string_view sql) {
    Statement statement;
    if (!database.prepare(sql, statement).ok() || statement.step() != StepOutcome::row) {
        return {};
    }
    return statement.column_text(0);
}

std::vector<Migration> first_migrations(std::size_t count) {
    const std::span<const Migration> all = flowget::db::default_migrations();
    if (all.size() < count) {
        // Red-first phase: the v1 migration does not exist yet. Return an empty list instead of
        // slicing past the end; the test then fails on the missing schema, which is the point.
        return {};
    }
    return {all.begin(), all.begin() + static_cast<std::ptrdiff_t>(count)};
}

OpenOptions options_for(const std::vector<Migration>& migrations) {
    OpenOptions options;
    options.migrations = migrations;
    return options;
}

} // namespace

TEST(Migration, InjectedV2UpgradesAndKeepsData) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    const std::string url = "https://example.test/file?token=raw-value";
    const std::string output = to_utf8(from_utf8(utf8_string(u8"İndirilenler/dosya.bin")));

    std::vector<Migration> v1 = first_migrations(1);
    {
        std::unique_ptr<Database> database;
        const DbResult result = Database::open(to_utf8(path), database, options_for(v1));
        ASSERT_TRUE(result.ok()) << result.error().message;
        ASSERT_EQ(database->schema_version(), 1);
        Statement insert;
        ASSERT_TRUE(database
                        ->prepare("INSERT INTO downloads (url, output_path, state, created_at, "
                                  "updated_at) VALUES (?, ?, 0, 1, 1)",
                                  insert)
                        .ok());
        ASSERT_TRUE(insert.bind_text(1, url).ok());
        ASSERT_TRUE(insert.bind_text(2, output).ok());
        ASSERT_EQ(insert.step(), StepOutcome::done);
    }

    std::vector<Migration> v1_v2 = v1;
    v1_v2.push_back(Migration{2, "CREATE TABLE v2_marker (value TEXT NOT NULL)"});

    std::unique_ptr<Database> upgraded;
    const DbResult result = Database::open(to_utf8(path), upgraded, options_for(v1_v2));
    ASSERT_TRUE(result.ok()) << result.error().message;
    ASSERT_NE(upgraded, nullptr);
    EXPECT_EQ(upgraded->schema_version(), 2);
    EXPECT_EQ(query_text(*upgraded, "SELECT url FROM downloads"), url);
    EXPECT_EQ(query_text(*upgraded, "SELECT output_path FROM downloads"), output);
    EXPECT_EQ(query_int(*upgraded,
                        "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND name = "
                        "'v2_marker'"),
              1);
}

TEST(Migration, BrokenMigrationRollsBackAndKeepsTheOldVersion) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    std::vector<Migration> v1 = first_migrations(1);
    std::vector<Migration> broken = v1;
    // Two statements: the first succeeds, the second is a syntax error. Without a rollback the
    // successful table would survive, so the test can tell "rolled back" apart from "nothing
    // happened to be written".
    broken.push_back(Migration{2, "CREATE TABLE half_written (id INTEGER); CREATE TABLE broken ("});

    std::unique_ptr<Database> database;
    const DbResult failed = Database::open(to_utf8(path), database, options_for(broken));
    ASSERT_FALSE(failed.ok());
    EXPECT_EQ(failed.error().code, DbErrorCode::migration_failed);
    EXPECT_EQ(database, nullptr);

    // The file is still schema v1: the failed migration's transaction was rolled back, so the
    // partial table never existed and user_version was not advanced.
    std::unique_ptr<Database> reopened;
    const DbResult result = Database::open(to_utf8(path), reopened, options_for(v1));
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(reopened->schema_version(), 1);
    EXPECT_EQ(query_int(*reopened,
                        "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND name = "
                        "'half_written'"),
              0);
}

TEST(Migration, RealMigrationsUpgradeV1RowsToLatestWithoutLoss) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    std::vector<Migration> v1 = first_migrations(1);
    ASSERT_EQ(v1.size(), std::size_t{1});
    {
        std::unique_ptr<Database> database;
        const DbResult result = Database::open(to_utf8(path), database, options_for(v1));
        ASSERT_TRUE(result.ok()) << result.error().message;
        Statement insert;
        ASSERT_TRUE(database
                        ->prepare("INSERT INTO downloads (url, output_path, state, priority, "
                                  "created_at, updated_at) VALUES (?, ?, 2, 7, 11, 13)",
                                  insert)
                        .ok());
        ASSERT_TRUE(insert.bind_text(1, "https://example.test/v1").ok());
        ASSERT_TRUE(insert.bind_text(2, "out/v1.bin").ok());
        ASSERT_EQ(insert.step(), StepOutcome::done);
    }

    std::unique_ptr<Database> upgraded;
    const DbResult result = Database::open(to_utf8(path), upgraded);
    ASSERT_TRUE(result.ok()) << result.error().message;
    ASSERT_NE(upgraded, nullptr);
    EXPECT_EQ(upgraded->schema_version(), 4);
    EXPECT_EQ(query_text(*upgraded, "SELECT url FROM downloads"), "https://example.test/v1");
    EXPECT_EQ(query_text(*upgraded, "SELECT output_path FROM downloads"), "out/v1.bin");
    EXPECT_EQ(query_int(*upgraded, "SELECT state FROM downloads"), 2);
    EXPECT_EQ(query_int(*upgraded, "SELECT priority FROM downloads"), 7);
    EXPECT_EQ(query_int(*upgraded, "SELECT created_at FROM downloads"), 11);
    EXPECT_EQ(query_int(*upgraded, "SELECT updated_at FROM downloads"), 13);
    // v1 rows carry the v2 defaults: empty error columns (read as ErrorCode::ok).
    EXPECT_EQ(query_text(*upgraded, "SELECT error_code FROM downloads"), "");
    EXPECT_EQ(query_text(*upgraded, "SELECT error_message FROM downloads"), "");
    EXPECT_EQ(query_int(*upgraded, "SELECT rate_limit_bps FROM downloads"), 0);
    EXPECT_EQ(query_int(*upgraded,
                        "SELECT count(*) FROM sqlite_master WHERE type = 'index' AND name = "
                        "'downloads_by_state_priority'"),
              1);
    // v4 adds the per-job option tables; old rows have no option rows and read as defaults.
    EXPECT_EQ(query_int(*upgraded,
                        "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND name IN "
                        "('job_options', 'job_headers')"),
              2);
    EXPECT_EQ(query_int(*upgraded, "SELECT count(*) FROM job_options"), 0);
    EXPECT_EQ(query_int(*upgraded, "SELECT count(*) FROM job_headers"), 0);
}

TEST(Migration, RealV4MigrationCreatesJobOptionTablesAndKeepsV3Rows) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    std::vector<Migration> v1_v3 = first_migrations(3);
    ASSERT_EQ(v1_v3.size(), std::size_t{3});
    {
        std::unique_ptr<Database> database;
        const DbResult result = Database::open(to_utf8(path), database, options_for(v1_v3));
        ASSERT_TRUE(result.ok()) << result.error().message;
        ASSERT_EQ(database->schema_version(), 3);
        Statement insert;
        ASSERT_TRUE(database
                        ->prepare("INSERT INTO downloads (url, output_path, state, priority, "
                                  "created_at, updated_at, error_code, error_message, "
                                  "rate_limit_bps) VALUES (?, ?, 2, 4, 21, 23, '', '', 777)",
                                  insert)
                        .ok());
        ASSERT_TRUE(insert.bind_text(1, "https://example.test/v3").ok());
        ASSERT_TRUE(insert.bind_text(2, "out/v3.bin").ok());
        ASSERT_EQ(insert.step(), StepOutcome::done);
    }

    std::unique_ptr<Database> upgraded;
    const DbResult result = Database::open(to_utf8(path), upgraded);
    ASSERT_TRUE(result.ok()) << result.error().message;
    ASSERT_NE(upgraded, nullptr);
    EXPECT_EQ(upgraded->schema_version(), 4);
    EXPECT_EQ(query_text(*upgraded, "SELECT url FROM downloads"), "https://example.test/v3");
    EXPECT_EQ(query_text(*upgraded, "SELECT output_path FROM downloads"), "out/v3.bin");
    EXPECT_EQ(query_int(*upgraded, "SELECT rate_limit_bps FROM downloads"), 777);
    EXPECT_EQ(query_int(*upgraded,
                        "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND name IN "
                        "('job_options', 'job_headers')"),
              2);
    EXPECT_EQ(query_int(*upgraded, "SELECT count(*) FROM job_options"), 0);
    EXPECT_EQ(query_int(*upgraded, "SELECT count(*) FROM job_headers"), 0);
    // Both new tables cascade deletes from downloads. A v3 row has no option row yet.
    EXPECT_EQ(query_int(*upgraded,
                        "SELECT count(*) FROM pragma_foreign_key_list('job_options') WHERE "
                        "\"table\" = 'downloads' AND on_delete = 'CASCADE'"),
              1);
    EXPECT_EQ(query_int(*upgraded,
                        "SELECT count(*) FROM pragma_foreign_key_list('job_headers') WHERE "
                        "\"table\" = 'downloads' AND on_delete = 'CASCADE'"),
              1);
}

TEST(Migration, RealV3MigrationAddsZeroRateLimitToV2RowsWithoutLoss) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    std::vector<Migration> v1_v2 = first_migrations(2);
    ASSERT_EQ(v1_v2.size(), std::size_t{2});
    {
        std::unique_ptr<Database> database;
        const DbResult result = Database::open(to_utf8(path), database, options_for(v1_v2));
        ASSERT_TRUE(result.ok()) << result.error().message;
        ASSERT_EQ(database->schema_version(), 2);
        Statement insert;
        ASSERT_TRUE(database
                        ->prepare("INSERT INTO downloads (url, output_path, state, priority, "
                                  "created_at, updated_at, error_code, error_message) "
                                  "VALUES (?, ?, 2, 4, 21, 23, '', '')",
                                  insert)
                        .ok());
        ASSERT_TRUE(insert.bind_text(1, "https://example.test/v2").ok());
        ASSERT_TRUE(insert.bind_text(2, "out/v2.bin").ok());
        ASSERT_EQ(insert.step(), StepOutcome::done);
    }

    std::unique_ptr<Database> upgraded;
    const DbResult result = Database::open(to_utf8(path), upgraded);
    ASSERT_TRUE(result.ok()) << result.error().message;
    ASSERT_NE(upgraded, nullptr);
    EXPECT_EQ(upgraded->schema_version(), 4);
    EXPECT_EQ(query_text(*upgraded, "SELECT url FROM downloads"), "https://example.test/v2");
    EXPECT_EQ(query_text(*upgraded, "SELECT output_path FROM downloads"), "out/v2.bin");
    EXPECT_EQ(query_int(*upgraded, "SELECT state FROM downloads"), 2);
    EXPECT_EQ(query_int(*upgraded, "SELECT priority FROM downloads"), 4);
    EXPECT_EQ(query_int(*upgraded, "SELECT created_at FROM downloads"), 21);
    EXPECT_EQ(query_int(*upgraded, "SELECT updated_at FROM downloads"), 23);
    EXPECT_EQ(query_text(*upgraded, "SELECT error_code FROM downloads"), "");
    EXPECT_EQ(query_text(*upgraded, "SELECT error_message FROM downloads"), "");
    EXPECT_EQ(query_int(*upgraded, "SELECT rate_limit_bps FROM downloads"), 0);
}

TEST(Migration, NewerSchemaIsRejectedBeforeTheFileIsTouched) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    {
        std::unique_ptr<Database> database;
        const DbResult result = Database::open(to_utf8(path), database);
        ASSERT_TRUE(result.ok()) << result.error().message;
        const int latest = flowget::db::latest_schema_version(flowget::db::default_migrations());
        ASSERT_EQ(latest, 4);
        // Simulate a database written by a newer FlowGet.
        ASSERT_TRUE(database->execute("PRAGMA user_version = 5").ok());
    }

    const std::string before = read_file(path);
    ASSERT_FALSE(before.empty());
    const std::string digest_before = flowget::Sha256::hex_digest(before.data(), before.size());

    std::unique_ptr<Database> database;
    const DbResult result = Database::open(to_utf8(path), database);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::schema_too_new);
    EXPECT_EQ(database, nullptr);

    const std::string after = read_file(path);
    EXPECT_EQ(after.size(), before.size());
    EXPECT_EQ(flowget::Sha256::hex_digest(after.data(), after.size()), digest_before);
}
