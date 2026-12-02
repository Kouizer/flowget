#ifndef FLOWGET_RETRY_POLICY_H
#define FLOWGET_RETRY_POLICY_H

#include <flowget/http_client.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace flowget {

// Retry budget and backoff constants from the S6 plan (§4/§5). They are named here because the
// engines (S6b) and the unit tests must agree on the exact values.
inline constexpr std::int64_t kProgressResetBytes = std::int64_t{64} * 1024;
inline constexpr int kMaxConsecutiveNoProgressAttempts = 5;
inline constexpr std::chrono::milliseconds kMaxRetryWaitWithoutProgress{120'000};
inline constexpr std::chrono::milliseconds kMaxNoProgressWall{120'000};
inline constexpr std::chrono::milliseconds kBaseBackoff{500};
inline constexpr std::chrono::milliseconds kBackoffCap{30'000};
inline constexpr std::chrono::milliseconds kRetryAfterCap{60'000};
inline constexpr std::chrono::milliseconds kRetryAfterFloor{100};

// Per-download retry tuning. The defaults are exactly the production values above; tests lower them
// to milliseconds so retry scenarios run fast without changing the shipped behaviour (S6b1
// deviation D). Every knob is a plain value: the policy still has no clock and no hidden state.
struct RetrySettings {
    std::int64_t progress_reset_bytes = kProgressResetBytes;
    int max_consecutive_no_progress_attempts = kMaxConsecutiveNoProgressAttempts;
    std::chrono::milliseconds max_retry_wait_without_progress = kMaxRetryWaitWithoutProgress;
    std::chrono::milliseconds max_no_progress_wall = kMaxNoProgressWall;
    std::chrono::milliseconds base_backoff = kBaseBackoff;
    std::chrono::milliseconds backoff_cap = kBackoffCap;
    std::chrono::milliseconds retry_after_cap = kRetryAfterCap;
    std::chrono::milliseconds retry_after_floor = kRetryAfterFloor;
    // Per-transfer stall watchdog (S6c). Independent of the retry budgets: a transfer that receives
    // no byte for this long fails with HttpError::timeout and then consumes the normal retry
    // budget.
    std::chrono::milliseconds stall_timeout{90'000};
};

// What the policy should do with a failed attempt (S6 plan §3).
enum class RetryClass {
    permanent = 0, // do not retry; the error is reported as-is
    transient,     // retry from the durable `done` offset after a backoff
    throttle,      // retry, and lower the connection target (429/503/403-after-success)
    cancelled,     // user cancel; never retry
};

struct RetryInput {
    HttpError error = HttpError::none;
    long status = 0;
    int curl_code = 0;
    // A request in this download already succeeded (probe 2xx/416 or a segment/stream wrote bytes).
    bool prior_success = false;
    bool cancel = false;
};

// Maps a failure onto the S6 classification table. The raw curl code is only consulted when the
// transport did not attach a more specific HttpError, so the taxonomy stays the primary input.
[[nodiscard]] RetryClass classify(const RetryInput& input) noexcept;

// Un-jittered exponential backoff for the n-th consecutive no-progress failure (1-based):
// 500 ms, 1 s, 2 s, ... capped at 30 s. Values <= 0 return the base delay.
[[nodiscard]] std::chrono::milliseconds backoff_delay(int consecutive_failures) noexcept;
[[nodiscard]] std::chrono::milliseconds backoff_delay(int consecutive_failures,
                                                      const RetrySettings& settings) noexcept;

struct RetryAfterValue {
    bool present = false;
    bool capped = false;
    std::chrono::milliseconds delay{0};
    std::string note;
};

// Parses a `Retry-After` header value: delta-seconds or an RFC 7231 HTTP-date. Zero or a date in
// the past yields kRetryAfterFloor; values above kRetryAfterCap are clipped and carry a note;
// unparsable values are ignored (`present == false`) so the caller falls back to the backoff.
[[nodiscard]] RetryAfterValue parse_retry_after(std::string_view value,
                                                std::chrono::system_clock::time_point now);
[[nodiscard]] RetryAfterValue parse_retry_after(std::string_view value,
                                                std::chrono::system_clock::time_point now,
                                                const RetrySettings& settings);

struct RetryDecision {
    bool retry = false;
    RetryClass retry_class = RetryClass::permanent;
    std::chrono::milliseconds delay{0};
    bool retry_after_capped = false;
    std::string note;
};

// Pure retry state machine: no sleeping, no threads, no global clock or RNG. The engine asks for a
// decision after each failed attempt and waits on its own event loop until `delay` has elapsed, so
// a retry never blocks other connections or Ctrl+C (ADR-0001).
class RetryPolicy {
public:
    using SteadyClock = std::function<std::chrono::steady_clock::time_point()>;
    using WallClock = std::function<std::chrono::system_clock::time_point()>;
    // Uniform in [0, 1); equal jitter uses the lower half of the backoff window.
    using Random = std::function<double()>;

    RetryPolicy(SteadyClock steady_clock,
                WallClock wall_clock,
                Random random,
                RetrySettings settings = {});

    // Records body bytes written by the current attempt. Crossing kProgressResetBytes once per
    // attempt clears the failure and wait budgets and moves the no-progress wall.
    void note_progress(std::int64_t bytes);

    // Download-wide progress (another segment is streaming) moves this task's no-progress wall.
    // Only the wall timestamp moves: the attempt and wait budgets still count this task's own
    // failures, so a task that keeps failing cannot retry forever just because others progress.
    void note_download_progress() {
        last_progress_ = steady_clock_();
    }

    // Ends the current attempt and decides whether (and after how long) to retry it.
    [[nodiscard]] RetryDecision on_failure(const RetryInput& input,
                                           std::string_view retry_after = {});

    void cancel() noexcept {
        cancelled_ = true;
    }

    [[nodiscard]] bool cancelled() const noexcept {
        return cancelled_;
    }

    [[nodiscard]] int consecutive_failures() const noexcept {
        return consecutive_failures_;
    }

    [[nodiscard]] std::chrono::milliseconds wait_spent() const noexcept {
        return wait_spent_;
    }

    [[nodiscard]] const RetrySettings& settings() const noexcept {
        return settings_;
    }

private:
    void end_attempt() noexcept;

    SteadyClock steady_clock_;
    WallClock wall_clock_;
    Random random_;
    RetrySettings settings_;
    std::chrono::steady_clock::time_point last_progress_;
    std::chrono::milliseconds wait_spent_{0};
    std::int64_t attempt_bytes_ = 0;
    int consecutive_failures_ = 0;
    bool attempt_progressed_ = false;
    bool cancelled_ = false;
};

// Production policy wired to the real clocks and a thread-local uniform RNG. Each download owns one
// policy; the engine asks it for a decision after every failed attempt.
[[nodiscard]] RetryPolicy make_retry_policy(const RetrySettings& settings = {});

} // namespace flowget

#endif /* FLOWGET_RETRY_POLICY_H */
