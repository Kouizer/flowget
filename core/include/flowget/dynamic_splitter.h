#ifndef FLOWGET_DYNAMIC_SPLITTER_H
#define FLOWGET_DYNAMIC_SPLITTER_H

#include <flowget/segment_planner.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace flowget {

// Tuning for the dynamic split decision (S7 plan §2.6/§2.7). Every value is a plain setting so the
// production tuning can be quoted in one place and the unit tests can shorten the windows without
// sleeping. The field defaults are the production values.
struct SplitterSettings {
    // The engine passes minimum_segment_size(total) here, not the 1 MiB floor: a large download
    // needs larger pieces for the same protection against thrashing.
    std::int64_t min_segment_size = kMinSegmentSize;
    double ewma_alpha = 0.3;
    std::chrono::milliseconds sample_interval{200};
    int warmup_samples = 3;
    std::chrono::milliseconds min_eta{2000};
    std::chrono::milliseconds cooldown{1000};
    // The engine sets clamp(kMaxConnections - task_count, 0, ...): splitting must not push the task
    // count above the sidecar limit. Zero disables new splits.
    int max_new_tasks = 0;
};

// One running segment as the engine sees it. `position` is the next byte to write (the end of the
// durable progress), `end` is one past the last byte owned by the task.
struct SplitCandidate {
    std::size_t id = 0;
    std::int64_t position = 0;
    std::int64_t end = 0;
};

struct SplitDecision {
    std::size_t donor = 0;
    std::int64_t split_at = 0;
};

// Splits the donor's remaining range [position, end) in half. Returns nullopt when both halves
// cannot be at least `min_segment_size` bytes; this also rejects a non-positive minimum because a
// zero minimum would allow unbounded splitting. The arithmetic is overflow-safe at the int64
// extremes: the remaining length is computed in uint64, so [INT64_MIN, INT64_MAX) still yields a
// valid point.
[[nodiscard]] std::optional<std::int64_t>
split_point(std::int64_t position, std::int64_t end, std::int64_t min_segment_size) noexcept;

// Decides whether one running segment should be split so that an idle connection can help (S7
// plan §2.6). Pure decision state: no threads, no sleeping, no libcurl, no disk.
//
// Thread safety: NOT thread-safe. Only the engine thread that drives the curl multi handle owns the
// object (the documented single-thread rule, ADR-0001), the same thread that owns ConnectionBudget.
// `consider()` only reads its own state; `on_split_applied()` is the single mutation that starts
// the cooldown and spends one task from the quota, so the engine can retry a decision without side
// effects.
//
// The clock is injectable and named (a lambda in a default argument breaks clang-tidy's mutation
// analysis; tasks/lessons.md, 2026-12-01).
class DynamicSplitter {
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    [[nodiscard]] static std::chrono::steady_clock::time_point now() noexcept {
        return std::chrono::steady_clock::now();
    }

    explicit DynamicSplitter(SplitterSettings settings, Clock clock = &DynamicSplitter::now);

    DynamicSplitter(const DynamicSplitter&) = delete;
    DynamicSplitter& operator=(const DynamicSplitter&) = delete;
    DynamicSplitter(DynamicSplitter&&) = delete;
    DynamicSplitter& operator=(DynamicSplitter&&) = delete;
    ~DynamicSplitter() = default;

    // Starts (or restarts after a retry) a transfer at `position`; the speed estimate restarts from
    // zero samples. The engine calls this for the initial start and for every retry, because a new
    // attempt has a new connection and the old rate is not a prediction of the new one.
    void on_started(std::size_t id, std::int64_t position);

    // Reports the next byte to write at the end of a loop turn. Cheap: it only samples once per
    // `sample_interval` and never allocates after the first call for an id. A position that went
    // backwards is a retry/restart and resets the estimate.
    void on_progress(std::size_t id, std::int64_t position);

    // Forgets a finished (or abandoned) task: it is no longer a donor candidate.
    void on_finished(std::size_t id);

    // Returns a split when a useful one exists; otherwise nullopt and no state change. `idle_slot`
    // means the connection budget allows a new worker AND no task is waiting to start or retrying
    // AND the rate limiter is off. Those conditions belong to the engine: the splitter only sees
    // the budget decision as this flag.
    //
    // Among warm candidates that can be split it picks the one with the longest estimated remaining
    // time (remaining / EWMA speed; a zero-speed candidate has infinite ETA; ties go to the smaller
    // id) and requires that ETA to be at least `min_eta`. It never calls ConnectionBudget: the
    // retry path is the only reducer of the connection target.
    [[nodiscard]] std::optional<SplitDecision> consider(const std::vector<SplitCandidate>& active,
                                                        bool idle_slot);

    // Called once after the engine applied a returned decision: starts the cooldown and spends one
    // task from the quota.
    void on_split_applied();

    // Bytes per second (EWMA) once the candidate has at least `warmup_samples` samples; nullopt
    // before that and for unknown ids.
    [[nodiscard]] std::optional<double> speed(std::size_t id) const;

private:
    struct Sample {
        std::int64_t last_seen_position = 0;
        std::int64_t sampled_position = 0;
        std::chrono::steady_clock::time_point sampled_at;
        double speed = 0.0;
        int count = 0;
    };

    void restart_sample(std::size_t id, std::int64_t position);

    Clock clock_;
    SplitterSettings settings_;
    std::unordered_map<std::size_t, Sample> samples_;
    std::chrono::steady_clock::time_point cooldown_until_;
    int remaining_new_tasks_ = 0;
};

} // namespace flowget

#endif /* FLOWGET_DYNAMIC_SPLITTER_H */
