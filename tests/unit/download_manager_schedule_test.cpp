#include <flowget/download_manager.h>
#include <flowget/resume_state.h>
#include <flowget/schedule.h>

#include "download_manager_support.h"
#include "support/temp_dir.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::DownloadManager;
using flowget::DownloadOptions;
using flowget::DownloadState;
using flowget::LocalTime;
using flowget::ManagerOptions;
using flowget::ProgressCallback;
using flowget::Schedule;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::JobId;
using flowget::test::gated_runner;
using flowget::test::make_new_job;
using flowget::test::require_enqueue;
using flowget::test::require_ok;
using flowget::test::RunnerGate;
using flowget::test::RunnerStats;
using flowget::test::TempDir;
using flowget::test::utf8_path;
using flowget::test::wait_state;
using flowget::test::wait_until;
using flowget::test::write_file;

constexpr std::uint8_t kMonday = 0x01;
constexpr std::uint8_t kAllDays = 0x7F;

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

Schedule make_schedule(int start_min, int end_min, std::uint8_t mask = kAllDays) {
    Schedule schedule;
    schedule.enabled = true;
    schedule.start_min = start_min;
    schedule.end_min = end_min;
    schedule.days_mask = mask;
    return schedule;
}

ManagerOptions base_options(const std::filesystem::path& db_path, LocalClock& clock) {
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    options.schedule_poll_ms = 5ms;
    options.local_time = [&clock] { return clock.get(); };
    return options;
}

std::string read_text(const std::string& utf8) {
    std::ifstream file(flowget::test::path_from_utf8(utf8), std::ios::binary);
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

TEST(DownloadManagerSchedule, EnqueueOutsideWindowWaitsAndStartsOnEntry) {
    TempDir directory;
    LocalClock clock;
    clock.set(0, 8 * 60); // Monday 08:00
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "window.db", clock);
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_ok(manager.set_schedule(make_schedule(9 * 60, 17 * 60, kMonday)));

    const JobId id =
        require_enqueue(manager, make_new_job("window", utf8_path(directory.path() / "w.bin")));
    EXPECT_FALSE(wait_until([&] { return stats->started_count() == 1; }, 60ms));
    const auto waiting = manager.snapshot(id);
    ASSERT_TRUE(waiting.has_value());
    EXPECT_EQ(waiting->job.state, DownloadState::queued);

    clock.set(0, 9 * 60); // start_min is inclusive
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerSchedule, WindowExitRequeuesRunningJobKeepsSidecarAndResumesOnEntry) {
    TempDir directory;
    LocalClock clock;
    clock.set(0, 10 * 60); // Monday 10:00
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    const std::string output = utf8_path(directory.path() / "requeue.bin");
    const std::string sidecar = flowget::resume_sidecar_path(output);
    ManagerOptions options = base_options(directory.path() / "exit.db", clock);
    options.runner =
        gated_runner(stats, gate, [sidecar](int, const DownloadOptions&, const ProgressCallback&) {
            if (!std::filesystem::exists(flowget::test::path_from_utf8(sidecar))) {
                write_file(sidecar, "sidecar-stays");
            }
        });
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_ok(manager.set_schedule(make_schedule(9 * 60, 17 * 60, kMonday)));

    const JobId id = require_enqueue(manager, make_new_job("requeue", output));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::running));

    clock.set(0, 17 * 60); // end_min is exclusive -> window exited
    ASSERT_TRUE(wait_state(manager, id, DownloadState::queued));
    EXPECT_GE(stats->cancel_count(), 1);
    ASSERT_TRUE(std::filesystem::exists(flowget::test::path_from_utf8(sidecar)));
    EXPECT_EQ(read_text(sidecar), "sidecar-stays");

    clock.set(0, 10 * 60); // re-enter the window
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    EXPECT_EQ(read_text(sidecar), "sidecar-stays");
    manager.stop();
}

