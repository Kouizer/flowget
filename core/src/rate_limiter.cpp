#include <flowget/rate_limiter.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace flowget {
namespace {

// The largest supported rate (1 TiB/s). Refilling at this speed for a day is still far below the
// int64 range, so neither the token count nor the wait can overflow.
constexpr std::uint64_t kMaxRate = std::uint64_t{1} << 40;
constexpr std::int64_t kMinCapacity = 1024;
constexpr std::int64_t kMaxCapacity = std::int64_t{1024} * 1024;

} // namespace

RateLimiter::RateLimiter(std::uint64_t bytes_per_second, Clock clock)
    : clock_(std::move(clock)), last_refill_(clock_()), rate_(std::min(bytes_per_second, kMaxRate)),
      capacity_(std::clamp<std::int64_t>(
          static_cast<std::int64_t>(rate_ / 10U), kMinCapacity, kMaxCapacity)),
      tokens_(static_cast<double>(capacity_)) {}

bool RateLimiter::unlimited() const {
    return rate_ == 0;
}

std::uint64_t RateLimiter::rate() const {
    return rate_;
}

std::int64_t RateLimiter::capacity() const {
    return capacity_;
}

void RateLimiter::refill_locked(std::chrono::steady_clock::time_point now) {
    // A clock that goes backwards (a fake clock in a test, a platform clock adjustment) must not
    // drain the bucket; treat it as no elapsed time.
    const auto elapsed =
        now > last_refill_ ? now - last_refill_ : std::chrono::steady_clock::duration::zero();
    last_refill_ = now;
    if (rate_ == 0) {
        return;
    }
    const double seconds = std::chrono::duration<double>(elapsed).count();
    const double refilled = tokens_ + (seconds * static_cast<double>(rate_));
    // std::min also caps the balance when a fake clock jumps forward by hours.
    tokens_ = std::min(refilled, static_cast<double>(capacity_));
}

bool RateLimiter::try_consume(std::size_t bytes) {
    const std::lock_guard<std::mutex> guard(mutex_);
    refill_locked(clock_());
    if (rate_ == 0) {
        return true;
    }
    // Strictly positive, not `tokens >= bytes`: see the debt rule in the header.
    if (!(tokens_ > 0.0)) {
        return false;
    }
    tokens_ -= static_cast<double>(bytes);
    return true;
}

std::chrono::milliseconds RateLimiter::time_until_available() {
    const std::lock_guard<std::mutex> guard(mutex_);
    refill_locked(clock_());
    if (rate_ == 0 || tokens_ > 0.0) {
        return std::chrono::milliseconds{0};
    }
    // ms = ceil((-tokens + 1) / rate * 1000); the +1 token guarantees the next try_consume() sees a
    // positive balance, and at least one millisecond keeps the engine from spinning.
    const double needed = -tokens_ + 1.0;
    const double milliseconds = (needed / static_cast<double>(rate_)) * 1000.0;
    const double rounded = std::ceil(milliseconds);
    constexpr auto kMaxMillis =
        static_cast<double>(std::numeric_limits<std::chrono::milliseconds::rep>::max());
    const auto clamped = static_cast<std::int64_t>(std::min(rounded, kMaxMillis));
    return std::chrono::milliseconds{std::max<std::int64_t>(clamped, 1)};
}

} // namespace flowget
