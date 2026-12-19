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
using flowget::db::LogSettings;
using flowget::db::NetworkSettings;
using flowget::db::SettingsRepository;
using flowget::db::settings_keys::kLogLevel;
using flowget::db::settings_keys::kLogMaxEvents;
using flowget::db::settings_keys::kNetConnections;
using flowget::db::settings_keys::kNetProxy;
using flowget::db::settings_keys::kNetUserAgent;
using flowget::db::settings_keys::kQueueMaxConcurrent;
using flowget::db::settings_keys::kQueuePaused;
using flowget::db::settings_keys::kRateGlobalBps;
using flowget::db::settings_keys::kRetryBackoffCapMs;
using flowget::db::settings_keys::kRetryBaseBackoffMs;
using flowget::db::settings_keys::kRetryMaxNoProgressAttempts;
using flowget::db::settings_keys::kRetryStallTimeoutMs;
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

TEST(SettingsRepository, S9eKeyConstantsMatchThePersistedNames) {
    EXPECT_EQ(kNetUserAgent, "net.user_agent");
    EXPECT_EQ(kNetProxy, "net.proxy");
    EXPECT_EQ(kNetConnections, "net.connections");
    EXPECT_EQ(kRetryMaxNoProgressAttempts, "retry.max_no_progress_attempts");
    EXPECT_EQ(kRetryBaseBackoffMs, "retry.base_backoff_ms");
    EXPECT_EQ(kRetryBackoffCapMs, "retry.backoff_cap_ms");
    EXPECT_EQ(kRetryStallTimeoutMs, "retry.stall_timeout_ms");
    EXPECT_EQ(kLogLevel, "log.level");
    EXPECT_EQ(kLogMaxEvents, "log.max_events");
}

TEST(SettingsRepository, NetworkSettingsRoundTripAndEraseInOneBatch) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    const auto repository = flowget::test::open_repository(path);
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    NetworkSettings empty;
    ASSERT_TRUE(settings.get_network_settings(empty).ok());
    EXPECT_FALSE(empty.user_agent.has_value());
    EXPECT_FALSE(empty.proxy.has_value());
    EXPECT_FALSE(empty.connections.has_value());
    EXPECT_FALSE(empty.max_no_progress_attempts.has_value());
    EXPECT_FALSE(empty.base_backoff_ms.has_value());
    EXPECT_FALSE(empty.backoff_cap_ms.has_value());
    EXPECT_FALSE(empty.stall_timeout_ms.has_value());

    NetworkSettings full;
    full.user_agent = "FlowGet-Global/2.0";
    full.proxy = "http://proxy.test:8080";
    full.connections = 12;
    full.max_no_progress_attempts = 7;
    full.base_backoff_ms = 600;
    full.backoff_cap_ms = 9000;
    full.stall_timeout_ms = 45000;
    ASSERT_TRUE(settings.set_network_settings(full).ok());

    NetworkSettings loaded;
    ASSERT_TRUE(settings.get_network_settings(loaded).ok());
    EXPECT_EQ(loaded.user_agent, full.user_agent);
    EXPECT_EQ(loaded.proxy, full.proxy);
    EXPECT_EQ(loaded.connections, full.connections);
    EXPECT_EQ(loaded.max_no_progress_attempts, full.max_no_progress_attempts);
    EXPECT_EQ(loaded.base_backoff_ms, full.base_backoff_ms);
    EXPECT_EQ(loaded.backoff_cap_ms, full.backoff_cap_ms);
    EXPECT_EQ(loaded.stall_timeout_ms, full.stall_timeout_ms);

    // Persisted on the shared connection and visible to an independent reader.
    const auto reader = flowget::test::open_repository(path);
    ASSERT_NE(reader, nullptr);
    SettingsRepository reader_settings{reader->connection()};
    NetworkSettings persisted;
    ASSERT_TRUE(reader_settings.get_network_settings(persisted).ok());
    EXPECT_EQ(persisted.connections, 12);
    EXPECT_EQ(persisted.proxy, "http://proxy.test:8080");

    // Absent optionals erase their keys in the same transaction; an engaged empty proxy stays
    // distinct from an absent one (disabled vs environment).
    NetworkSettings reduced;
    reduced.proxy = std::string{};
    ASSERT_TRUE(settings.set_network_settings(reduced).ok());
    NetworkSettings after;
    ASSERT_TRUE(settings.get_network_settings(after).ok());
    EXPECT_FALSE(after.user_agent.has_value());
    EXPECT_TRUE(after.proxy.has_value());
    EXPECT_EQ(*after.proxy, "");
    EXPECT_FALSE(after.connections.has_value());
    EXPECT_FALSE(after.max_no_progress_attempts.has_value());
    EXPECT_FALSE(after.base_backoff_ms.has_value());
    EXPECT_FALSE(after.backoff_cap_ms.has_value());
    EXPECT_FALSE(after.stall_timeout_ms.has_value());
    std::vector<std::pair<std::string, std::string>> listed;
    ASSERT_TRUE(settings.list_prefix("net.", listed).ok());
    ASSERT_EQ(listed.size(), std::size_t{1});
    EXPECT_EQ(listed[0].first, "net.proxy");
    EXPECT_EQ(listed[0].second, "");
}

