// S9f2 core additions: `blocked_reason()` classification (fake clock + persisted settings) and
// `ManagerOptions::max_concurrent_override` (fake runner, not persisted, first starts included).

#include <flowget/db/download_repository.h>
#include <flowget/db/settings_repository.h>
#include <flowget/download_manager.h>
#include <flowget/schedule.h>

#include "db_repository_support.h"
#include "download_manager_support.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::BlockedReason;
using flowget::DownloadManager;
using flowget::DownloadState;
using flowget::LocalTime;
using flowget::ManagerOptions;
using flowget::Schedule;
using flowget::db::settings_keys::kQueueMaxConcurrent;
using flowget::db::settings_keys::kQueuePaused;
using flowget::db::settings_keys::kScheduleDaysMask;
using flowget::db::settings_keys::kScheduleEnabled;
using flowget::db::settings_keys::kScheduleEndMin;
using flowget::db::settings_keys::kScheduleStartMin;
using flowget::test::enqueue_job;
using flowget::test::gated_runner;
using flowget::test::make_new_job;
using flowget::test::open_repository;
using flowget::test::require_enqueue;
using flowget::test::require_ok;
using flowget::test::RunnerGate;
using flowget::test::RunnerStats;
using flowget::test::TempDir;
using flowget::test::utf8_path;
using flowget::test::wait_state;
using flowget::test::wait_until;

class LocalClock {
public:
    void set(int weekday, int minute_of_day) {
        weekday_.store(weekday);
        minute_.store(minute_of_day);
    }

    [[nodiscard]] LocalTime get() const {
        return LocalTime{weekday_.load(), minute_.load()};
    }

private:
    std::atomic<int> weekday_{0};
    std::atomic<int> minute_{0};
};

void seed_setting(const std::filesystem::path& db_path,
                  std::string_view key,
                  std::string_view value) {
    auto repository = open_repository(db_path);
    ASSERT_NE(repository, nullptr);
    flowget::db::SettingsRepository settings(repository->connection());
    const flowget::db::DbResult saved = settings.set(key, value);
    ASSERT_TRUE(saved.ok()) << saved.error().message;
}

void seed_outside_schedule(const std::filesystem::path& db_path) {
    seed_setting(db_path, kScheduleEnabled, "1");
    seed_setting(db_path, kScheduleStartMin, "540");
    seed_setting(db_path, kScheduleEndMin, "1020");
    seed_setting(db_path, kScheduleDaysMask, "127");
}

ManagerOptions base_options(const std::filesystem::path& db_path, LocalClock& clock) {
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    options.schedule_poll_ms = 5ms;
    options.local_time = [&clock] { return clock.get(); };
    return options;
}

TEST(BlockedReasonTest, ReportsPersistedQueuePause) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "paused.db";
    seed_setting(db_path, kQueuePaused, "1");
    LocalClock clock;
    clock.set(0, 10 * 60);

    DownloadManager manager(base_options(db_path, clock));
    require_ok(manager.start());
    EXPECT_EQ(manager.blocked_reason(), BlockedReason::queue_paused);
    manager.stop();
}

TEST(BlockedReasonTest, ReportsOutsideScheduleWindow) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "outside.db";
    seed_outside_schedule(db_path);
    LocalClock clock;
    clock.set(0, 8 * 60); // Monday 08:00, window 09:00-17:00

    DownloadManager manager(base_options(db_path, clock));
    require_ok(manager.start());
    EXPECT_EQ(manager.blocked_reason(), BlockedReason::outside_schedule);
    manager.stop();
}

TEST(BlockedReasonTest, ReturnsNoneInsideScheduleWindow) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "inside.db";
    seed_outside_schedule(db_path);
    LocalClock clock;
    clock.set(0, 10 * 60); // Monday 10:00, inside 09:00-17:00

    DownloadManager manager(base_options(db_path, clock));
    require_ok(manager.start());
    EXPECT_EQ(manager.blocked_reason(), BlockedReason::none);
    manager.stop();
}

