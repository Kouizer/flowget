#include <flowget/rate_limiter.h>

#include "rate_limit_buffer.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::RateLimiter;

constexpr std::chrono::steady_clock::time_point kStart{std::chrono::seconds{1'000}};

// Deterministic clock: every rate assertion below runs without sleeping. The limiter is
// non-copyable/non-movable, so the harness hands out a unique_ptr.
struct Harness {
    std::chrono::steady_clock::time_point now = kStart;

    void advance(std::chrono::milliseconds delta) {
        now += delta;
    }

    std::unique_ptr<RateLimiter> make(std::uint64_t rate) {
        return std::make_unique<RateLimiter>(rate, [this] { return now; });
    }

    std::shared_ptr<RateLimiter> make_shared(std::uint64_t rate) {
        return std::make_shared<RateLimiter>(rate, [this] { return now; });
    }

    std::shared_ptr<RateLimiter> make_child(std::uint64_t rate,
                                            std::shared_ptr<RateLimiter> parent) {
        return std::make_shared<RateLimiter>(rate, std::move(parent), [this] { return now; });
    }
};

TEST(RateLimiter, ZeroRateIsUnlimited) {
    Harness harness;
    const auto limiter = harness.make(0);
    EXPECT_TRUE(limiter->unlimited());
    EXPECT_EQ(limiter->rate(), 0U);
    // Even a single enormous "chunk" passes and the wait is zero: an unlimited object never blocks.
    EXPECT_TRUE(limiter->try_consume(std::size_t{1} << 40));
    EXPECT_TRUE(limiter->try_consume(std::size_t{1} << 40));
    EXPECT_EQ(limiter->time_until_available(), 0ms);
}

TEST(RateLimiter, HugeRateIsClampedSoTheArithmeticCannotOverflow) {
    Harness harness;
    const auto limiter = harness.make(std::numeric_limits<std::uint64_t>::max());
    EXPECT_FALSE(limiter->unlimited());
    EXPECT_EQ(limiter->rate(), std::uint64_t{1} << 40);
    // A clock jumping forward by half a day must not produce an absurd or negative token count.
    harness.advance(12h);
    EXPECT_TRUE(limiter->try_consume(std::size_t{1} << 19));
    EXPECT_EQ(limiter->time_until_available(), 0ms);
}

TEST(RateLimiter, CapacityIsClampedBetweenOneKiBAndOneMiB) {
    Harness harness;
    const auto slow = harness.make(1024);
    EXPECT_EQ(slow->capacity(), 1024); // rate / 10 is below the floor
    const auto fast = harness.make(std::uint64_t{100} * 1024 * 1024);
    EXPECT_EQ(fast->capacity(), 1024 * 1024); // rate / 10 is above the ceiling
}

TEST(RateLimiter, ReceiveBufferOnlyShrinksBelowTheDefault) {
    Harness harness;
    const auto fast = harness.make(std::uint64_t{100} * 1024 * 1024); // capacity is 1 MiB
    ASSERT_EQ(fast->capacity(), 1024 * 1024);
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*fast), flowget::detail::kReceiveBufferSize);

    const auto medium = harness.make(240 * 1024); // capacity is 24 KiB
    ASSERT_EQ(medium->capacity(), 24 * 1024);
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*medium), std::size_t{24} * 1024);

    const auto slow = harness.make(1024); // capacity is the 1 KiB floor
    ASSERT_EQ(slow->capacity(), 1024);
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*slow), std::size_t{1024});

    const auto unlimited = harness.make(0);
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*unlimited), std::size_t{0});
}

TEST(RateLimiter, OneSecondOfWaitingRefillsExactlyTheRate) {
    Harness harness;
    // 100 KiB/s: capacity = 10 KiB, so exactly one second of refill fills the bucket again.
    const auto limiter = harness.make(100 * 1024);
    ASSERT_EQ(limiter->capacity(), 10 * 1024);
    ASSERT_TRUE(limiter->try_consume(10 * 1024));
    EXPECT_FALSE(limiter->try_consume(1));
    harness.advance(1s);
    EXPECT_TRUE(limiter->try_consume(10 * 1024));
    EXPECT_FALSE(limiter->try_consume(1));
}

