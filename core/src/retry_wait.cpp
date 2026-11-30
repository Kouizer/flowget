#include "retry_wait.h"

#include "curl_common.h"

#include <algorithm>
#include <chrono>

#include <curl/curl.h>

namespace flowget::detail {
namespace {

// Upper bound for one poll slice: Ctrl+C is seen within this interval (plan §6 targets <= 2 s).
constexpr auto kMaxWaitSlice = std::chrono::milliseconds{50};
// A remaining time below 1 ms still polls for 1 ms, so the loop never spins on a zero timeout.
constexpr auto kMinWaitSlice = std::chrono::milliseconds{1};

int poll_slice_ms(std::chrono::milliseconds remaining) noexcept {
    const auto slice = std::clamp(remaining, kMinWaitSlice, kMaxWaitSlice);
    return static_cast<int>(slice.count());
}

} // namespace

bool wait_until(std::chrono::steady_clock::time_point deadline, const std::atomic<bool>* cancel) {
    ensure_global_init();
    // An easy handle-less multi has no file descriptor to offer, so curl_multi_poll waits for the
    // full timeout (libcurl document quoted in the plan). This is the cancellable wait primitive:
    // no thread and no sleep_for.
    const MultiHandle multi{curl_multi_init()};
    if (!multi) {
        // Allocation failure leaves nothing to poll on. Treat it as "deadline reached" so the
        // caller still makes progress; the next attempt is itself bounded and this state means the
        // process is already out of memory.
        return true;
    }
    for (;;) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return true;
        }
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        static_cast<void>(
            curl_multi_poll(multi.get(), nullptr, 0, poll_slice_ms(remaining), nullptr));
    }
}

} // namespace flowget::detail
