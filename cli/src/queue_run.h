#ifndef FLOWGET_CLI_QUEUE_RUN_H
#define FLOWGET_CLI_QUEUE_RUN_H

#include <flowget/download_manager.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace flowget::cli {

class QueueProgressReporter;

// Snapshot counts shown in the progress line and the exit summary.
struct QueueRunCounts {
    std::int64_t total = 0;
    std::int64_t queued = 0;
    std::int64_t running = 0;
    std::int64_t paused = 0;
    std::int64_t completed = 0;
    std::int64_t failed = 0;
    std::int64_t cancelled = 0;
};

// One job that failed during this run (not in the pre-existing failed set). The message is masked.
struct QueueRunFailedJob {
    db::JobId id = 0;
    std::string error_message;
};

struct QueueRunLoopOptions {
    // Wait through an empty or blocked queue until the cancel flag is set.
    bool keep_running = false;
    // Progress output is added in the progress step; the loop itself never writes to stdio.
    bool no_progress = false;
    // Poll interval while work is pending or waiting. Kept within the 100-250 ms contract by the
    // caller; a non-positive value falls back to the default.
    std::chrono::milliseconds poll_interval{100};
    // Optional progress sink fed once per poll. The loop stays free of stdio and owns neither the
    // reporter lifetime nor its finish()/summary output.
    QueueProgressReporter* progress = nullptr;
};

struct QueueRunOutcome {
    // Exit code priority: cancel + unfinished jobs (130) > new failure (1) > blocked in normal
    // mode (1) > success (0).
    int exit_code = 0;
    bool blocked = false;
    bool interrupted = false;
    bool unfinished = false;
    BlockedReason blocked_reason = BlockedReason::none;
    QueueRunCounts counts;
    std::int64_t new_failed = 0;
    std::int64_t previous_failed = 0;
    std::vector<QueueRunFailedJob> failed_jobs;
};

// Polls the manager snapshots until the queue settles (normal mode) or the cancel flag is set.
// The cancel flag is a parameter so unit tests can drive the loop with a plain atomic; the CLI
// passes ConsoleCancelHandler::token(). The loop does not start or stop the manager and never
// prints: the caller owns the manager lifetime, stop() and the exit summary.
QueueRunOutcome run_queue_loop(DownloadManager& manager,
                               const std::set<db::JobId>& pre_failed,
                               const std::atomic<bool>& cancel,
                               QueueRunLoopOptions options = {});

} // namespace flowget::cli

#endif /* FLOWGET_CLI_QUEUE_RUN_H */
