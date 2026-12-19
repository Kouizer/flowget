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

std::int64_t capacity_for(std::uint64_t rate) {
    return std::clamp<std::int64_t>(
        static_cast<std::int64_t>(rate / 10U), kMinCapacity, kMaxCapacity);
}

} // namespace

RateLimiter::RateLimiter(std::uint64_t bytes_per_second, Clock clock)
    : RateLimiter(bytes_per_second, nullptr, std::move(clock)) {}

RateLimiter::RateLimiter(std::uint64_t bytes_per_second,
                         std::shared_ptr<RateLimiter> parent,
                         Clock clock)
    : clock_(std::move(clock)), last_refill_(clock_()), rate_(std::min(bytes_per_second, kMaxRate)),
      capacity_(capacity_for(rate_)), tokens_(static_cast<double>(capacity_)),
      parent_(std::move(parent)) {}

bool RateLimiter::unlimited() const {
    const RateLimiter* node = this;
    std::unique_lock<std::mutex> lock(node->mutex_);
    while (true) {
        if (node->rate_ != 0) {
            return false;
        }
        const RateLimiter* parent = node->parent_.get();
        if (parent == nullptr) {
            return true;
        }
        // Lock order child -> parent; release the child before moving up the chain.
        std::unique_lock<std::mutex> parent_lock(parent->mutex_);
        lock.unlock();
        node = parent;
        lock = std::move(parent_lock);
    }
}

std::uint64_t RateLimiter::rate() const {
    const std::lock_guard<std::mutex> guard(mutex_);
    return rate_;
}

std::int64_t RateLimiter::capacity() const {
    const std::lock_guard<std::mutex> guard(mutex_);
    return capacity_;
}

std::int64_t RateLimiter::effective_capacity() const {
    const RateLimiter* node = this;
    std::unique_lock<std::mutex> lock(node->mutex_);
    std::int64_t result = 0;
    while (true) {
        if (node->rate_ != 0) {
            result = result == 0 ? node->capacity_ : std::min(result, node->capacity_);
        }
        const RateLimiter* parent = node->parent_.get();
        if (parent == nullptr) {
            return result;
        }
        // Lock order child -> parent; release the child before moving up the chain.
        std::unique_lock<std::mutex> parent_lock(parent->mutex_);
        lock.unlock();
        node = parent;
        lock = std::move(parent_lock);
    }
}

void RateLimiter::set_rate(std::uint64_t bytes_per_second) {
    const std::lock_guard<std::mutex> guard(mutex_);
    // Account for the old rate up to now before the rate and capacity change.
    refill_locked(clock_());
    const bool was_unlimited = rate_ == 0;
    rate_ = std::min(bytes_per_second, kMaxRate);
    capacity_ = capacity_for(rate_);
    if (rate_ == 0) {
        // An unlimited bucket carries no meaningful balance; keep it full for a later switch back.
        tokens_ = static_cast<double>(capacity_);
        return;
    }
    if (was_unlimited) {
        tokens_ = static_cast<double>(capacity_);
        return;
    }
    tokens_ = std::min(tokens_, static_cast<double>(capacity_));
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
    if (parent_) {
        // Lock order child -> parent. Both balances are checked before either is charged, so a
        // refusal leaves both buckets untouched.
        const std::lock_guard<std::mutex> parent_guard(parent_->mutex_);
        parent_->refill_locked(parent_->clock_());
        const bool self_limited = rate_ != 0;
        const bool parent_limited = parent_->rate_ != 0;
        if (self_limited && !(tokens_ > 0.0)) {
            return false;
        }
        if (parent_limited && !(parent_->tokens_ > 0.0)) {
            return false;
        }
        if (self_limited) {
            tokens_ -= static_cast<double>(bytes);
        }
        if (parent_limited) {
            parent_->tokens_ -= static_cast<double>(bytes);
        }
        return true;
    }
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

std::chrono::milliseconds RateLimiter::wait_locked() const {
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

std::chrono::milliseconds RateLimiter::time_until_available() {
    const std::lock_guard<std::mutex> guard(mutex_);
    refill_locked(clock_());
    auto wait = wait_locked();
    if (parent_) {
        const std::lock_guard<std::mutex> parent_guard(parent_->mutex_);
        parent_->refill_locked(parent_->clock_());
        const auto parent_wait = parent_->wait_locked();
        if (parent_wait > wait) {
            wait = parent_wait;
        }
    }
    return wait;
}

} // namespace flowget
