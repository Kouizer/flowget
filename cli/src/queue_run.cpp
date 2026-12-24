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
        QueueRunCounts counts;
        counts.total = static_cast<std::int64_t>(snapshots.size());
        outcome.new_failed = 0;
        outcome.previous_failed = 0;
        outcome.failed_jobs.clear();
        for (const JobSnapshot& snapshot : snapshots) {
            switch (snapshot.job.state) {
            case DownloadState::queued:
                ++counts.queued;
                break;
            case DownloadState::running:
                ++counts.running;
                break;
            case DownloadState::paused:
                ++counts.paused;
                break;
            case DownloadState::completed:
                ++counts.completed;
                break;
            case DownloadState::failed:
                ++counts.failed;
                if (pre_failed.count(snapshot.job.id) != 0) {
                    ++outcome.previous_failed;
                } else {
                    ++outcome.new_failed;
                    outcome.failed_jobs.push_back(QueueRunFailedJob{
                        snapshot.job.id, masked_text(snapshot.job.error_message)});
                }
                break;
            case DownloadState::cancelled:
                ++counts.cancelled;
                break;
            }
        }
        outcome.counts = counts;
        outcome.interrupted = cancel.load(std::memory_order_relaxed);
        outcome.unfinished = counts.queued > 0 || counts.running > 0;

        BlockedReason blocked = BlockedReason::none;
        if (counts.queued > 0 && counts.running == 0) {
            blocked = manager.blocked_reason();
        }
        outcome.blocked_reason = blocked;
        if (options.progress != nullptr) {
            options.progress->on_poll(snapshots, outcome);
        }

        if (outcome.interrupted) {
            // Priority 1: cancelled with work still unfinished is 130. Otherwise the new-failure
            // result (priority 2) or success applies.
            outcome.exit_code = outcome.unfinished ? 130 : (outcome.new_failed > 0 ? 1 : 0);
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
        if (counts.queued > 0 && counts.running == 0 && blocked != BlockedReason::none) {
            outcome.blocked = true;
            outcome.exit_code = 1;
            return outcome;
        }
        std::this_thread::sleep_for(poll_interval);
    }
}

} // namespace flowget::cli
