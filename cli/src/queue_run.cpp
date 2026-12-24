#include "queue_run.h"

#include <flowget/download_job.h>
#include <flowget/secret_mask.h>

#include "queue_progress.h"

#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace flowget::cli {

namespace {

std::string masked_text(std::string_view text) {
    return mask_sensitive_headers_in_text(mask_urls_in_text(text));
}

struct SnapshotTally {
    QueueRunCounts counts;
    std::int64_t new_failed = 0;
    std::int64_t previous_failed = 0;
    std::vector<QueueRunFailedJob> failed_jobs;
};

SnapshotTally tally_snapshots(const std::vector<JobSnapshot>& snapshots,
                              const std::set<db::JobId>& pre_failed) {
    SnapshotTally tally;
    tally.counts.total = static_cast<std::int64_t>(snapshots.size());
    for (const JobSnapshot& snapshot : snapshots) {
        switch (snapshot.job.state) {
        case DownloadState::queued:
            ++tally.counts.queued;
            break;
        case DownloadState::running:
            ++tally.counts.running;
            break;
        case DownloadState::paused:
            ++tally.counts.paused;
            break;
        case DownloadState::completed:
            ++tally.counts.completed;
            break;
        case DownloadState::failed:
            ++tally.counts.failed;
            if (pre_failed.contains(snapshot.job.id)) {
                ++tally.previous_failed;
            } else {
                ++tally.new_failed;
                tally.failed_jobs.push_back(
                    QueueRunFailedJob{snapshot.job.id, masked_text(snapshot.job.error_message)});
            }
            break;
        case DownloadState::cancelled:
            ++tally.counts.cancelled;
            break;
        }
    }
    return tally;
}

int interrupted_exit_code(const QueueRunOutcome& outcome) {
    if (outcome.unfinished) {
        return 130;
    }
    return outcome.new_failed > 0 ? 1 : 0;
}

} // namespace

QueueRunOutcome run_queue_loop(DownloadManager& manager,
                               const std::set<db::JobId>& pre_failed,
                               const std::atomic<bool>& cancel,
                               QueueRunLoopOptions options) {
    const std::chrono::milliseconds poll_interval =
        options.poll_interval.count() > 0 ? options.poll_interval : std::chrono::milliseconds{100};

    QueueRunOutcome outcome;
    for (;;) {
        const std::vector<JobSnapshot> snapshots = manager.list_snapshots();
        SnapshotTally tally = tally_snapshots(snapshots, pre_failed);
        outcome.counts = tally.counts;
        outcome.new_failed = tally.new_failed;
        outcome.previous_failed = tally.previous_failed;
        outcome.failed_jobs = std::move(tally.failed_jobs);
        outcome.interrupted = cancel.load(std::memory_order_relaxed);
        outcome.unfinished = outcome.counts.queued > 0 || outcome.counts.running > 0;

        BlockedReason blocked = BlockedReason::none;
        if (outcome.counts.queued > 0 && outcome.counts.running == 0) {
            blocked = manager.blocked_reason();
        }
        outcome.blocked_reason = blocked;
        if (options.progress != nullptr) {
            options.progress->on_poll(snapshots, outcome);
        }

        if (outcome.interrupted) {
            // Priority 1: cancelled with work still unfinished is 130. Otherwise the new-failure
            // result (priority 2) or success applies.
            outcome.exit_code = interrupted_exit_code(outcome);
            return outcome;
        }
        if (options.keep_running) {
            std::this_thread::sleep_for(poll_interval);
            continue;
        }
        if (!outcome.unfinished) {
            outcome.exit_code = outcome.new_failed > 0 ? 1 : 0;
            return outcome;
        }
        if (outcome.counts.queued > 0 && outcome.counts.running == 0 &&
            blocked != BlockedReason::none) {
            outcome.blocked = true;
            outcome.exit_code = 1;
            return outcome;
        }
        std::this_thread::sleep_for(poll_interval);
    }
}

} // namespace flowget::cli
