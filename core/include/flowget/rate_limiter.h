#ifndef FLOWGET_RATE_LIMITER_H
#define FLOWGET_RATE_LIMITER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

namespace flowget {

// Token bucket for body throttling (S6 plan §9) with an optional parent bucket for hierarchical
// limits (S9d: a per-download child under one shared global parent).
//
// The limiter is shared state: several downloads run on their own engine threads against one or
// more limiters, so every read and write of a bucket is guarded by one mutex. Lock order is always
// child -> parent; a parent never locks a child, so the hierarchy cannot deadlock. Each mutex is
// effectively a leaf lock: while it is held nothing else runs (no libcurl call, no disk I/O, no
// logging). The clock is injectable so the unit tests are deterministic; production uses
// `RateLimiter::now`.
//
// Semantics:
//  * `RateLimiter(0)` (and a child with rate 0 whose ancestors are unlimited) is an unlimited
//    object: `unlimited()` is true, `try_consume()` always succeeds and consumes nothing.
//  * Tokens refill continuously at `rate()` per second and never exceed `capacity()`.
//  * `try_consume(bytes)` only requires a positive balance, then subtracts `bytes` even if that
//    makes the balance negative (debt). A 256 KiB chunk is larger than the capacity at any speed
//    below ~2.6 MiB/s; requiring `tokens >= bytes` would deadlock instead of smoothing.
//  * With a parent, `try_consume(bytes)` is atomic across the pair: both limited buckets must have
//    a positive balance, and only then are both charged. An unlimited child only charges its
//    parent. A failed call charges neither.
//  * The rate is adjustable at runtime via `set_rate()`; decreasing it clamps the balance to the
//    new capacity, and switching from unlimited to limited starts from a full bucket.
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

    // Child bucket under `parent`; the child keeps the parent alive. Pass a null parent for a
    // standalone limiter.
    RateLimiter(std::uint64_t bytes_per_second,
                std::shared_ptr<RateLimiter> parent,
                Clock clock = &RateLimiter::now);

    RateLimiter(const RateLimiter&) = delete;
    RateLimiter& operator=(const RateLimiter&) = delete;
    RateLimiter(RateLimiter&&) = delete;
    RateLimiter& operator=(RateLimiter&&) = delete;
    ~RateLimiter() = default;

    // True only when this bucket and every parent are unlimited.
    [[nodiscard]] bool unlimited() const;
    [[nodiscard]] std::uint64_t rate() const;
    // Burst budget: clamp(rate / 10, 1 KiB, 1 MiB). One chunk may overshoot it into debt.
    [[nodiscard]] std::int64_t capacity() const;
    // Smallest capacity along the limited part of the chain, or 0 when effectively unlimited.
    // Used by the engine receive-buffer sizing so an unlimited child under a limited parent still
    // gets the parent's pace.
    [[nodiscard]] std::int64_t effective_capacity() const;

    // Changes the rate and therefore the capacity; thread-safe. The balance is clamped to the new
    // capacity. Switching from unlimited (or to unlimited) resets the bucket: a later switch back
    // to limited starts full.
    void set_rate(std::uint64_t bytes_per_second);

    // True when this bucket and its parent (if any) each had a positive balance or are unlimited;
    // the bytes are then subtracted from every limited bucket (possibly going negative). False
    // consumes nothing, so the caller can retry the same chunk later unchanged.
    bool try_consume(std::size_t bytes);

    // Time until both this bucket and its parent hold a positive balance again: the maximum of the
    // two waits (an unlimited bucket contributes 0). 0 when both are already positive, otherwise
    // ceil((-tokens + 1) / rate * 1000) ms, never below 1 ms.
    [[nodiscard]] std::chrono::milliseconds time_until_available();

private:
    void refill_locked(std::chrono::steady_clock::time_point now);
    [[nodiscard]] std::chrono::milliseconds wait_locked() const;

    mutable std::mutex mutex_;
    Clock clock_;
    std::chrono::steady_clock::time_point last_refill_;
    std::uint64_t rate_ = 0;
    std::int64_t capacity_ = 0;
    // Fractional tokens need a floating type: a 1 B/s bucket gains one token per second, and an
    // integer balance would either lose those fractions or round every sub-second refill to zero.
    double tokens_ = 0.0;
    std::shared_ptr<RateLimiter> parent_;
};

} // namespace flowget

#endif /* FLOWGET_RATE_LIMITER_H */