TEST(RateLimiter, BurstEqualsTheCapacity) {
    Harness harness;
    const auto limiter = harness.make(1024 * 1024);
    const auto capacity = static_cast<std::size_t>(limiter->capacity());
    EXPECT_TRUE(limiter->try_consume(capacity));
    EXPECT_FALSE(limiter->try_consume(1));
    EXPECT_EQ(limiter->time_until_available(), 1ms);
}

TEST(RateLimiter, AChunkLargerThanTheBucketIsAcceptedAsDebt) {
    Harness harness;
    // 1 KiB/s, capacity 1 KiB. A 4 KiB chunk must pass instead of deadlocking.
    const auto limiter = harness.make(1024);
    ASSERT_EQ(limiter->capacity(), 1024);
    ASSERT_TRUE(limiter->try_consume(4096));
    // Balance is -3072 tokens; 3073 tokens are needed, i.e. 3000.98 ms → 3001 ms.
    EXPECT_EQ(limiter->time_until_available(), 3001ms);
    // Still in debt: the failed attempt must consume nothing (a second call returns the same wait).
    EXPECT_FALSE(limiter->try_consume(1));
    EXPECT_EQ(limiter->time_until_available(), 3001ms);
    harness.advance(3000ms);
    EXPECT_FALSE(limiter->try_consume(1)); // exactly zero tokens
    harness.advance(1ms);
    EXPECT_TRUE(limiter->try_consume(1));
}

TEST(RateLimiter, WaitIsZeroWhileTheBucketHasTokens) {
    Harness harness;
    const auto limiter = harness.make(1024 * 1024);
    EXPECT_EQ(limiter->time_until_available(), 0ms);
    ASSERT_TRUE(limiter->try_consume(1));
    EXPECT_EQ(limiter->time_until_available(), 0ms);
}

TEST(RateLimiter, RefillNeverExceedsTheCapacity) {
    Harness harness;
    const auto limiter = harness.make(1024 * 1024);
    harness.advance(1h);
    const auto capacity = static_cast<std::size_t>(limiter->capacity());
    EXPECT_TRUE(limiter->try_consume(capacity));
    EXPECT_FALSE(limiter->try_consume(1));
}

TEST(RateLimiter, OneBytePerSecondStillMakesProgress) {
    Harness harness;
    const auto limiter = harness.make(1);
    const auto capacity = static_cast<std::size_t>(limiter->capacity());
    ASSERT_TRUE(limiter->try_consume(capacity));
    EXPECT_EQ(limiter->time_until_available(), 1000ms);
    harness.advance(1000ms);
    EXPECT_TRUE(limiter->try_consume(1));
}

TEST(RateLimiter, AClockGoingBackwardsDoesNotDrainTheBucket) {
    Harness harness;
    const auto limiter = harness.make(1024);
    const auto capacity = static_cast<std::size_t>(limiter->capacity());
    ASSERT_TRUE(limiter->try_consume(capacity));
    harness.advance(-5s);
    EXPECT_FALSE(limiter->try_consume(1));
    harness.advance(5s);
    harness.advance(1s);
    EXPECT_TRUE(limiter->try_consume(1024));
}

// TSan exercises this: eight engine threads sharing one limiter. A chunk of one byte can overshoot
// the balance by at most one token, so the number of accepted bytes stays under
// capacity + rate * elapsed (plus a token of slack per thread).
TEST(RateLimiter, ConcurrentConsumersNeverExceedTheRefillBudget) {
    constexpr std::uint64_t kRate = 1024 * 1024;
    constexpr int kThreads = 8;
    constexpr int kIterations = 50'000;
    RateLimiter limiter{kRate};
    std::atomic<bool> start{false};
    std::atomic<std::uint64_t> accepted{0};

    const auto started_at = std::chrono::steady_clock::now();
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int worker = 0; worker < kThreads; ++worker) {
        workers.emplace_back([&limiter, &start, &accepted] {
            while (!start.load(std::memory_order_acquire)) {
            }
            std::uint64_t local = 0;
            for (int iteration = 0; iteration < kIterations; ++iteration) {
                if (limiter.try_consume(1)) {
                    ++local;
                }
            }
            accepted.fetch_add(local, std::memory_order_relaxed);
        });
    }
    start.store(true, std::memory_order_release);
    for (std::thread& worker : workers) {
        worker.join();
    }
    const auto elapsed = std::chrono::steady_clock::now() - started_at;

    const double seconds = std::chrono::duration<double>(elapsed).count();
    const auto refilled = static_cast<std::uint64_t>(static_cast<double>(kRate) * seconds);
    const auto budget = static_cast<std::uint64_t>(limiter.capacity()) + refilled +
                        static_cast<std::uint64_t>(kThreads);
    EXPECT_GT(accepted.load(), 0U);
    EXPECT_LE(accepted.load(), budget);
}

