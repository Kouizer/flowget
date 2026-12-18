#include <flowget/db/download_repository.h>
#include <flowget/db/settings_repository.h>

#include "db_repository_support.h"
#include "support/temp_dir.h"

#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::DownloadRepository;
using flowget::db::SettingsRepository;
using flowget::db::settings_keys::kQueueMaxConcurrent;
using flowget::db::settings_keys::kQueuePaused;
using flowget::db::settings_keys::kRateGlobalBps;
using flowget::db::settings_keys::kScheduleDaysMask;
using flowget::db::settings_keys::kScheduleEnabled;
using flowget::db::settings_keys::kScheduleEndMin;
using flowget::db::settings_keys::kScheduleStartMin;

std::string require_text(SettingsRepository& settings, std::string_view key) {
    std::optional<std::string> value;
    const DbResult result = settings.get(key, value);
    EXPECT_TRUE(result.ok()) << result.error().message;
    EXPECT_TRUE(value.has_value());
    return value.value_or(std::string{});
}

TEST(SettingsRepository, KeyConstantsMatchThePersistedNames) {
    EXPECT_EQ(kQueueMaxConcurrent, "queue.max_concurrent");
    EXPECT_EQ(kQueuePaused, "queue.paused");
    EXPECT_EQ(kRateGlobalBps, "rate.global_bps");
    EXPECT_EQ(kScheduleEnabled, "schedule.enabled");
    EXPECT_EQ(kScheduleStartMin, "schedule.start_min");
    EXPECT_EQ(kScheduleEndMin, "schedule.end_min");
    EXPECT_EQ(kScheduleDaysMask, "schedule.days_mask");
}

TEST(SettingsRepository, WritesReadsAndOverwritesValuesOnTheSharedConnection) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    std::optional<std::string> value;
    ASSERT_TRUE(settings.get(kRateGlobalBps, value).ok());
    EXPECT_FALSE(value.has_value());

    ASSERT_TRUE(settings.set(kRateGlobalBps, "4096").ok());
    ASSERT_TRUE(settings.get(kRateGlobalBps, value).ok());
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(*value, "4096");

    // The write is visible on the same connection the job repository uses.
    ASSERT_TRUE(settings.set(kRateGlobalBps, "8192").ok());
    EXPECT_EQ(require_text(settings, kRateGlobalBps), "8192");

    // A single write is durable immediately: a second connection sees it.
    const auto reader = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(reader, nullptr);
    SettingsRepository reader_settings{reader->connection()};
    EXPECT_EQ(require_text(reader_settings, kRateGlobalBps), "8192");

    // Overwriting does not duplicate the row.
    std::vector<std::pair<std::string, std::string>> listed;
    ASSERT_TRUE(settings.list_prefix("rate.", listed).ok());
    ASSERT_EQ(listed.size(), std::size_t{1});
    EXPECT_EQ(listed[0].second, "8192");
}