TEST(SettingsRepository, NetworkSettingsAcceptBoundaryValues) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    NetworkSettings low;
    low.user_agent = "A";
    low.connections = 1;
    low.max_no_progress_attempts = 1;
    low.base_backoff_ms = 50;
    low.backoff_cap_ms = 50;
    low.stall_timeout_ms = 1000;
    ASSERT_TRUE(settings.set_network_settings(low).ok());

    NetworkSettings high;
    high.connections = 64;
    high.max_no_progress_attempts = 20;
    high.base_backoff_ms = 60000;
    high.backoff_cap_ms = 600000;
    high.stall_timeout_ms = 600000;
    ASSERT_TRUE(settings.set_network_settings(high).ok());
    NetworkSettings loaded;
    ASSERT_TRUE(settings.get_network_settings(loaded).ok());
    EXPECT_EQ(loaded.connections, 64);
    EXPECT_EQ(loaded.max_no_progress_attempts, 20);
    EXPECT_EQ(loaded.base_backoff_ms, 60000);
    EXPECT_EQ(loaded.backoff_cap_ms, 600000);
    EXPECT_EQ(loaded.stall_timeout_ms, 600000);

    // base=40000 is valid when the cap is raised in the same batch (the default cap is 30000).
    NetworkSettings raised_base;
    raised_base.base_backoff_ms = 40000;
    raised_base.backoff_cap_ms = 40000;
    ASSERT_TRUE(settings.set_network_settings(raised_base).ok());
}