TEST(RateLimiter, ChildAndParentBothLoseTheConsumedBytes) {
    {
        Harness harness;
        // Slow child, fast parent: after 100 ms the parent is ready again but the child is in
        // debt from the second 1 KiB chunk, so the next byte must be refused.
        auto parent = harness.make_shared(10 * 1024);
        auto child = harness.make_child(1024, parent);
        ASSERT_TRUE(child->try_consume(1024)); // child 0, parent 0
        harness.advance(100ms);                // child +102.4, parent +1024
        ASSERT_TRUE(child->try_consume(1024)); // child -921.6, parent 0
        harness.advance(1ms);                  // child -920.6, parent +10.24
        EXPECT_FALSE(child->try_consume(1));
    }
    {
        Harness harness;
        // Fast child, slow parent: mirror case, the parent's debt is what refuses the byte.
        auto parent = harness.make_shared(1024);
        auto child = harness.make_child(10 * 1024, parent);
        ASSERT_TRUE(child->try_consume(1024)); // child 0, parent 0
        harness.advance(100ms);                // child +1024, parent +102.4
        ASSERT_TRUE(child->try_consume(1024)); // child 0, parent -921.6
        harness.advance(1ms);                  // child +10.24, parent -920.6
        EXPECT_FALSE(child->try_consume(1));
    }
}

TEST(RateLimiter, AnEmptyBucketConsumesNeitherSide) {
    {
        Harness harness;
        auto parent = harness.make_shared(10 * 1024);
        auto child = harness.make_child(1024, parent);
        ASSERT_TRUE(child->try_consume(4096)); // both at -3072
        harness.advance(310ms);                // child -2754.56, parent +102.4
        const auto before = child->time_until_available();
        EXPECT_GT(before, 1000ms);
        EXPECT_FALSE(child->try_consume(1024 * 1024)); // huge; must not deduct the parent
        EXPECT_EQ(child->time_until_available(), before);
        harness.advance(before);
        EXPECT_TRUE(child->try_consume(1)); // the parent was not drained by the failed attempt
    }
    {
        Harness harness;
        auto parent = harness.make_shared(1024);
        auto child = harness.make_child(10 * 1024, parent);
        ASSERT_TRUE(child->try_consume(4096)); // both at -3072
        harness.advance(310ms);                // child +102.4, parent -2754.56
        const auto before = child->time_until_available();
        EXPECT_GT(before, 1000ms);
        EXPECT_FALSE(child->try_consume(1024 * 1024)); // huge; must not deduct the child
        EXPECT_EQ(child->time_until_available(), before);
        harness.advance(before);
        EXPECT_TRUE(child->try_consume(1)); // the child was not drained by the failed attempt
    }
}

TEST(RateLimiter, UnlimitedChildStillObeysALimitedParent) {
    Harness harness;
    auto parent = harness.make_shared(100 * 1024); // capacity 10 KiB
    auto child = harness.make_child(0, parent);
    EXPECT_FALSE(child->unlimited());
    EXPECT_EQ(child->rate(), 0U);
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*child), std::size_t{10} * 1024);
    ASSERT_EQ(parent->capacity(), 10 * 1024);
    EXPECT_TRUE(child->try_consume(10 * 1024));
    EXPECT_FALSE(child->try_consume(1));
    EXPECT_GT(child->time_until_available(), 0ms);
    harness.advance(1s);
    EXPECT_TRUE(child->try_consume(10 * 1024));
    // Making the parent unlimited lifts the child as well; giving it a rate binds again.
    parent->set_rate(0);
    EXPECT_TRUE(child->unlimited());
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*child), std::size_t{0});
    EXPECT_TRUE(child->try_consume(100 * 1024));
    parent->set_rate(100 * 1024);
    EXPECT_FALSE(child->unlimited());
    EXPECT_TRUE(child->try_consume(10 * 1024)); // fresh bucket after unlimited -> limited
    EXPECT_FALSE(child->try_consume(1));
}

