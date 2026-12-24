// S9f2 progress output: pure byte-rate accounting, line/summary formatting and fake-clock
// reporter timing. No sleeps and no real terminal are needed; the writer callback captures output.

#include <flowget/download_job.h>
#include <flowget/download_manager.h>

#include "queue_progress.h"
#include "queue_run.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::BlockedReason;
using flowget::DownloadState;
using flowget::JobSnapshot;
using flowget::cli::format_exit_summary;
using flowget::cli::format_progress_line;
using flowget::cli::ProgressWriteStatus;
using flowget::cli::QueueProgressReporter;
using flowget::cli::QueueRunCounts;
using flowget::cli::QueueRunFailedJob;
using flowget::cli::QueueRunOutcome;
using flowget::cli::QueueSpeedTracker;
using flowget::db::JobId;

constexpr std::int64_t kMiB = 1024 * 1024;

JobSnapshot snapshot(JobId id, DownloadState state, std::int64_t bytes) {
    JobSnapshot result;
    result.job.id = id;
    result.job.state = state;
    result.bytes_written = bytes;
    return result;
}

QueueRunCounts sample_counts() {
    QueueRunCounts counts;
    counts.total = 500;
    counts.queued = 384;
    counts.running = 2;
    counts.failed = 4;
    counts.completed = 110;
    return counts;
}