TEST(SettingsRepository, NetworkSettingsRejectInvalidWritesAtomically) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    NetworkSettings baseline;
    baseline.user_agent = "Baseline/1";
    baseline.proxy = "http://baseline.test:8080";
    baseline.connections = 5;
    baseline.max_no_progress_attempts = 5;
    baseline.base_backoff_ms = 500;
    baseline.backoff_cap_ms = 30000;
    baseline.stall_timeout_ms = 90000;
    ASSERT_TRUE(settings.set_network_settings(baseline).ok());

    struct Case {
        const char* label;
        NetworkSettings value;
    };

    const std::string ua_crlf = "bad\r\nX-Evil: 1";
    const std::string ua_lf = "bad\nvalue";
    const std::string ua_nul("bad\0agent", 9);
    std::vector<Case> cases;
    const auto add = [&cases](const char* label, NetworkSettings value) {
        cases.push_back(Case{label, std::move(value)});
    };
    {
        NetworkSettings v;
        v.connections = 0;
        add("connections-0", v);
    }
    {
        NetworkSettings v;
        v.connections = 65;
        add("connections-65", v);
    }
    {
        NetworkSettings v;
        v.max_no_progress_attempts = 0;
        add("attempts-0", v);
    }
    {
        NetworkSettings v;
        v.max_no_progress_attempts = 21;
        add("attempts-21", v);
    }
    {
        NetworkSettings v;
        v.base_backoff_ms = 49;
        add("base-49", v);
    }
    {
        NetworkSettings v;
        v.base_backoff_ms = 60001;
        add("base-60001", v);
    }
    {
        NetworkSettings v;
        v.backoff_cap_ms = 600001;
        add("cap-600001", v);
    }
    {
        NetworkSettings v;
        v.base_backoff_ms = 1000;
        v.backoff_cap_ms = 999;
        add("cap-below-base", v);
    }
    {
        NetworkSettings v;
        v.backoff_cap_ms = 499;
        add("cap-below-default-base", v);
    }
    {
        NetworkSettings v;
        v.base_backoff_ms = 40000;
        add("base-above-default-cap", v);
    }
    {
        NetworkSettings v;
        v.stall_timeout_ms = 999;
        add("stall-999", v);
    }
    {
        NetworkSettings v;
        v.stall_timeout_ms = 600001;
        add("stall-600001", v);
    }
    {
        NetworkSettings v;
        v.proxy = "ftp://proxy.test:21";
        add("proxy-bad-scheme", v);
    }
    {
        NetworkSettings v;
        v.proxy = "proxy.test:8080";
        add("proxy-no-scheme", v);
    }
    {
        NetworkSettings v;
        v.proxy = "http:///path";
        add("proxy-empty-host", v);
    }
    {
        NetworkSettings v;
        v.user_agent = ua_crlf;
        add("ua-crlf", v);
    }
    {
        NetworkSettings v;
        v.user_agent = ua_lf;
        add("ua-lf", v);
    }
    {
        NetworkSettings v;
        v.user_agent = ua_nul;
        add("ua-nul", v);
    }

    for (const Case& entry : cases) {
        SCOPED_TRACE(entry.label);
        const DbResult result = settings.set_network_settings(entry.value);
        ASSERT_FALSE(result.ok()) << entry.label;
        EXPECT_EQ(result.error().code, DbErrorCode::invalid_argument) << entry.label;
        // A rejected write leaves every previously stored value untouched.
        NetworkSettings current;
        ASSERT_TRUE(settings.get_network_settings(current).ok());
        EXPECT_EQ(current.user_agent, baseline.user_agent);
        EXPECT_EQ(current.proxy, baseline.proxy);
        EXPECT_EQ(current.connections, baseline.connections);
        EXPECT_EQ(current.max_no_progress_attempts, baseline.max_no_progress_attempts);
        EXPECT_EQ(current.base_backoff_ms, baseline.base_backoff_ms);
        EXPECT_EQ(current.backoff_cap_ms, baseline.backoff_cap_ms);
        EXPECT_EQ(current.stall_timeout_ms, baseline.stall_timeout_ms);
    }
}

TEST(SettingsRepository, NetworkSettingsReadRejectsCorruptStoredValues) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    struct Case {
        const char* label;
        const char* key;
        const char* value;
    };

    const std::vector<Case> cases = {
        {"ua-control", "net.user_agent", "bad\r\nX-Evil: 1"},
        {"proxy-scheme", "net.proxy", "ftp://bad.test:21"},
        {"proxy-garbage", "net.proxy", "not a proxy"},
        {"connections-zero", "net.connections", "0"},
        {"connections-high", "net.connections", "65"},
        {"connections-text", "net.connections", "abc"},
        {"attempts-zero", "retry.max_no_progress_attempts", "0"},
        {"attempts-high", "retry.max_no_progress_attempts", "21"},
        {"base-low", "retry.base_backoff_ms", "49"},
        {"base-high", "retry.base_backoff_ms", "60001"},
        {"cap-high", "retry.backoff_cap_ms", "600001"},
        {"cap-low", "retry.backoff_cap_ms", "499"},
        {"stall-low", "retry.stall_timeout_ms", "999"},
        {"stall-high", "retry.stall_timeout_ms", "600001"},
        {"base-text", "retry.base_backoff_ms", "abc"},
    };
    for (const Case& entry : cases) {
        SCOPED_TRACE(entry.label);
        ASSERT_TRUE(settings.erase(entry.key).ok());
        ASSERT_TRUE(settings.set(entry.key, entry.value).ok());
        NetworkSettings out;
        out.user_agent = "stale";
        out.connections = 9;
        const DbResult result = settings.get_network_settings(out);
        ASSERT_FALSE(result.ok()) << entry.label;
        EXPECT_EQ(result.error().code, DbErrorCode::corrupt) << entry.label;
        EXPECT_FALSE(out.user_agent.has_value());
        EXPECT_FALSE(out.proxy.has_value());
        EXPECT_FALSE(out.connections.has_value());
        EXPECT_FALSE(out.max_no_progress_attempts.has_value());
        EXPECT_FALSE(out.base_backoff_ms.has_value());
        EXPECT_FALSE(out.backoff_cap_ms.has_value());
        EXPECT_FALSE(out.stall_timeout_ms.has_value());
        ASSERT_TRUE(settings.erase(entry.key).ok());
    }

    // Cross-field corruption: a stored base above the default cap.
    ASSERT_TRUE(settings.set(kRetryBaseBackoffMs, "40000").ok());
    NetworkSettings out;
    const DbResult result = settings.get_network_settings(out);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::corrupt);
    EXPECT_FALSE(out.base_backoff_ms.has_value());
}