TEST(SettingsRepository, TypedGettersParseStrictlyAndReportCorruptValues) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    std::optional<std::int64_t> number;
    std::optional<bool> flag;
    ASSERT_TRUE(settings.get_int64(kQueueMaxConcurrent, number).ok());
    EXPECT_FALSE(number.has_value());
    ASSERT_TRUE(settings.get_bool(kQueuePaused, flag).ok());
    EXPECT_FALSE(flag.has_value());

    ASSERT_TRUE(settings.set(kQueueMaxConcurrent, "3").ok());
    ASSERT_TRUE(settings.get_int64(kQueueMaxConcurrent, number).ok());
    ASSERT_TRUE(number.has_value());
    EXPECT_EQ(*number, 3);

    ASSERT_TRUE(settings.set(kQueueMaxConcurrent, "-7").ok());
    ASSERT_TRUE(settings.get_int64(kQueueMaxConcurrent, number).ok());
    EXPECT_EQ(*number, -7);

    ASSERT_TRUE(
        settings.set(kQueueMaxConcurrent, std::to_string(std::numeric_limits<std::int64_t>::max()))
            .ok());
    ASSERT_TRUE(settings.get_int64(kQueueMaxConcurrent, number).ok());
    EXPECT_EQ(*number, std::numeric_limits<std::int64_t>::max());

    ASSERT_TRUE(
        settings.set(kQueueMaxConcurrent, std::to_string(std::numeric_limits<std::int64_t>::min()))
            .ok());
    ASSERT_TRUE(settings.get_int64(kQueueMaxConcurrent, number).ok());
    EXPECT_EQ(*number, std::numeric_limits<std::int64_t>::min());

    ASSERT_TRUE(settings.set(kQueuePaused, "1").ok());
    ASSERT_TRUE(settings.get_bool(kQueuePaused, flag).ok());
    ASSERT_TRUE(flag.has_value());
    EXPECT_TRUE(*flag);
    ASSERT_TRUE(settings.set(kQueuePaused, "0").ok());
    ASSERT_TRUE(settings.get_bool(kQueuePaused, flag).ok());
    ASSERT_TRUE(flag.has_value());
    EXPECT_FALSE(*flag);

    const std::vector<std::string> bad_numbers = {
        "",
        "abc",
        " 12",
        "12 ",
        "12x",
        "1.5",
        "+1",
        "9223372036854775808",
        "-9223372036854775809",
    };
    for (const std::string& bad : bad_numbers) {
        SCOPED_TRACE(bad);
        ASSERT_TRUE(settings.set(kQueueMaxConcurrent, bad).ok());
        number.reset();
        const DbResult result = settings.get_int64(kQueueMaxConcurrent, number);
        EXPECT_FALSE(result.ok());
        EXPECT_EQ(result.error().code, DbErrorCode::corrupt);
        EXPECT_FALSE(number.has_value());
    }

    const std::vector<std::string> bad_bools = {"", "2", "true", "false", " 1", "1 ", "yes"};
    for (const std::string& bad : bad_bools) {
        SCOPED_TRACE(bad);
        ASSERT_TRUE(settings.set(kQueuePaused, bad).ok());
        flag.reset();
        const DbResult result = settings.get_bool(kQueuePaused, flag);
        EXPECT_FALSE(result.ok());
        EXPECT_EQ(result.error().code, DbErrorCode::corrupt);
        EXPECT_FALSE(flag.has_value());
    }
}

TEST(SettingsRepository, BatchWritesAllEntriesAtomically) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    const std::vector<std::pair<std::string, std::string>> entries = {
        {std::string{kRateGlobalBps}, "1048576"},
        {std::string{kQueuePaused}, "1"},
        {std::string{kQueueMaxConcurrent}, "4"},
    };
    ASSERT_TRUE(settings.set_batch(entries).ok());
    EXPECT_EQ(require_text(settings, kRateGlobalBps), "1048576");
    EXPECT_EQ(require_text(settings, kQueuePaused), "1");
    EXPECT_EQ(require_text(settings, kQueueMaxConcurrent), "4");
}

TEST(SettingsRepository, BatchRollsBackWhenAMiddleEntryFails) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    const DbResult trigger = repository->connection().execute(
        "CREATE TRIGGER reject_bad_setting BEFORE INSERT ON settings "
        "WHEN NEW.key = 'bad.key' BEGIN SELECT RAISE(ABORT, 'rejected'); END;");
    ASSERT_TRUE(trigger.ok()) << trigger.error().message;

    const std::vector<std::pair<std::string, std::string>> entries = {
        {std::string{kRateGlobalBps}, "1"},
        {"bad.key", "2"},
        {std::string{kQueuePaused}, "3"},
    };
    const DbResult result = settings.set_batch(entries);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::constraint);

    std::optional<std::string> value;
    ASSERT_TRUE(settings.get(kRateGlobalBps, value).ok());
    EXPECT_FALSE(value.has_value());
    ASSERT_TRUE(settings.get(kQueuePaused, value).ok());
    EXPECT_FALSE(value.has_value());
    std::vector<std::pair<std::string, std::string>> listed;
    ASSERT_TRUE(settings.list_prefix("", listed).ok());
    EXPECT_TRUE(listed.empty());
}

