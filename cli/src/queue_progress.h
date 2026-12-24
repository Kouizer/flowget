#ifndef FLOWGET_CLI_QUEUE_PROGRESS_H
#define FLOWGET_CLI_QUEUE_PROGRESS_H

#include <flowget/download_job.h>
#include <flowget/download_manager.h>

#include "queue_run.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flowget::cli {

// Pure transferred-byte accounting for one `queue run` (S9f2).
//
// A job's first observation in this run is its baseline and adds nothing (a resumed job first seen
// at 50 MiB must not spike the rate). Later observations add only a positive increase; a lower
// counter adds nothing and becomes the new baseline. A job observed as completed stops changing so
// its last observed value is retained. Speed is the counted bytes over the elapsed time since the
// first job observation, and is never negative.
class QueueSpeedTracker {
public:
    void observe(const std::vector<JobSnapshot>& snapshots, std::int64_t now_ms);

    [[nodiscard]] long double transferred_bytes() const noexcept {
        return transferred_bytes_;
    }

    [[nodiscard]] double mebibytes_per_second(std::int64_t now_ms) const noexcept;

private:
    struct Entry {
        std::int64_t last_bytes = 0;
        bool completed = false;
    };

    std::map<db::JobId, Entry> entries_;
    long double transferred_bytes_ = 0.0L;
    std::optional<std::int64_t> first_ms_;
};

// One progress line (without the \r/\n terminator). `waiting` adds the keep-running wait reason.
[[nodiscard]] std::string format_progress_line(const QueueRunCounts& counts,
                                               double mib_per_second,
                                               BlockedReason waiting = BlockedReason::none);

// Exit summary: counts, paused note, previous-failed count shown separately, and this run's new
// failures (id + masked one-line error) capped at max_failed_lines with an overflow line.
[[nodiscard]] std::string format_exit_summary(const QueueRunOutcome& outcome,
                                              std::size_t max_failed_lines = 20);

// Non-TTY progress lines are spaced by at least this interval.
inline constexpr std::chrono::milliseconds kProgressInterval{1000};

enum class ProgressWriteStatus {
    ok,
    // The reader closed the progress stream: progress output is disabled, the run continues.
    broken_pipe,
    // Any other write failure: not swallowed (reported through output_failed()).
    io_error,
};

using ProgressWriter = std::function<ProgressWriteStatus(std::string_view)>;
using MonotonicMsClock = std::function<std::int64_t()>;

// Writes to stderr and classifies EPIPE separately from other I/O errors.
ProgressWriter make_stderr_writer();
[[nodiscard]] bool stderr_is_tty();
[[nodiscard]] std::int64_t default_monotonic_ms();

// Writes progress to a writer at a fixed interval (non-TTY) or refreshes one line with \r (TTY).
// The clock is injectable so unit tests can advance time without sleeping.
class QueueProgressReporter {
public:
    QueueProgressReporter(ProgressWriter writer,
                          bool is_tty,
                          bool enabled,
                          MonotonicMsClock now_ms = {});

    // Feeds one snapshot poll to the speed tracker and emits a line when due.
    void on_poll(const std::vector<JobSnapshot>& snapshots, const QueueRunOutcome& outcome);
    // Ends the TTY line (newline) once; non-TTY writes nothing. Idempotent.
    void finish();

    [[nodiscard]] bool output_closed() const noexcept {
        return closed_;
    }

    [[nodiscard]] bool output_failed() const noexcept {
        return failed_;
    }

private:
    ProgressWriter writer_;
    bool is_tty_ = false;
    bool enabled_ = false;
    MonotonicMsClock now_ms_;
    QueueSpeedTracker speed_;
    std::optional<std::int64_t> last_progress_ms_;
    bool wrote_tty_line_ = false;
    bool closed_ = false;
    bool failed_ = false;
};

} // namespace flowget::cli

#endif /* FLOWGET_CLI_QUEUE_PROGRESS_H */