TEST(BlockedReasonTest, PausedHasPriorityOverOutsideSchedule) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "both.db";
    seed_outside_schedule(db_path);
    seed_setting(db_path, kQueuePaused, "1");
    LocalClock clock;
    clock.set(0, 8 * 60);

    DownloadManager manager(base_options(db_path, clock));
    require_ok(manager.start());
    EXPECT_EQ(manager.blocked_reason(), BlockedReason::queue_paused);
    manager.stop();
}

TEST(BlockedReasonTest, MaintenanceModeAlwaysReturnsNone) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "maintenance.db";
    seed_outside_schedule(db_path);
    seed_setting(db_path, kQueuePaused, "1");
    LocalClock clock;
    clock.set(0, 8 * 60);

    ManagerOptions options = base_options(db_path, clock);
    options.start_jobs = false;
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    EXPECT_EQ(manager.blocked_reason(), BlockedReason::none);
    manager.stop();
}

TEST(MaxConcurrentOverrideTest, AppliesFromFirstStartAndIsNotPersisted) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "override.db";
    {
        auto repository = open_repository(db_path);
        ASSERT_NE(repository, nullptr);
        enqueue_job(
            *repository, 100, make_new_job("seed", utf8_path(directory.path() / "seed.bin")));
    }

    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    options.max_concurrent = 3;
    options.max_concurrent_override = 1;
    options.schedule_poll_ms = 5ms;
    options.runner = gated_runner(stats, gate);

    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    // The job queued before start() is the first start: the override is already in effect.
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    const flowget::db::JobId second = require_enqueue(
        manager, make_new_job("second", utf8_path(directory.path() / "second.bin")));
    EXPECT_FALSE(wait_until([&] { return stats->started_count() == 2; }, 80ms));
    EXPECT_EQ(stats->peak_count(), 1);
    EXPECT_EQ(stats->active_count(), 1);
    EXPECT_EQ(manager.snapshot(second)->job.state, DownloadState::queued);

    manager.stop();

    auto repository = open_repository(db_path);
    ASSERT_NE(repository, nullptr);
    flowget::db::SettingsRepository settings(repository->connection());
    std::optional<std::int64_t> stored;
    require_ok(settings.get_int64(kQueueMaxConcurrent, stored));
    EXPECT_FALSE(stored.has_value());
}

TEST(MaxConcurrentOverrideTest, WinsOverStoredSettingWithoutWritingIt) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "override-stored.db";
    seed_setting(db_path, kQueueMaxConcurrent, "2");

    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    options.max_concurrent = 3;
    options.max_concurrent_override = 1;
    options.schedule_poll_ms = 5ms;
    options.runner = gated_runner(stats, gate);

    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_enqueue(manager, make_new_job("a", utf8_path(directory.path() / "a.bin")));
    require_enqueue(manager, make_new_job("b", utf8_path(directory.path() / "b.bin")));
    require_enqueue(manager, make_new_job("c", utf8_path(directory.path() / "c.bin")));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    EXPECT_FALSE(wait_until([&] { return stats->started_count() == 2; }, 80ms));
    EXPECT_EQ(stats->peak_count(), 1);

    manager.stop();

    auto repository = open_repository(db_path);
    ASSERT_NE(repository, nullptr);
    flowget::db::SettingsRepository settings(repository->connection());
    std::optional<std::int64_t> stored;
    require_ok(settings.get_int64(kQueueMaxConcurrent, stored));
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(*stored, 2);
}

TEST(MaxConcurrentOverrideTest, ClampsInvalidLowOverrideToOne) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options;
    options.db_path = utf8_path(directory.path() / "override-low.db");
    options.max_concurrent_override = 0;
    options.schedule_poll_ms = 5ms;
    options.runner = gated_runner(stats, gate);

    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_enqueue(manager, make_new_job("a", utf8_path(directory.path() / "a.bin")));
    require_enqueue(manager, make_new_job("b", utf8_path(directory.path() / "b.bin")));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    EXPECT_FALSE(wait_until([&] { return stats->started_count() == 2; }, 80ms));
    manager.stop();
}

} // namespace
