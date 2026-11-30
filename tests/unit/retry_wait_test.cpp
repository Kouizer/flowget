// Unit tests for detail::wait_until, the cancellable retry wait (S6 plan §6). The wait primitive is
// tested directly because every engine path relies on it for the "Ctrl+C is seen quickly" promise.

#include "retry_wait.h"

#include <atomic>
#include <chrono>
#include <thread>

#include <gtest/gtest.h>

namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

constexpr auto kImmediateSlack = milliseconds{200};

TEST(RetryWait, PastDeadlineReturnsImmediately) {
    const auto start = steady_clock::now();
    EXPECT_TRUE(flowget::detail::wait_until(start - milliseconds{1}, nullptr));
    EXPECT_LT(steady_clock::now() - start, kImmediateSlack);
}

TEST(RetryWait, WaitsAtLeastUntilTheDeadline) {
    const auto start = steady_clock::now();
    const auto deadline = start + milliseconds{200};
    EXPECT_TRUE(flowget::detail::wait_until(deadline, nullptr));
    // Generous lower bound: the scheduler may overshoot, but the loop must never return early.
    EXPECT_GE(steady_clock::now() - start, milliseconds{190});
}

TEST(RetryWait, AlreadyCancelledReturnsWithoutWaiting) {
    std::atomic<bool> cancel{true};
    const auto start = steady_clock::now();
    EXPECT_FALSE(flowget::detail::wait_until(start + milliseconds{5'000}, &cancel));
    EXPECT_LT(steady_clock::now() - start, kImmediateSlack);
}

TEST(RetryWait, CancelDuringWaitIsObservedWithinOneSlice) {
    std::atomic<bool> cancel{false};
    steady_clock::time_point cancelled_at{};
    // Set the flag after 20 ms; the 5 s deadline proves the wait ended because of the cancel flag.
    std::thread canceller{[&cancel, &cancelled_at]() {
        std::this_thread::sleep_for(milliseconds{20});
        cancelled_at = steady_clock::now();
        cancel.store(true);
    }};
    const bool reached_deadline =
        flowget::detail::wait_until(steady_clock::now() + milliseconds{5'000}, &cancel);
    const auto observed_at = steady_clock::now();
    canceller.join();

    EXPECT_FALSE(reached_deadline);
    // One 50 ms slice plus scheduling slack; the plan promises <= 100 ms and <= 2 s end to end.
    EXPECT_LT(observed_at - cancelled_at, milliseconds{100});
}

} // namespace
