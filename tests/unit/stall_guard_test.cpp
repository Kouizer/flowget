#include "stall_guard.h"

#include <chrono>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::detail::StallGuard;

constexpr std::chrono::steady_clock::time_point kStart{std::chrono::seconds{1'000}};

struct Harness {
    std::chrono::steady_clock::time_point now = kStart;
    StallGuard guard{1000ms, [this] { return now; }};

    void advance(std::chrono::milliseconds delta) {
        now += delta;
    }
};

TEST(StallGuard, AFreshGuardIsNotExpired) {
    Harness harness;
    EXPECT_FALSE(harness.guard.expired());
}

TEST(StallGuard, ExpiresOnlyAfterTheTimeoutHasPassed) {
    Harness harness;
    harness.advance(1000ms);
    EXPECT_FALSE(harness.guard.expired()); // exactly at the boundary is not late yet
    harness.advance(1ms);
    EXPECT_TRUE(harness.guard.expired());
}

TEST(StallGuard, ActivityPushesTheDeadline) {
    Harness harness;
    harness.advance(900ms);
    harness.guard.note_activity();
    harness.advance(900ms);
    EXPECT_FALSE(harness.guard.expired());
    harness.advance(200ms);
    EXPECT_TRUE(harness.guard.expired());
}

TEST(StallGuard, APauseCountsAsActivity) {
    Harness harness;
    harness.advance(900ms);
    harness.guard.note_paused();
    harness.advance(900ms);
    EXPECT_FALSE(harness.guard.expired());
}

TEST(StallGuard, ANonPositiveTimeoutNeverExpires) {
    Harness harness;
    StallGuard disabled{0ms, [&harness] { return harness.now; }};
    harness.advance(24h);
    EXPECT_FALSE(disabled.expired());
}

TEST(StallGuard, AClockGoingBackwardsIsNotAStall) {
    Harness harness;
    harness.advance(-5s);
    EXPECT_FALSE(harness.guard.expired());
}

} // namespace