TEST(RateLimiter, LimitedChildWithAnUnlimitedParentIsBoundByItsOwnBucket) {
    Harness harness;
    auto parent = harness.make_shared(0);
    auto child = harness.make_child(100 * 1024, parent);
    EXPECT_TRUE(parent->unlimited());
    EXPECT_FALSE(child->unlimited());
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*child), std::size_t{10} * 1024);
    EXPECT_TRUE(child->try_consume(10 * 1024));
    EXPECT_FALSE(child->try_consume(1));
    EXPECT_GT(child->time_until_available(), 0ms);
    harness.advance(1s);
    EXPECT_TRUE(child->try_consume(10 * 1024));
}

TEST(RateLimiter, ChildOfAnUnlimitedParentIsUnlimitedOnlyWhenItselfIsToo) {
    Harness harness;
    auto parent = harness.make_shared(0);
    auto child = harness.make_child(0, parent);
    EXPECT_TRUE(child->unlimited());
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*child), std::size_t{0});
    EXPECT_TRUE(child->try_consume(std::size_t{1} << 40));
    EXPECT_EQ(child->time_until_available(), 0ms);
}

TEST(RateLimiter, ReceiveBufferUsesTheTightestLimitedBucket) {
    Harness harness;
    auto parent = harness.make_shared(240 * 1024);       // capacity 24 KiB
    auto child = harness.make_child(100 * 1024, parent); // capacity 10 KiB
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*child), std::size_t{10} * 1024);
    auto fast_child = harness.make_child(100 * 1024 * 1024, parent); // parent (24 KiB) binds
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*fast_child), std::size_t{24} * 1024);
    auto slow_child = harness.make_child(1024, harness.make_shared(0));
    EXPECT_EQ(flowget::detail::limited_receive_buffer(*slow_child), std::size_t{1024});
}

TEST(RateLimiter, WaitIsTheMaximumOfChildAndParent) {
    {
        Harness harness;
        auto parent = harness.make_shared(10 * 1024);  // wait 101 ms after the 2048 debt
        auto child = harness.make_child(1024, parent); // wait 1001 ms
        ASSERT_TRUE(child->try_consume(2048));
        EXPECT_EQ(child->time_until_available(), 1001ms);
    }
    {
        Harness harness;
        auto parent = harness.make_shared(1024);            // parent wait 1001 ms
        auto child = harness.make_child(10 * 1024, parent); // child wait 101 ms
        ASSERT_TRUE(child->try_consume(2048));
        EXPECT_EQ(child->time_until_available(), 1001ms);
        harness.advance(1001ms);
        EXPECT_TRUE(child->try_consume(1));
    }
    {
        Harness harness;
        auto parent = harness.make_shared(1024);
        auto child = harness.make_child(0, parent);
        ASSERT_TRUE(child->try_consume(2048));
        EXPECT_EQ(child->time_until_available(), 1001ms);
    }
    {
        Harness harness;
        auto parent = harness.make_shared(0);
        auto child = harness.make_child(1024, parent);
        ASSERT_TRUE(child->try_consume(2048));
        EXPECT_EQ(child->time_until_available(), 1001ms);
    }
}

