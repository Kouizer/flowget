// S9f2 run-loop unit tests: the loop is driven by a real DownloadManager with a fake runner and a
// fake local clock, so blocked reasons, schedule windows, cancellation and exit-code precedence are
// exercised without any process or fixed-time assumption.

#include <flowget/db/settings_repository.h>
#include <flowget/download_manager.h>
#include <flowget/schedule.h>

#include "db_repository_support.h"
#include "download_manager_support.h"
#include "queue_run.h"
#include "support/temp_dir.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::BlockedReason;
using flowget::DownloadManager;
using flowget::DownloadSummary;
using flowget::LocalTime;
using flowget::ManagerOptions;
using flowget::NewJob;
using flowget::Schedule;
using flowget::db::JobId;
using flowget::test::gated_runner;
using flowget::test::make_new_job;
using flowget::test::network_failure_summary;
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

ManagerOptions base_options(const std::filesystem::path& db_path) {
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    options.schedule_poll_ms = 5ms;
    return options;
}

Schedule make_schedule(int start_min, int end_min) {
    Schedule schedule;
    schedule.enabled = true;
    schedule.start_min = start_min;
    schedule.end_min = end_min;
    schedule.days_mask = 0x7F;
    return schedule;
}

using flowget::cli::QueueRunLoopOptions;
using flowget::cli::QueueRunOutcome;
using flowget::cli::run_queue_loop;

QueueRunOutcome run_loop(DownloadManager& manager,
                         const std::set<JobId>& pre_failed,
                         const std::atomic<bool>& cancel,
                         QueueRunLoopOptions options = {}) {
    return run_queue_loop(manager, pre_failed, cancel, std::move(options));
}

TEST(QueueRunLoopTest, BlockedQueueExitsOneInNormalMode) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "blocked.db");
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_ok(manager.set_queue_paused(true));
    require_enqueue(manager, make_new_job("blocked", utf8_path(directory.path() / "b.bin")));

    const std::atomic<bool> cancel{false};
    const QueueRunOutcome outcome = run_loop(manager, {}, cancel);
    EXPECT_EQ(outcome.exit_code, 1);
    EXPECT_TRUE(outcome.blocked);
    EXPECT_EQ(outcome.blocked_reason, BlockedReason::queue_paused);
    EXPECT_EQ(outcome.counts.queued, 1);
    EXPECT_EQ(stats->started_count(), 0);
    manager.stop();
}

TEST(QueueRunLoopTest, BlockedWithNoQueuedJobsExitsZero) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "empty-blocked.db");
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_ok(manager.set_queue_paused(true));

    const std::atomic<bool> cancel{false};
    const QueueRunOutcome outcome = run_loop(manager, {}, cancel);
    EXPECT_EQ(outcome.exit_code, 0);
    EXPECT_FALSE(outcome.blocked);
    EXPECT_EQ(outcome.counts.total, 0);
    manager.stop();
}

TEST(QueueRunLoopTest, EmptyQueueExitsZero) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "empty.db");
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const std::atomic<bool> cancel{false};
    const QueueRunOutcome outcome = run_loop(manager, {}, cancel);
    EXPECT_EQ(outcome.exit_code, 0);
    EXPECT_EQ(outcome.counts.total, 0);
    manager.stop();
}

TEST(QueueRunLoopTest, KeepRunningStartsWithWindowEntryAndWaitsWhenEmpty) {
    TempDir directory;
    LocalClock clock;
    clock.set(0, 8 * 60); // Monday 08:00, outside 09:00-17:00
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "keep.db");
    options.runner = gated_runner(stats, gate);
    options.local_time = [&clock] { return clock.get(); };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_ok(manager.set_schedule(make_schedule(9 * 60, 17 * 60)));
    require_enqueue(manager, make_new_job("window", utf8_path(directory.path() / "w.bin")));

    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    QueueRunOutcome outcome;
    std::thread loop_thread([&] {
        QueueRunLoopOptions loop_options;
        loop_options.keep_running = true;
        outcome = run_loop(manager, {}, cancel, loop_options);
        done.store(true);
    });

    EXPECT_FALSE(wait_until([&] { return done.load(); }, 60ms));
    EXPECT_EQ(stats->started_count(), 0);
    clock.set(0, 9 * 60);
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, 1, flowget::DownloadState::completed));
    cancel.store(true);
    loop_thread.join();

    EXPECT_TRUE(done.load());
    EXPECT_TRUE(outcome.interrupted);
    EXPECT_FALSE(outcome.blocked);
    EXPECT_EQ(outcome.exit_code, 0); // all jobs are terminal, so Ctrl+C is not 130
    EXPECT_EQ(outcome.counts.completed, 1);
    manager.stop();
}