TEST(QueueSpeedTrackerTest, ResumedJobFirstObservationIsBaselineAndDoesNotSpike) {
    QueueSpeedTracker tracker;
    tracker.observe({snapshot(1, DownloadState::running, 50 * kMiB)}, 1'000);
    EXPECT_EQ(tracker.transferred_bytes(), 0.0L);
    EXPECT_DOUBLE_EQ(tracker.mebibytes_per_second(1'000), 0.0);
    EXPECT_DOUBLE_EQ(tracker.mebibytes_per_second(2'000), 0.0);

    tracker.observe({snapshot(1, DownloadState::running, 51 * kMiB)}, 2'000);
    EXPECT_EQ(tracker.transferred_bytes(), static_cast<long double>(kMiB));
    EXPECT_NEAR(tracker.mebibytes_per_second(2'000), 1.0, 1e-9);
}

TEST(QueueSpeedTrackerTest, NormalIncreaseTable) {
    struct Row {
        std::int64_t bytes;
        std::int64_t now_ms;
        long double expected_total;
        double expected_rate;
    };

    const Row rows[] = {
        {0, 0, 0.0L, 0.0},
        {1 * kMiB, 1'000, 1.0L * kMiB, 1.0},
        {3 * kMiB, 2'000, 3.0L * kMiB, 1.5},
        {3 * kMiB, 3'000, 3.0L * kMiB, 1.0},
        {7 * kMiB, 5'000, 7.0L * kMiB, 1.4},
    };
    QueueSpeedTracker tracker;
    for (const Row& row : rows) {
        tracker.observe({snapshot(1, DownloadState::running, row.bytes)}, row.now_ms);
        EXPECT_EQ(tracker.transferred_bytes(), row.expected_total) << row.now_ms;
        EXPECT_NEAR(tracker.mebibytes_per_second(row.now_ms), row.expected_rate, 1e-9)
            << row.now_ms;
    }
}

TEST(QueueSpeedTrackerTest, CounterDecreaseAddsNothingAndBecomesNewBaseline) {
    QueueSpeedTracker tracker;
    tracker.observe({snapshot(1, DownloadState::running, 10 * kMiB)}, 1'000);
    tracker.observe({snapshot(1, DownloadState::running, 4 * kMiB)}, 2'000);
    EXPECT_EQ(tracker.transferred_bytes(), 0.0L);
    EXPECT_DOUBLE_EQ(tracker.mebibytes_per_second(2'000), 0.0);

    tracker.observe({snapshot(1, DownloadState::running, 5 * kMiB)}, 3'000);
    EXPECT_EQ(tracker.transferred_bytes(), static_cast<long double>(kMiB));
    EXPECT_NEAR(tracker.mebibytes_per_second(3'000), 0.5, 1e-9);
}

TEST(QueueSpeedTrackerTest, CompletedJobKeepsItsLastObservedValue) {
    QueueSpeedTracker tracker;
    tracker.observe({snapshot(1, DownloadState::running, 5 * kMiB)}, 1'000);
    tracker.observe({snapshot(1, DownloadState::completed, 8 * kMiB)}, 2'000);
    EXPECT_EQ(tracker.transferred_bytes(), 3.0L * kMiB);
    EXPECT_NEAR(tracker.mebibytes_per_second(2'000), 3.0, 1e-9);

    // Later polls that drop the job or report reset counters must not subtract or rebase.
    tracker.observe({}, 3'000);
    EXPECT_EQ(tracker.transferred_bytes(), 3.0L * kMiB);
    tracker.observe({snapshot(1, DownloadState::completed, 0)}, 4'000);
    EXPECT_EQ(tracker.transferred_bytes(), 3.0L * kMiB);
    EXPECT_NEAR(tracker.mebibytes_per_second(4'000), 1.0, 1e-9);
}

TEST(QueueSpeedTrackerTest, ZeroJobsAndMissingTimeAreZero) {
    QueueSpeedTracker tracker;
    tracker.observe({}, 0);
    EXPECT_EQ(tracker.transferred_bytes(), 0.0L);
    EXPECT_DOUBLE_EQ(tracker.mebibytes_per_second(5'000), 0.0);

    tracker.observe({snapshot(1, DownloadState::running, 0)}, 1'000);
    EXPECT_DOUBLE_EQ(tracker.mebibytes_per_second(1'000), 0.0);
    tracker.observe({snapshot(1, DownloadState::running, kMiB)}, 1'000);
    EXPECT_DOUBLE_EQ(tracker.mebibytes_per_second(1'000), 0.0);
}

TEST(QueueSpeedTrackerTest, ClockGoingBackwardsNeverYieldsNegativeSpeed) {
    QueueSpeedTracker tracker;
    tracker.observe({snapshot(1, DownloadState::running, 0)}, 2'000);
    tracker.observe({snapshot(1, DownloadState::running, kMiB)}, 1'000);
    EXPECT_GT(tracker.transferred_bytes(), 0.0L);
    EXPECT_DOUBLE_EQ(tracker.mebibytes_per_second(1'500), 0.0);
    EXPECT_GE(tracker.mebibytes_per_second(3'000), 0.0);
}

TEST(QueueSpeedTrackerTest, VeryLargeNumbersStayFiniteAndNonNegative) {
    const std::int64_t huge = std::numeric_limits<std::int64_t>::max();
    QueueSpeedTracker tracker;
    tracker.observe({snapshot(1, DownloadState::running, 0)}, 0);
    tracker.observe({snapshot(1, DownloadState::running, huge)}, 1'000);
    EXPECT_EQ(tracker.transferred_bytes(), static_cast<long double>(huge));
    const double rate = tracker.mebibytes_per_second(1'000);
    EXPECT_TRUE(std::isfinite(rate));
    EXPECT_GT(rate, 8.7e12);

    tracker.observe(
        {snapshot(2, DownloadState::running, 0), snapshot(1, DownloadState::running, huge)}, 1'000);
    tracker.observe(
        {snapshot(2, DownloadState::running, huge), snapshot(1, DownloadState::running, huge)},
        2'000);
    EXPECT_GT(tracker.transferred_bytes(), static_cast<long double>(huge));
    EXPECT_TRUE(std::isfinite(tracker.mebibytes_per_second(2'000)));
}

TEST(QueueProgressFormatTest, ProgressLineMatchesContract) {
    const std::string line = format_progress_line(sample_counts(), 12.3);
    EXPECT_EQ(line,
              "kuyruk: tamamlanan 110, başarısız 4, çalışan 2, bekleyen 384 | toplam 500 | "
              "iş %22  12.3 MiB/s");
}

TEST(QueueProgressFormatTest, PercentUsesJobCountsAndFloors) {
    const std::string partial =
        format_progress_line(QueueRunCounts{.total = 3, .completed = 1}, 0.0);
    EXPECT_NE(partial.find("iş %33 "), std::string::npos) << partial;

    const std::string empty = format_progress_line(QueueRunCounts{}, 0.0);
    EXPECT_NE(empty.find("iş %0 "), std::string::npos) << empty;

    QueueRunCounts full;
    full.total = 7;
    full.completed = 7;
    EXPECT_NE(format_progress_line(full, 0.0).find("iş %100 "), std::string::npos);
}

TEST(QueueProgressFormatTest, SpeedRoundingAndNonNegativeFormatting) {
    const QueueRunCounts counts{.total = 1, .completed = 1};
    EXPECT_NE(format_progress_line(counts, 1.04).find("1.0 MiB/s"), std::string::npos);
    EXPECT_NE(format_progress_line(counts, 1.06).find("1.1 MiB/s"), std::string::npos);
    EXPECT_NE(format_progress_line(counts, 123.46).find("123.5 MiB/s"), std::string::npos);
    EXPECT_NE(format_progress_line(counts, -9.0).find("0.0 MiB/s"), std::string::npos);
    EXPECT_NE(format_progress_line(counts, 0.0).find("0.0 MiB/s"), std::string::npos);
    EXPECT_NE(format_progress_line(counts, std::nan("")).find("0.0 MiB/s"), std::string::npos);
}

TEST(QueueProgressFormatTest, WaitingReasonIsIncludedOnlyWhenBlocked) {
    const QueueRunCounts counts = sample_counts();
    const std::string paused = format_progress_line(counts, 1.5, BlockedReason::queue_paused);
    EXPECT_NE(paused.find("bekleniyor: kuyruk duraklatılmış"), std::string::npos) << paused;

    const std::string outside = format_progress_line(counts, 1.5, BlockedReason::outside_schedule);
    EXPECT_NE(outside.find("bekleniyor: çizelge penceresi dışı"), std::string::npos) << outside;

    const std::string none = format_progress_line(counts, 1.5, BlockedReason::none);
    EXPECT_EQ(none.find("bekleniyor"), std::string::npos) << none;
}

TEST(QueueProgressFormatTest, ExitSummaryListsFailuresMaskedAndCappedAtTwenty) {
    QueueRunOutcome outcome;
    outcome.counts = QueueRunCounts{
        .total = 500, .queued = 0, .running = 0, .paused = 2, .completed = 473, .failed = 25};
    outcome.new_failed = 25;
    outcome.previous_failed = 3;
    for (JobId id = 1; id <= 25; ++id) {
        QueueRunFailedJob job;
        job.id = id;
        job.error_message =
            id == 1 ? "Authorization: Bearer S3CR3T-xyz\nretry gave up" : "connection failed";
        outcome.failed_jobs.push_back(std::move(job));
    }

    const std::string summary = format_exit_summary(outcome);
    EXPECT_NE(summary.find("özet: tamamlanan 473"), std::string::npos) << summary;
    EXPECT_NE(summary.find("önceki başarısız: 3"), std::string::npos) << summary;
    EXPECT_NE(summary.find("2 iş duraklatılmış"), std::string::npos) << summary;
    EXPECT_NE(summary.find("başarısız iş 1: Authorization: *** retry gave up"), std::string::npos)
        << summary;
    EXPECT_EQ(summary.find("S3CR3T-xyz"), std::string::npos) << summary;
    EXPECT_NE(summary.find("başarısız iş 20:"), std::string::npos) << summary;
    EXPECT_EQ(summary.find("başarısız iş 21:"), std::string::npos) << summary;
    EXPECT_NE(summary.find("…ve 5 tane daha"), std::string::npos) << summary;
}

TEST(QueueProgressFormatTest, ExitSummaryWithoutFailuresIsConcise) {
    QueueRunOutcome outcome;
    outcome.counts.total = 2;
    outcome.counts.completed = 2;
    const std::string summary = format_exit_summary(outcome);
    EXPECT_NE(summary.find("önceki başarısız: 0"), std::string::npos) << summary;
    EXPECT_EQ(summary.find("başarısız iş"), std::string::npos) << summary;
    EXPECT_EQ(summary.find("tane daha"), std::string::npos) << summary;
}

TEST(QueueProgressReporterTest, NonTtyPrintsAtMostOncePerSecondWithFakeClock) {
    std::int64_t now = 0;
    std::vector<std::string> writes;
    QueueProgressReporter reporter(
        [&writes](std::string_view text) {
            writes.emplace_back(text);
            return ProgressWriteStatus::ok;
        },
        false,
        true,
        [&now] { return now; });

    QueueRunOutcome outcome;
    outcome.counts.total = 1;
    outcome.counts.running = 1;
    JobSnapshot job = snapshot(1, DownloadState::running, 0);

    reporter.on_poll({job}, outcome);
    ASSERT_EQ(writes.size(), 1U);
    EXPECT_EQ(writes.front().back(), '\n');

    job.bytes_written = kMiB;
    now = 500;
    reporter.on_poll({job}, outcome);
    EXPECT_EQ(writes.size(), 1U);

    now = 1'000;
    reporter.on_poll({job}, outcome);
    ASSERT_EQ(writes.size(), 2U);
    EXPECT_NE(writes.back().find("1.0 MiB/s"), std::string::npos) << writes.back();

    reporter.finish();
    EXPECT_EQ(writes.size(), 2U);
}

TEST(QueueProgressReporterTest, TtyRefreshesEachPollWithCarriageReturnAndFinalNewline) {
    std::int64_t now = 0;
    std::vector<std::string> writes;
    QueueProgressReporter reporter(
        [&writes](std::string_view text) {
            writes.emplace_back(text);
            return ProgressWriteStatus::ok;
        },
        true,
        true,
        [&now] { return now; });

    QueueRunOutcome outcome;
    outcome.counts.total = 1;
    outcome.counts.running = 1;
    const JobSnapshot job = snapshot(1, DownloadState::running, 0);

    reporter.on_poll({job}, outcome);
    now = 100;
    reporter.on_poll({job}, outcome);
    ASSERT_EQ(writes.size(), 2U);
    EXPECT_EQ(writes[0].front(), '\r');
    EXPECT_EQ(writes[1].front(), '\r');
    EXPECT_NE(writes[1].back(), '\n') << "TTY lines must stay on one refreshed line";

    reporter.finish();
    ASSERT_EQ(writes.size(), 3U);
    EXPECT_EQ(writes.back(), "\n");

    reporter.finish();
    EXPECT_EQ(writes.size(), 3U);
}

TEST(QueueProgressReporterTest, DisabledReporterWritesNothing) {
    std::vector<std::string> writes;
    QueueProgressReporter reporter(
        [&writes](std::string_view text) {
            writes.emplace_back(text);
            return ProgressWriteStatus::ok;
        },
        true,
        false,
        [] { return std::int64_t{0}; });
    QueueRunOutcome outcome;
    outcome.counts.total = 1;
    reporter.on_poll({snapshot(1, DownloadState::running, 0)}, outcome);
    reporter.finish();
    EXPECT_TRUE(writes.empty());
}

TEST(QueueProgressReporterTest, BrokenPipeClosesProgressWithoutOutputFailure) {
    std::vector<std::string> writes;
    QueueProgressReporter reporter(
        [&writes](std::string_view text) {
            writes.emplace_back(text);
            return ProgressWriteStatus::broken_pipe;
        },
        true,
        true,
        [] { return std::int64_t{0}; });
    QueueRunOutcome outcome;
    outcome.counts.total = 1;
    outcome.counts.running = 1;
    reporter.on_poll({snapshot(1, DownloadState::running, 0)}, outcome);
    EXPECT_TRUE(reporter.output_closed());
    EXPECT_FALSE(reporter.output_failed());
    ASSERT_EQ(writes.size(), 1U);
    reporter.on_poll({snapshot(1, DownloadState::running, 0)}, outcome);
    reporter.finish();
    EXPECT_EQ(writes.size(), 1U);
}

TEST(QueueProgressReporterTest, IoErrorIsRecordedAndNotTreatedAsBrokenPipe) {
    std::vector<std::string> writes;
    QueueProgressReporter reporter(
        [&writes](std::string_view text) {
            writes.emplace_back(text);
            return ProgressWriteStatus::io_error;
        },
        true,
        true,
        [] { return std::int64_t{0}; });
    QueueRunOutcome outcome;
    outcome.counts.total = 1;
    reporter.on_poll({snapshot(1, DownloadState::running, 0)}, outcome);
    EXPECT_TRUE(reporter.output_closed());
    EXPECT_TRUE(reporter.output_failed());
    ASSERT_EQ(writes.size(), 1U);
    reporter.on_poll({snapshot(1, DownloadState::running, 0)}, outcome);
    reporter.finish();
    EXPECT_EQ(writes.size(), 1U);
}

TEST(QueueProgressReporterTest, ShowsWaitingReasonWhenQueueIsBlocked) {
    std::vector<std::string> writes;
    QueueProgressReporter reporter(
        [&writes](std::string_view text) {
            writes.emplace_back(text);
            return ProgressWriteStatus::ok;
        },
        false,
        true,
        [] { return std::int64_t{0}; });
    QueueRunOutcome outcome;
    outcome.counts.total = 2;
    outcome.counts.queued = 2;
    outcome.blocked_reason = BlockedReason::outside_schedule;
    reporter.on_poll({snapshot(1, DownloadState::queued, 0)}, outcome);
    ASSERT_EQ(writes.size(), 1U);
    EXPECT_NE(writes.front().find("bekleniyor: çizelge penceresi dışı"), std::string::npos)
        << writes.front();
}

} // namespace
