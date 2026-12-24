#include "queue_progress.h"

#include <flowget/secret_mask.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace flowget::cli {

namespace {

constexpr long double kMiB = 1024.0L * 1024.0L;

std::string single_line_masked(std::string_view text) {
    std::string masked = mask_sensitive_headers_in_text(mask_urls_in_text(text));
    for (char& character : masked) {
        if (character == '\r' || character == '\n') {
            character = ' ';
        }
    }
    return masked;
}

const char* waiting_reason_text(BlockedReason reason) {
    switch (reason) {
    case BlockedReason::queue_paused:
        return "kuyruk duraklatılmış";
    case BlockedReason::outside_schedule:
        return "çizelge penceresi dışı";
    case BlockedReason::none:
        break;
    }
    return "bilinmeyen neden";
}

} // namespace

void QueueSpeedTracker::observe(const std::vector<JobSnapshot>& snapshots, std::int64_t now_ms) {
    if (snapshots.empty()) {
        return;
    }
    for (const JobSnapshot& snapshot : snapshots) {
        const std::int64_t current = std::max<std::int64_t>(0, snapshot.bytes_written);
        const bool completed = snapshot.job.state == DownloadState::completed;
        const auto [it, inserted] =
            entries_.try_emplace(snapshot.job.id, Entry{current, completed});
        if (inserted || it->second.completed) {
            continue;
        }
        if (current > it->second.last_bytes) {
            transferred_bytes_ += static_cast<long double>(current - it->second.last_bytes);
        }
        it->second.last_bytes = current;
        it->second.completed = completed;
    }
    if (!first_ms_.has_value()) {
        first_ms_ = now_ms;
    }
}

double QueueSpeedTracker::mebibytes_per_second(std::int64_t now_ms) const noexcept {
    if (!first_ms_.has_value() || !(transferred_bytes_ > 0.0L)) {
        return 0.0;
    }
    const long double elapsed_ms =
        static_cast<long double>(now_ms) - static_cast<long double>(*first_ms_);
    if (!(elapsed_ms > 0.0L)) {
        return 0.0;
    }
    const long double rate = (transferred_bytes_ / kMiB) * 1000.0L / elapsed_ms;
    if (!(rate > 0.0L)) {
        return 0.0;
    }
    const auto limit = static_cast<long double>(std::numeric_limits<double>::max());
    return static_cast<double>(std::min(rate, limit));
}

std::string
format_progress_line(const QueueRunCounts& counts, double mib_per_second, BlockedReason waiting) {
    const double safe_rate =
        (mib_per_second > 0.0 && std::isfinite(mib_per_second)) ? mib_per_second : 0.0;
    std::array<char, 128> speed{};
    std::snprintf(speed.data(), speed.size(), "%.1f", safe_rate);

    std::int64_t percent = 0;
    if (counts.total > 0) {
        const std::int64_t completed = std::clamp<std::int64_t>(counts.completed, 0, counts.total);
        const long double ratio =
            static_cast<long double>(completed) * 100.0L / static_cast<long double>(counts.total);
        percent = static_cast<std::int64_t>(std::floor(ratio));
    }

    std::string line = "kuyruk: tamamlanan " + std::to_string(counts.completed) + ", başarısız " +
                       std::to_string(counts.failed) + ", çalışan " +
                       std::to_string(counts.running) + ", bekleyen " +
                       std::to_string(counts.queued) + " | toplam " + std::to_string(counts.total) +
                       " | iş %" + std::to_string(percent) + "  " + speed.data() + " MiB/s";
    if (waiting != BlockedReason::none) {
        line += " | bekleniyor: ";
        line += waiting_reason_text(waiting);
    }
    return line;
}