TEST(RateLimiter, SetRateChangesTheRateAndTheCapacity) {
    Harness harness;
    auto limiter = harness.make(100 * 1024); // capacity 10 KiB
    ASSERT_EQ(limiter->capacity(), 10 * 1024);
    ASSERT_TRUE(limiter->try_consume(40 * 1024)); // 30 KiB debt
    // At 100 KiB/s: ceil(30721 / 102400 * 1000) = 301 ms.
    EXPECT_EQ(limiter->time_until_available(), 301ms);
    limiter->set_rate(200 * 1024);
    EXPECT_EQ(limiter->rate(), 200U * 1024U);
    EXPECT_EQ(limiter->capacity(), 20 * 1024);
    // At 200 KiB/s the same debt clears in ceil(30721 / 204800 * 1000) = 151 ms.
    EXPECT_EQ(limiter->time_until_available(), 151ms);
    limiter->set_rate(1024);
    EXPECT_EQ(limiter->rate(), 1024U);
    EXPECT_EQ(limiter->capacity(), 1024);
    limiter->set_rate(std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(limiter->rate(), std::uint64_t{1} << 40);
}

TEST(RateLimiter, SetRateClampsTheBalanceToTheNewCapacity) {
    Harness harness;
    auto limiter = harness.make(1000 * 1024); // capacity 100 KiB
    ASSERT_EQ(limiter->capacity(), 100 * 1024);
    ASSERT_TRUE(limiter->try_consume(10 * 1024)); // 90 KiB left
    limiter->set_rate(100 * 1024);                // capacity 10 KiB; balance clamped to 10 KiB
    ASSERT_EQ(limiter->capacity(), 10 * 1024);
    EXPECT_TRUE(limiter->try_consume(10 * 1024));
    EXPECT_FALSE(limiter->try_consume(1)); // nothing above the new capacity survived
}

TEST(RateLimiter, SetRateSwitchesBetweenUnlimitedAndLimited) {
    Harness harness;
    auto limiter = harness.make(0);
    EXPECT_TRUE(limiter->unlimited());
    EXPECT_TRUE(limiter->try_consume(std::size_t{1} << 30));
    limiter->set_rate(100 * 1024);
    EXPECT_FALSE(limiter->unlimited());
    EXPECT_EQ(limiter->rate(), 100U * 1024U);
    ASSERT_EQ(limiter->capacity(), 10 * 1024);
    // Unlimited -> limited starts from a full bucket, not from the huge chunks consumed before.
    EXPECT_TRUE(limiter->try_consume(10 * 1024));
    EXPECT_FALSE(limiter->try_consume(1));
    limiter->set_rate(0);
    EXPECT_TRUE(limiter->unlimited());
    EXPECT_EQ(limiter->rate(), 0U);
    EXPECT_EQ(limiter->time_until_available(), 0ms);
    EXPECT_TRUE(limiter->try_consume(10 * 1024 * 1024));
    limiter->set_rate(1024);
    EXPECT_FALSE(limiter->unlimited());
    EXPECT_EQ(limiter->capacity(), 1024);
    EXPECT_TRUE(limiter->try_consume(1024));
    EXPECT_FALSE(limiter->try_consume(1));
}

// TSan exercises this: four engine-like threads consume from four children that share one global
// parent. The structural bound is the parent's own bucket budget (capacity + rate * elapsed) with
// a 5% clock/measurement margin; children are ten times faster so only the parent can bind.
// Each attempt consumes a 1 KiB chunk instead of one byte: the bound is expressed in bytes, and
// under TSan's per-call instrumentation a 1-byte spin loop could not drain half the capacity in
// the fixed 200 ms window on a busy host (S9d gate flake).
TEST(RateLimiter, FourChildrenShareOneParentBudget) {
    constexpr std::uint64_t kParentRate = 1024 * 1024; // 1 MiB/s
    constexpr auto kRunFor = 200ms;
    constexpr std::uint64_t kChunk = 1024;
    auto parent = std::make_shared<RateLimiter>(kParentRate);
    std::array<std::shared_ptr<RateLimiter>, 4> children;
    for (auto& child : children) {
        child = std::make_shared<RateLimiter>(16 * 1024 * 1024, parent);
    }
    std::atomic<bool> start{false};
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> accepted{0};
    std::vector<std::thread> workers;
    workers.reserve(children.size());
    for (const auto& child : children) {
        workers.emplace_back([child, &start, &stop, &accepted] {
            while (!start.load(std::memory_order_acquire)) {
            }
            std::uint64_t local = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                if (child->try_consume(kChunk)) {
                    local += kChunk;
                }
            }
            accepted.fetch_add(local, std::memory_order_relaxed);
        });
    }
    // Concurrent locked reads: TSan sees every getter path next to the writers.
    std::thread observer([&parent, &stop] {
        while (!stop.load(std::memory_order_relaxed)) {
            (void)parent->rate();
            (void)parent->capacity();
            (void)parent->unlimited();
        }
    });
    const auto started_at = std::chrono::steady_clock::now();
    start.store(true, std::memory_order_release);
    std::this_thread::sleep_for(kRunFor);
    stop.store(true, std::memory_order_relaxed);
    for (std::thread& worker : workers) {
        worker.join();
    }
    observer.join();
    const auto elapsed = std::chrono::steady_clock::now() - started_at;

    const double seconds = std::chrono::duration<double>(elapsed).count();
    const auto budget =
        static_cast<std::uint64_t>(static_cast<double>(parent->capacity()) +
                                   static_cast<double>(kParentRate) * seconds * 1.05);
    EXPECT_GE(accepted.load(), static_cast<std::uint64_t>(parent->capacity()) / 2);
    EXPECT_LE(accepted.load(), budget);
}

} // namespace