TEST(QueueRunLoopTest, KeepRunningWaitsOnEmptyQueueUntilCancelled) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "keep-empty.db");
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    QueueRunOutcome outcome;
    std::thread loop_thread([&] {
        QueueRunLoopOptions loop_options;
        loop_options.keep_running = true;
        outcome = run_loop(manager, {}, cancel, loop_options);
        done.store(true);
    });
    EXPECT_FALSE(wait_until([&] { return done.load(); }, 60ms));
    cancel.store(true);
    loop_thread.join();
    EXPECT_TRUE(outcome.interrupted);
    EXPECT_EQ(outcome.exit_code, 0);
    manager.stop();
}

TEST(QueueRunLoopTest, CancelledWithUnfinishedJobIs130) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "cancel.db");
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));

    std::atomic<bool> cancel{true}; // already true before start()
    require_ok(manager.start());
    const JobId id =
        require_enqueue(manager, make_new_job("slow", utf8_path(directory.path() / "s.bin")));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    const QueueRunOutcome outcome = run_loop(manager, {}, cancel);
    EXPECT_TRUE(outcome.interrupted);
    EXPECT_EQ(outcome.exit_code, 130);
    EXPECT_EQ(outcome.counts.running, 1);
    manager.stop();
    ASSERT_TRUE(wait_state(manager, id, flowget::DownloadState::queued));
    EXPECT_GE(stats->cancel_count(), 1);
}

TEST(QueueRunLoopTest, CancelledWithAllJobsTerminalIsNot130) {
    TempDir directory;
    ManagerOptions options = base_options(directory.path() / "terminal.db");
    options.runner = [](const flowget::DownloadOptions&,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) { return DownloadSummary{}; };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    const JobId id =
        require_enqueue(manager, make_new_job("done", utf8_path(directory.path() / "d.bin")));
    ASSERT_TRUE(wait_state(manager, id, flowget::DownloadState::completed));

    std::atomic<bool> cancel{true};
    const QueueRunOutcome outcome = run_loop(manager, {}, cancel);
    EXPECT_TRUE(outcome.interrupted);
    EXPECT_FALSE(outcome.unfinished);
    EXPECT_EQ(outcome.exit_code, 0);
    EXPECT_EQ(outcome.counts.completed, 1);
    manager.stop();
}

