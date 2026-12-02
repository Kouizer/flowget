#ifndef FLOWGET_RATE_LIMITER_H
#define FLOWGET_RATE_LIMITER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>

namespace flowget {

// Global token bucket for the S6c body throttling (S6 plan §9).
//
// The limiter is shared state: M2 may run several downloads on their own engine threads against one
// limiter, so every read and write of the bucket is guarded by one mutex. libcurl handles stay on
// the engine thread (ADR-0001); only the bucket crosses threads.
//
// The mutex is a leaf lock: while it is held nothing else runs (no libcurl call, no disk I/O, no
// logging). The clock is injectable so the unit tests are deterministic; production uses
// `RateLimiter::now`.
//
// Semantics:
//  * `RateLimiter(0)` is an unlimited object: `unlimited()` is true, `try_consume()` always
//    succeeds and consumes nothing.
//  * Tokens refill continuously at `rate()` per second and never exceed `capacity()`.
//  * `try_consume(bytes)` only requires a positive balance, then subtracts `bytes` even if that
//    makes the balance negative (debt). A 256 KiB chunk is larger than the capacity at any speed
//    below ~2.6 MiB/s; requiring `tokens >= bytes` would deadlock instead of smoothing.
//  * The rate is fixed at construction; there is no `set_rate()`.
class RateLimiter {
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // The production clock, as a named function: a lambda in a default argument materialises into
    // every caller and breaks clang-tidy's mutation analysis (tasks/lessons.md, 2026-12-01).
    [[nodiscard]] static std::chrono::steady_clock::time_point now() noexcept {
        return std::chrono::steady_clock::now();
    }

    // `bytes_per_second == 0` means unlimited. The rate is clamped to 1 TiB/s so the refill and the
    // wait arithmetic below can never overflow a 64-bit token count.
    explicit RateLimiter(std::uint64_t bytes_per_second, Clock clock = &RateLimiter::now);

    RateLimiter(const RateLimiter&) = delete;
    RateLimiter& operator=(const RateLimiter&) = delete;
    RateLimiter(RateLimiter&&) = delete;
    RateLimiter& operator=(RateLimiter&&) = delete;
    ~RateLimiter() = default;

    [[nodiscard]] bool unlimited() const;
    [[nodiscard]] std::uint64_t rate() const;
    // Burst budget: clamp(rate / 10, 1 KiB, 1 MiB). One chunk may overshoot it into debt.
    [[nodiscard]] std::int64_t capacity() const;

    // True when the bucket had a positive balance; the bytes are then subtracted (possibly going
    // negative). False consumes nothing, so the caller can retry the same chunk later unchanged.
    bool try_consume(std::size_t bytes);

    // Time until the bucket holds a positive balance again: 0 when it already does, otherwise
    // ceil((-tokens + 1) / rate * 1000) ms, never below 1 ms.
    [[nodiscard]] std::chrono::milliseconds time_until_available();

private:
    void refill_locked(std::chrono::steady_clock::time_point now);

    mutable std::mutex mutex_;
    Clock clock_;
    std::chrono::steady_clock::time_point last_refill_;
    std::uint64_t rate_ = 0;
    std::int64_t capacity_ = 0;
    // Fractional tokens need a floating type: a 1 B/s bucket gains one token per second, and an
    // integer balance would either lose those fractions or round every sub-second refill to zero.
    double tokens_ = 0.0;
};

} // namespace flowget

#endif /* FLOWGET_RATE_LIMITER_H */
