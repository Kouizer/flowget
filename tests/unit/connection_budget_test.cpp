#include <flowget/connection_budget.h>

#include <chrono>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::ConnectionBudget;
using flowget::ConnectionBudgetSettings;

constexpr std::chrono::steady_clock::time_point kStart{std::chrono::seconds{1'000}};

// Injectable clock: the state machine never reads a real clock, so every test below is sleep-free.
struct Harness {
    std::chrono::steady_clock::time_point now = kStart;

    ConnectionBudget budget{8,
                            [this] { return now; },
                            ConnectionBudgetSettings{30s, 10s}};

    void advance(std::chrono::milliseconds delta) {
        now += delta;
    }
};

TEST(ConnectionBudget, StartsAtTheRequestedMaximumAndGatesOnActiveCount) {
    Harness harness;
    EXPECT_EQ(harness.budget.limit(), 8);
    EXPECT_TRUE(harness.budget.can_start(0));
    EXPECT_TRUE(harness.budget.can_start(7));
    EXPECT_FALSE(harness.budget.can_start(8));
}

TEST(ConnectionBudget, RequestedBelowOneIsClampedToOne) {
    ConnectionBudget budget{0};
    EXPECT_EQ(budget.limit(), 1);
    ConnectionBudget negative{-5};
    EXPECT_EQ(negative.limit(), 1);
}

TEST(ConnectionBudget, ThrottleHalvesTheTarget) {
    Harness harness;
    harness.budget.on_throttle(0ms);
    EXPECT_EQ(harness.budget.limit(), 4);
    harness.advance(30s);
    harness.budget.on_throttle(0ms);
    EXPECT_EQ(harness.budget.limit(), 2);
    harness.advance(30s);
    harness.budget.on_throttle(0ms);
    EXPECT_EQ(harness.budget.limit(), 1);
}

TEST(ConnectionBudget, ThrottleNeverGoesBelowOne) {
    Harness harness;
    for (int round = 0; round < 10; ++round) {
        harness.budget.on_throttle(0ms);
        harness.advance(30s);
    }
    EXPECT_EQ(harness.budget.limit(), 1);
    EXPECT_TRUE(harness.budget.can_start(0));
    EXPECT_FALSE(harness.budget.can_start(1));
}

TEST(ConnectionBudget, EightConcurrentThrottlesReduceOnce) {
    Harness harness;
    for (int worker = 0; worker < 8; ++worker) {
        harness.budget.on_throttle(0ms);
    }
    EXPECT_EQ(harness.budget.limit(), 4);
}

TEST(ConnectionBudget, CooldownUsesTheLargerOfRetryAfterAndTheFloor) {
    Harness harness;
    harness.budget.on_throttle(45s);
    harness.advance(30s);
    // Still inside the 45 s Retry-After window: the same server condition.
    harness.budget.on_throttle(0ms);
    EXPECT_EQ(harness.budget.limit(), 4);
    harness.advance(15s);
    harness.budget.on_throttle(0ms);
    EXPECT_EQ(harness.budget.limit(), 2);
}

TEST(ConnectionBudget, IncreasesAfterCooldownAndContinuousProgress) {
    Harness harness;
    harness.budget.on_throttle(0ms);
    EXPECT_EQ(harness.budget.limit(), 4);

    // Still inside the cooldown: progress does not raise the target.
    harness.advance(10s);
    harness.budget.on_progress();
    EXPECT_EQ(harness.budget.limit(), 4);

    // Cooldown just expired: the increase interval starts at the cooldown end.
    harness.advance(20s);
    harness.budget.on_progress();
    EXPECT_EQ(harness.budget.limit(), 4);

    harness.advance(10s);
    harness.budget.on_progress();
    EXPECT_EQ(harness.budget.limit(), 5);

    harness.advance(10s);
    harness.budget.on_progress();
    EXPECT_EQ(harness.budget.limit(), 6);
}

TEST(ConnectionBudget, ProgressDoesNotExceedTheRequestedMaximum) {
    Harness harness;
    harness.budget.on_throttle(0ms);
    EXPECT_EQ(harness.budget.limit(), 4);
    for (int round = 0; round < 10; ++round) {
        harness.advance(10s);
        harness.budget.on_progress();
    }
    EXPECT_EQ(harness.budget.limit(), 8);
}

TEST(ConnectionBudget, StalledProgressDoesNotIncreaseTheTarget) {
    Harness harness;
    harness.budget.on_throttle(0ms);
    harness.advance(30s);
    // No progress call for a long time: the first one after the gap does not raise the target,
    // because the increase interval starts at the cooldown end. The engine only calls on_progress
    // while bytes are actually arriving.
    harness.budget.on_progress();
    EXPECT_EQ(harness.budget.limit(), 4);
    harness.advance(10s);
    harness.budget.on_progress();
    EXPECT_EQ(harness.budget.limit(), 5);
}

} // namespace
