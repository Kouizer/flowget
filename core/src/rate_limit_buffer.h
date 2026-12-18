#ifndef FLOWGET_RATE_LIMIT_BUFFER_H
#define FLOWGET_RATE_LIMIT_BUFFER_H

#include <flowget/rate_limiter.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace flowget::detail {

// 256 KiB receive buffer: one libcurl read covers a full 256 KiB segment minimum, so a 64 MiB/s
// download does not pay for four thousand 16 KiB callbacks per second. Larger buffers would raise
// per-connection memory without changing throughput (the write syscall budget stays the same).
constexpr std::size_t kReceiveBufferSize = std::size_t{256} * 1024;

// Receive buffer for a rate-limited body. One bucket's worth is the most a callback may queue: a
// transfer that reads more than the bucket holds would pause with seconds of debt left to pay.
// The default size stays the ceiling so a fast bucket pays exactly the same callback count as an
// unlimited transfer; a slow bucket shrinks the buffer to the tightest limited capacity in the
// limiter chain (including a parent when the child itself is unlimited; RateLimiter floors it at
// 1 KiB). Returns 0 for an effectively unlimited limiter, which `HttpRequest` reads as "use the
// default".
[[nodiscard]] inline std::size_t limited_receive_buffer(const RateLimiter& limiter) noexcept {
    if (limiter.unlimited()) {
        return 0;
    }
    const auto capacity = std::max<std::int64_t>(limiter.effective_capacity(), 1024);
    return std::min(kReceiveBufferSize, static_cast<std::size_t>(capacity));
}

} // namespace flowget::detail

#endif /* FLOWGET_RATE_LIMIT_BUFFER_H */