TEST(SettingsRepository, BatchWithAnEmptyKeyRejectsEverything) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    const std::vector<std::pair<std::string, std::string>> entries = {
        {std::string{kRateGlobalBps}, "1"},
        {"", "2"},
        {std::string{kQueuePaused}, "3"},
    };
    const DbResult result = settings.set_batch(entries);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::invalid_argument);

    std::optional<std::string> value;
    ASSERT_TRUE(settings.get(kRateGlobalBps, value).ok());
    EXPECT_FALSE(value.has_value());
    ASSERT_TRUE(settings.get(kQueuePaused, value).ok());
    EXPECT_FALSE(value.has_value());
}

TEST(SettingsRepository, EmptyKeysAreRejectedByEveryKeyedOperation) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    std::optional<std::string> text;
    std::optional<std::int64_t> number;
    std::optional<bool> flag;
    EXPECT_EQ(settings.set("", "1").error().code, DbErrorCode::invalid_argument);
    EXPECT_EQ(settings.get("", text).error().code, DbErrorCode::invalid_argument);
    EXPECT_EQ(settings.get_int64("", number).error().code, DbErrorCode::invalid_argument);
    EXPECT_EQ(settings.get_bool("", flag).error().code, DbErrorCode::invalid_argument);
    EXPECT_EQ(settings.erase("").error().code, DbErrorCode::invalid_argument);
    EXPECT_FALSE(settings.set("", "1").ok());
    EXPECT_FALSE(settings.get("", text).ok());
}

TEST(SettingsRepository, ListPrefixMatchesLiterallyAndOrdersByKey) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    ASSERT_TRUE(settings.set("a_b", "1").ok());
    ASSERT_TRUE(settings.set("axb", "2").ok());
    ASSERT_TRUE(settings.set("a_c", "3").ok());
    ASSERT_TRUE(settings.set("zzz", "4").ok());

    std::vector<std::pair<std::string, std::string>> listed;
    ASSERT_TRUE(settings.list_prefix("a_", listed).ok());
    ASSERT_EQ(listed.size(), std::size_t{2});
    EXPECT_EQ(listed[0].first, "a_b");
    EXPECT_EQ(listed[0].second, "1");
    EXPECT_EQ(listed[1].first, "a_c");
    EXPECT_EQ(listed[1].second, "3");

    ASSERT_TRUE(settings.list_prefix("a", listed).ok());
    ASSERT_EQ(listed.size(), std::size_t{3});
    EXPECT_EQ(listed[0].first, "a_b");
    EXPECT_EQ(listed[1].first, "a_c");
    EXPECT_EQ(listed[2].first, "axb");

    ASSERT_TRUE(settings.list_prefix("nothing.", listed).ok());
    EXPECT_TRUE(listed.empty());
}

TEST(SettingsRepository, EraseRemovesTheKeyAndIsIdempotent) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    ASSERT_TRUE(settings.set(kQueuePaused, "1").ok());
    ASSERT_TRUE(settings.erase(kQueuePaused).ok());
    std::optional<std::string> value;
    ASSERT_TRUE(settings.get(kQueuePaused, value).ok());
    EXPECT_FALSE(value.has_value());
    EXPECT_TRUE(settings.erase(kQueuePaused).ok());
}

TEST(SettingsRepository, ValuesSurviveReopeningTheDatabase) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    {
        const auto repository = flowget::test::open_repository(path);
        ASSERT_NE(repository, nullptr);
        SettingsRepository settings{repository->connection()};
        ASSERT_TRUE(settings.set(kRateGlobalBps, "65536").ok());
        ASSERT_TRUE(settings.set(kQueueMaxConcurrent, "2").ok());
        ASSERT_TRUE(settings.set(kQueuePaused, "1").ok());
    }
    {
        const auto repository = flowget::test::open_repository(path);
        ASSERT_NE(repository, nullptr);
        SettingsRepository settings{repository->connection()};
        EXPECT_EQ(require_text(settings, kRateGlobalBps), "65536");
        std::optional<std::int64_t> max_concurrent;
        ASSERT_TRUE(settings.get_int64(kQueueMaxConcurrent, max_concurrent).ok());
        ASSERT_TRUE(max_concurrent.has_value());
        EXPECT_EQ(*max_concurrent, 2);
        std::optional<bool> paused;
        ASSERT_TRUE(settings.get_bool(kQueuePaused, paused).ok());
        ASSERT_TRUE(paused.has_value());
        EXPECT_TRUE(*paused);
    }
}

} // namespace
