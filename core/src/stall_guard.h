#ifndef FLOWGET_STALL_GUARD_H
#define FLOWGET_STALL_GUARD_H

// Per-transfer progress watchdog (S6c, S6 plan §8). It replaces libcurl's LOW_SPEED_* options,
// which only look at the average speed and cannot tell a deliberate PAUSE from a dead connection.
//
// The guard measures "no byte at all arrived (header or body)" and is driven by the engine thread
// that owns the easy handle, so it needs no locking. A paused transfer calls note_paused(), which
// counts as activity: a limiter pause is not a stall.

#include <chrono>
#include <functional>
#include <utility>

namespace flowget::detail {

class StallGuard {
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // The production clock as a named function (a lambda in a default argument breaks clang-tidy's
    // mutation analysis; tasks/lessons.md, 2026-12-01).
    [[nodiscard]] static std::chrono::steady_clock::time_point now() noexcept {
        return std::chrono::steady_clock::now();
    }

    // A non-positive timeout disables the guard: `expired()` is then always false.
    explicit StallGuard(std::chrono::milliseconds timeout, Clock clock = &StallGuard::now)
        : clock_(std::move(clock)), timeout_(timeout), last_activity_(clock_()) {}

    void note_activity() {
        last_activity_ = clock_();
    }

    // Deliberate throttling (rate-limiter PAUSE) must not be mistaken for a dead connection.
    void note_paused() {
        note_activity();
    }

    [[nodiscard]] bool expired() const {
        if (timeout_ <= std::chrono::milliseconds::zero()) {
            return false;
        }
        // A clock that went backwards yields a negative age, which is never a stall.
        return clock_() - last_activity_ > timeout_;
    }

private:
    Clock clock_;
    std::chrono::milliseconds timeout_;
    std::chrono::steady_clock::time_point last_activity_;
};

} // namespace flowget::detail

#endif /* FLOWGET_STALL_GUARD_H */