TEST(SettingsRepository, LogSettingsValidateWriteReadEraseAndCorruption) {
    flowget::test::TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    SettingsRepository settings{repository->connection()};

    LogSettings empty;
    ASSERT_TRUE(settings.get_log_settings(empty).ok());
    EXPECT_FALSE(empty.level.has_value());
    EXPECT_FALSE(empty.max_events.has_value());

    LogSettings full;
    full.level = 2;
    full.max_events = 5000;
    ASSERT_TRUE(settings.set_log_settings(full).ok());
    LogSettings loaded;
    ASSERT_TRUE(settings.get_log_settings(loaded).ok());
    EXPECT_EQ(loaded.level, 2);
    EXPECT_EQ(loaded.max_events, 5000);

    for (int level : {0, 4}) {
        LogSettings value;
        value.level = level;
        ASSERT_TRUE(settings.set_log_settings(value).ok());
        ASSERT_TRUE(settings.get_log_settings(loaded).ok());
        EXPECT_EQ(loaded.level, level);
        EXPECT_FALSE(loaded.max_events.has_value());
    }
    for (int events : {100, 1000000}) {
        LogSettings value;
        value.max_events = events;
        ASSERT_TRUE(settings.set_log_settings(value).ok());
        ASSERT_TRUE(settings.get_log_settings(loaded).ok());
        EXPECT_EQ(loaded.max_events, events);
        EXPECT_FALSE(loaded.level.has_value());
    }

    const auto reject = [&](LogSettings value) {
        const DbResult result = settings.set_log_settings(value);
        EXPECT_FALSE(result.ok());
        EXPECT_EQ(result.error().code, DbErrorCode::invalid_argument);
        // The last valid state (max_events=1000000, level erased) survives the rejected write.
        LogSettings current;
        ASSERT_TRUE(settings.get_log_settings(current).ok());
        EXPECT_FALSE(current.level.has_value());
        EXPECT_EQ(current.max_events, 1000000);
    };
    LogSettings invalid;
    invalid.level = -1;
    reject(invalid);
    invalid = LogSettings{};
    invalid.level = 5;
    reject(invalid);
    invalid = LogSettings{};
    invalid.max_events = 99;
    reject(invalid);
    invalid = LogSettings{};
    invalid.max_events = 1000001;
    reject(invalid);

    LogSettings cleared;
    ASSERT_TRUE(settings.set_log_settings(cleared).ok());
    std::vector<std::pair<std::string, std::string>> listed;
    ASSERT_TRUE(settings.list_prefix("log.", listed).ok());
    EXPECT_TRUE(listed.empty());

    const std::vector<std::pair<std::string, std::string>> corrupt = {
        {std::string{kLogLevel}, "5"},
        {std::string{kLogLevel}, "abc"},
        {std::string{kLogMaxEvents}, "99"},
        {std::string{kLogMaxEvents}, "1000001"},
    };
    for (const auto& [key, value] : corrupt) {
        SCOPED_TRACE(key + "=" + value);
        ASSERT_TRUE(settings.set(key, value).ok());
        LogSettings out;
        out.level = 3;
        const DbResult result = settings.get_log_settings(out);
        ASSERT_FALSE(result.ok());
        EXPECT_EQ(result.error().code, DbErrorCode::corrupt);
        EXPECT_FALSE(out.level.has_value());
        EXPECT_FALSE(out.max_events.has_value());
        ASSERT_TRUE(settings.erase(key).ok());
    }
}

} // namespace