TEST(DownloadManagerSchedule, MidnightWrappingWindowUsesStartDayMask) {
    TempDir directory;
    LocalClock clock;
    clock.set(0, 23 * 60 + 30); // Monday 23:30
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "midnight.db", clock);
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_ok(manager.set_schedule(make_schedule(23 * 60, 2 * 60, kMonday)));

    const JobId id =
        require_enqueue(manager, make_new_job("midnight", utf8_path(directory.path() / "m.bin")));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::running));

    // Tuesday 01:30 belongs to Monday's window: the job must keep running.
    clock.set(1, 1 * 60 + 30);
    EXPECT_FALSE(wait_until([&] { return stats->cancel_count() > 0; }, 50ms));
    EXPECT_EQ(manager.snapshot(id)->job.state, DownloadState::running);

    // Tuesday 23:30 starts a Tuesday window, whose bit is off -> requeue.
    clock.set(1, 23 * 60 + 30);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::queued));
    EXPECT_GE(stats->cancel_count(), 1);

    // Wednesday 01:00 is the tail of Tuesday's disabled window -> still queued.
    clock.set(2, 1 * 60);
    EXPECT_FALSE(wait_until([&] { return stats->started_count() == 2; }, 50ms));
    EXPECT_EQ(manager.snapshot(id)->job.state, DownloadState::queued);

    clock.set(0, 23 * 60 + 30); // Monday window opens again
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerSchedule, QueuePausedDoesNotStopRunningButBlocksNewStarts) {
    TempDir directory;
    LocalClock clock;
    clock.set(0, 10 * 60);
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "paused.db", clock);
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId first =
        require_enqueue(manager, make_new_job("first", utf8_path(directory.path() / "first.bin")));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    ASSERT_TRUE(wait_state(manager, first, DownloadState::running));

    require_ok(manager.set_queue_paused(true));
    EXPECT_FALSE(wait_until([&] { return stats->cancel_count() > 0; }, 50ms));
    EXPECT_EQ(stats->active_count(), 1);
    EXPECT_EQ(manager.snapshot(first)->job.state, DownloadState::running);

    const JobId second = require_enqueue(
        manager, make_new_job("second", utf8_path(directory.path() / "second.bin")));
    EXPECT_FALSE(wait_until([&] { return stats->started_count() == 2; }, 60ms));
    EXPECT_EQ(manager.snapshot(second)->job.state, DownloadState::queued);

    require_ok(manager.set_queue_paused(false));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    gate->permit(2);
    ASSERT_TRUE(wait_state(manager, first, DownloadState::completed));
    ASSERT_TRUE(wait_state(manager, second, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerSchedule, QueuePausedStatePersistsAcrossRestart) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "paused-persist.db";
    LocalClock clock;
    clock.set(0, 10 * 60);
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path, clock);
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        require_ok(manager.set_queue_paused(true));
        manager.stop();
    }
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path, clock);
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());

        const JobId id = require_enqueue(
            manager, make_new_job("persisted", utf8_path(directory.path() / "p.bin")));
        EXPECT_FALSE(wait_until([&] { return stats->started_count() == 1; }, 60ms));
        EXPECT_EQ(manager.snapshot(id)->job.state, DownloadState::queued);

        require_ok(manager.set_queue_paused(false));
        ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
        gate->permit(1);
        ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
        manager.stop();
    }
}

TEST(DownloadManagerSchedule, SchedulePersistsAcrossRestart) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "schedule-persist.db";
    LocalClock clock;
    clock.set(0, 8 * 60); // Monday 08:00
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path, clock);
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        require_ok(manager.set_schedule(make_schedule(9 * 60, 17 * 60, kMonday)));
        manager.stop();
    }
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path, clock);
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());

        const JobId id = require_enqueue(
            manager, make_new_job("persisted", utf8_path(directory.path() / "s.bin")));
        EXPECT_FALSE(wait_until([&] { return stats->started_count() == 1; }, 60ms));
        EXPECT_EQ(manager.snapshot(id)->job.state, DownloadState::queued);

        clock.set(0, 9 * 60);
        ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
        gate->permit(1);
        ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
        manager.stop();
    }
}

TEST(DownloadManagerSchedule, SetScheduleRejectsInvalidValuesAndAppliesImmediately) {
    TempDir directory;
    LocalClock clock;
    clock.set(0, 10 * 60);
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "invalid.db", clock);
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id =
        require_enqueue(manager, make_new_job("invalid", utf8_path(directory.path() / "i.bin")));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::running));

    Schedule bad_start = make_schedule(1440, 17 * 60);
    const DbResult start_result = manager.set_schedule(bad_start);
    ASSERT_FALSE(start_result.ok());
    EXPECT_EQ(start_result.error().code, DbErrorCode::invalid_argument);

    Schedule bad_end = make_schedule(9 * 60, 1440);
    const DbResult end_result = manager.set_schedule(bad_end);
    ASSERT_FALSE(end_result.ok());
    EXPECT_EQ(end_result.error().code, DbErrorCode::invalid_argument);

    Schedule bad_negative = make_schedule(-1, 60);
    EXPECT_EQ(manager.set_schedule(bad_negative).error().code, DbErrorCode::invalid_argument);

    Schedule bad_mask = make_schedule(9 * 60, 17 * 60, static_cast<std::uint8_t>(0x80));
    EXPECT_EQ(manager.set_schedule(bad_mask).error().code, DbErrorCode::invalid_argument);

    // Rejected schedules must leave the running job untouched.
    EXPECT_EQ(stats->cancel_count(), 0);
    EXPECT_EQ(manager.snapshot(id)->job.state, DownloadState::running);

    // A valid window that excludes the current local time immediately requeues the running job.
    require_ok(manager.set_schedule(make_schedule(8 * 60, 9 * 60, kMonday)));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::queued));
    EXPECT_GE(stats->cancel_count(), 1);

    // A valid window that includes the current time immediately starts the queued job again.
    require_ok(manager.set_schedule(make_schedule(9 * 60, 17 * 60, kMonday)));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    manager.stop();
}

} // namespace
