#include <flowget/db/database.h>

#include "support/temp_dir.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace {

using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::Statement;
using flowget::db::StepOutcome;
using flowget::db::Transaction;

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

std::unique_ptr<Database> open_database(const std::filesystem::path& path) {
    std::unique_ptr<Database> database;
    const DbResult result = Database::open(to_utf8(path), database);
    EXPECT_TRUE(result.ok()) << result.error().message;
    return database;
}

std::int64_t query_int(Database& database, std::string_view sql) {
    Statement statement;
    if (!database.prepare(sql, statement).ok() || statement.step() != StepOutcome::row) {
        return -1;
    }
    return statement.column_int64(0);
}

} // namespace

TEST(Transaction, CommitMakesWritesVisibleToAnotherConnection) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    const auto writer = open_database(path);
    ASSERT_NE(writer, nullptr);
    const auto reader = open_database(path);
    ASSERT_NE(reader, nullptr);

    Transaction transaction;
    ASSERT_TRUE(writer->begin(transaction).ok());
    EXPECT_TRUE(transaction.active());
    ASSERT_TRUE(writer->execute("INSERT INTO settings (key, value) VALUES ('x', '1')").ok());
    // Nothing is visible outside the transaction yet.
    EXPECT_EQ(query_int(*reader, "SELECT count(*) FROM settings"), 0);

    ASSERT_TRUE(transaction.commit().ok());
    EXPECT_FALSE(transaction.active());
    EXPECT_EQ(query_int(*reader, "SELECT count(*) FROM settings"), 1);
}

TEST(Transaction, DestructorRollsBack) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";

    const auto database = open_database(path);
    ASSERT_NE(database, nullptr);
    {
        Transaction transaction;
        ASSERT_TRUE(database->begin(transaction).ok());
        ASSERT_TRUE(database->execute("INSERT INTO settings (key, value) VALUES ('y', '2')").ok());
        // No commit: the destructor must roll back, and the connection must stay usable.
    }
    EXPECT_EQ(query_int(*database, "SELECT count(*) FROM settings"), 0);
    EXPECT_TRUE(database->execute("INSERT INTO settings (key, value) VALUES ('z', '3')").ok());
    EXPECT_EQ(query_int(*database, "SELECT count(*) FROM settings"), 1);
}

TEST(Transaction, NestedBeginIsRejectedAndTheOuterTransactionSurvives) {
    flowget::test::TempDir directory;
    const auto database = open_database(directory.path() / "queue.db");
    ASSERT_NE(database, nullptr);

    Transaction outer;
    ASSERT_TRUE(database->begin(outer).ok());

    Transaction inner;
    const DbResult nested = database->begin(inner);
    ASSERT_FALSE(nested.ok());
    EXPECT_EQ(nested.error().code, DbErrorCode::internal);
    EXPECT_FALSE(inner.active());
    EXPECT_TRUE(outer.active());

    ASSERT_TRUE(database->execute("INSERT INTO settings (key, value) VALUES ('n', '1')").ok());
    ASSERT_TRUE(outer.commit().ok());
    EXPECT_EQ(query_int(*database, "SELECT count(*) FROM settings"), 1);
}

TEST(Transaction, CommitWithoutBeginFails) {
    Transaction transaction;
    const DbResult result = transaction.commit();
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::internal);
}
