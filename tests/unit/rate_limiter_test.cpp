#include <flowget/rate_limiter.h>

#include "rate_limit_buffer.h"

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

} // namespace