std::string format_exit_summary(const QueueRunOutcome& outcome, std::size_t max_failed_lines) {
    const QueueRunCounts& counts = outcome.counts;
    std::string text =
        "özet: tamamlanan " + std::to_string(counts.completed) + ", başarısız " +
        std::to_string(counts.failed) + ", çalışan " + std::to_string(counts.running) +
        ", bekleyen " + std::to_string(counts.queued) + ", duraklatılmış " +
        std::to_string(counts.paused) + " | toplam " + std::to_string(counts.total) + "\n";
    if (counts.paused > 0) {
        text += std::to_string(counts.paused) + " iş duraklatılmış\n";
    }
    text += "önceki başarısız: " + std::to_string(outcome.previous_failed) + "\n";

    const std::size_t shown = std::min(outcome.failed_jobs.size(), max_failed_lines);
    for (std::size_t index = 0; index < shown; ++index) {
        const QueueRunFailedJob& job = outcome.failed_jobs[index];
        text += "başarısız iş " + std::to_string(job.id) + ": " +
                single_line_masked(job.error_message) + "\n";
    }
    if (outcome.failed_jobs.size() > shown) {
        text += "…ve " + std::to_string(outcome.failed_jobs.size() - shown) + " tane daha\n";
    }
    return text;
}

ProgressWriter make_stderr_writer() {
    return [](std::string_view text) -> ProgressWriteStatus {
        errno = 0;
        const std::size_t written = std::fwrite(text.data(), 1, text.size(), stderr);
        int error = written == text.size() ? 0 : errno;
        if (written == text.size() && std::fflush(stderr) != 0) {
            error = errno;
        }
        if (error == 0) {
            return ProgressWriteStatus::ok;
        }
        std::clearerr(stderr);
#ifdef EPIPE
        if (error == EPIPE) {
            return ProgressWriteStatus::broken_pipe;
        }
#endif
        return ProgressWriteStatus::io_error;
    };
}

bool stderr_is_tty() {
#ifdef _WIN32
    return _isatty(_fileno(stderr)) != 0;
#else
    return ::isatty(fileno(stderr)) != 0;
#endif
}

std::int64_t default_monotonic_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

QueueProgressReporter::QueueProgressReporter(ProgressWriter writer,
                                             bool is_tty,
                                             bool enabled,
                                             MonotonicMsClock now_ms)
    : writer_(std::move(writer)), is_tty_(is_tty), enabled_(enabled), now_ms_(std::move(now_ms)) {
    if (!now_ms_) {
        now_ms_ = [] { return default_monotonic_ms(); };
    }
}

void QueueProgressReporter::on_poll(const std::vector<JobSnapshot>& snapshots,
                                    const QueueRunOutcome& outcome) {
    if (!enabled_ || closed_ || !writer_) {
        return;
    }
    const std::int64_t now = now_ms_();
    speed_.observe(snapshots, now);

    const bool due = is_tty_ || !last_progress_ms_.has_value() ||
                     (now - *last_progress_ms_) >= kProgressInterval.count();
    if (!due) {
        return;
    }

    BlockedReason waiting = BlockedReason::none;
    if (outcome.counts.queued > 0 && outcome.counts.running == 0 &&
        outcome.blocked_reason != BlockedReason::none) {
        waiting = outcome.blocked_reason;
    }
    const std::string line =
        format_progress_line(outcome.counts, speed_.mebibytes_per_second(now), waiting);
    std::string text;
    if (is_tty_) {
        text = "\r";
        text += line;
    } else {
        text = line;
        text += '\n';
    }

    const ProgressWriteStatus status = writer_(text);
    if (status == ProgressWriteStatus::ok) {
        last_progress_ms_ = now;
        if (is_tty_) {
            wrote_tty_line_ = true;
        }
        return;
    }
    closed_ = true;
    if (status == ProgressWriteStatus::io_error) {
        failed_ = true;
    }
}

void QueueProgressReporter::finish() {
    if (!enabled_ || closed_ || !writer_ || !is_tty_ || !wrote_tty_line_) {
        return;
    }
    const ProgressWriteStatus status = writer_("\n");
    wrote_tty_line_ = false;
    if (status != ProgressWriteStatus::ok) {
        closed_ = true;
        if (status == ProgressWriteStatus::io_error) {
            failed_ = true;
        }
    }
}

} // namespace flowget::cli