TEST(QueueRunLoopTest, PreviouslyFailedJobIsReportedSeparatelyAndExitsZero) {
    TempDir directory;
    auto starts = std::make_shared<std::atomic<int>>(0);
    ManagerOptions options = base_options(directory.path() / "prefailed.db");
    options.runner = [starts](const flowget::DownloadOptions&,
                              const flowget::ProgressCallback&,
                              const std::atomic<bool>*) {
        starts->fetch_add(1);
        return network_failure_summary("connection failed");
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    const JobId id =
        require_enqueue(manager, make_new_job("old", utf8_path(directory.path() / "old.bin")));
    ASSERT_TRUE(wait_state(manager, id, flowget::DownloadState::failed));

    const std::atomic<bool> cancel{false};
    const QueueRunOutcome outcome = run_loop(manager, {id}, cancel);
    EXPECT_EQ(outcome.exit_code, 0);
    EXPECT_EQ(outcome.new_failed, 0);
    EXPECT_EQ(outcome.previous_failed, 1);
    EXPECT_TRUE(outcome.failed_jobs.empty());
    EXPECT_EQ(starts->load(), 1);
    manager.stop();
}

TEST(QueueRunLoopTest, NewFailedJobExitsOneAndIsNotRetried) {
    TempDir directory;
    auto starts = std::make_shared<std::atomic<int>>(0);
    ManagerOptions options = base_options(directory.path() / "newfailed.db");
    options.runner = [starts](const flowget::DownloadOptions&,
                              const flowget::ProgressCallback&,
                              const std::atomic<bool>*) {
        starts->fetch_add(1);
        return network_failure_summary("connection failed");
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    const JobId id =
        require_enqueue(manager, make_new_job("fail", utf8_path(directory.path() / "f.bin")));

    const std::atomic<bool> cancel{false};
    const QueueRunOutcome outcome = run_loop(manager, {}, cancel);
    EXPECT_EQ(outcome.exit_code, 1);
    EXPECT_EQ(outcome.new_failed, 1);
    ASSERT_EQ(outcome.failed_jobs.size(), 1U);
    EXPECT_EQ(outcome.failed_jobs.front().id, id);
    EXPECT_NE(outcome.failed_jobs.front().error_message.find("connection failed"),
              std::string::npos)
        << outcome.failed_jobs.front().error_message;
    EXPECT_EQ(starts->load(), 1);
    manager.stop();
}

TEST(QueueRunLoopTest, CancelOutOfUnfinishedTakesPriorityOverNewFailure) {
    TempDir directory;
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "priority.db");
    options.runner = [gate](const flowget::DownloadOptions& call,
                            const flowget::ProgressCallback&,
                            const std::atomic<bool>* cancel) {
        if (call.url.find("failing") != std::string::npos) {
            return network_failure_summary("connection failed");
        }
        if (!gate->wait_turn(cancel)) {
            return flowget::test::cancelled_summary();
        }
        return DownloadSummary{};
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    const JobId failing =
        require_enqueue(manager, make_new_job("failing", utf8_path(directory.path() / "f.bin")));
    const JobId slow =
        require_enqueue(manager, make_new_job("slow", utf8_path(directory.path() / "s.bin")));
    ASSERT_TRUE(wait_until([&] {
        const auto failed = manager.snapshot(failing);
        const auto running = manager.snapshot(slow);
        return failed.has_value() && failed->job.state == flowget::DownloadState::failed &&
               running.has_value() && running->job.state == flowget::DownloadState::running;
    }));

    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    QueueRunOutcome outcome;
    std::thread loop_thread([&] {
        outcome = run_loop(manager, {}, cancel);
        done.store(true);
    });
    EXPECT_FALSE(wait_until([&] { return done.load(); }, 60ms));
    cancel.store(true);
    loop_thread.join();

    EXPECT_TRUE(outcome.interrupted);
    EXPECT_TRUE(outcome.unfinished);
    EXPECT_EQ(outcome.new_failed, 1);
    EXPECT_EQ(outcome.exit_code, 130);
    manager.stop();
}

TEST(QueueRunLoopTest, PausedJobIsNotStartedAndNormalModeExitsZero) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "paused-job.db");
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    require_ok(manager.set_queue_paused(true));
    const JobId id =
        require_enqueue(manager, make_new_job("paused", utf8_path(directory.path() / "p.bin")));
    require_ok(manager.pause(id));
    ASSERT_TRUE(manager.snapshot(id).has_value());
    ASSERT_EQ(manager.snapshot(id)->job.state, flowget::DownloadState::paused);

    const std::atomic<bool> cancel{false};
    const QueueRunOutcome outcome = run_loop(manager, {}, cancel);
    EXPECT_EQ(outcome.exit_code, 0);
    EXPECT_EQ(outcome.counts.paused, 1);
    EXPECT_EQ(stats->started_count(), 0);
    manager.stop();
}

TEST(QueueRunLoopTest, PreviouslyFailedCountIsSeparateFromNewFailures) {
    TempDir directory;
    auto fail_all = std::make_shared<std::atomic<int>>(0);
    ManagerOptions options = base_options(directory.path() / "mixed.db");
    options.runner = [fail_all](const flowget::DownloadOptions&,
                                const flowget::ProgressCallback&,
                                const std::atomic<bool>*) {
        fail_all->fetch_add(1);
        return network_failure_summary("connection failed");
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    const JobId old =
        require_enqueue(manager, make_new_job("old", utf8_path(directory.path() / "old.bin")));
    ASSERT_TRUE(wait_state(manager, old, flowget::DownloadState::failed));
    const JobId fresh =
        require_enqueue(manager, make_new_job("fresh", utf8_path(directory.path() / "new.bin")));

    const std::atomic<bool> cancel{false};
    const QueueRunOutcome outcome = run_loop(manager, {old}, cancel);
    EXPECT_EQ(outcome.exit_code, 1);
    EXPECT_EQ(outcome.previous_failed, 1);
    EXPECT_EQ(outcome.new_failed, 1);
    ASSERT_EQ(outcome.failed_jobs.size(), 1U);
    EXPECT_EQ(outcome.failed_jobs.front().id, fresh);
    manager.stop();
}

} // namespace
