#include <flowget/dynamic_splitter.h>

#include <chrono>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

using flowget::DynamicSplitter;
using flowget::split_point;
using flowget::SplitCandidate;
using flowget::SplitterSettings;

constexpr std::int64_t kMiB = 1024 * 1024;
constexpr std::chrono::steady_clock::time_point kStart{std::chrono::seconds{1'000}};

// Tuned down to seconds so the tests can feed real progress samples without sleeping; the byte
// arithmetic stays exact because a sample covers exactly one second.
SplitterSettings tuned() {
    SplitterSettings settings;
    settings.sample_interval = 1s;
    settings.min_eta = 2s;
    settings.cooldown = 1s;
    settings.max_new_tasks = 8;
    settings.min_segment_size = kMiB;
    return settings;
}

// The clock is a fake; production never sleeps in these tests. Progress samples are fed manually so
// the EWMA and every decision boundary are deterministic.
struct Harness {
    std::chrono::steady_clock::time_point now = kStart;
    SplitterSettings settings;
    DynamicSplitter splitter;

    explicit Harness(SplitterSettings configured = tuned())
        : settings(std::move(configured)), splitter(settings, [this] { return now; }) {}

    void advance(std::chrono::milliseconds delta) {
        now += delta;
    }

    // Starts `id` at `position` and feeds `samples` progress samples, each one sample interval
    // apart and each advancing `bytes_per_sample` bytes. Returns the position after the last
    // sample.
    std::int64_t
    feed(std::size_t id, std::int64_t position, std::int64_t bytes_per_sample, int samples = 3) {
        splitter.on_started(id, position);
        std::int64_t current = position;
        for (int sample = 0; sample < samples; ++sample) {
            advance(settings.sample_interval);
            current += bytes_per_sample;
            splitter.on_progress(id, current);
        }
        return current;
    }
};

TEST(DynamicSplitter, SplitPointKeepsBothHalvesAtTheMinimum) {
    EXPECT_EQ(split_point(5 * kMiB, 7 * kMiB, kMiB), 6 * kMiB);
    // One byte short of two minimum-sized halves: no split.
    EXPECT_FALSE(split_point(5 * kMiB, 7 * kMiB - 1, kMiB).has_value());
    EXPECT_FALSE(split_point(10, 10, 1).has_value());
    EXPECT_FALSE(split_point(10, 5, 1).has_value());
    // A non-positive minimum would allow unbounded splitting; reject it.
    EXPECT_FALSE(split_point(0, 100, 0).has_value());
    EXPECT_FALSE(split_point(0, 100, -5).has_value());
}

TEST(DynamicSplitter, SplitPointHandlesTheInt64Extremes) {
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();

    // Remaining = 2^64 - 1, which does not fit int64; the uint64 difference keeps it exact.
    const auto middle = split_point(kMin, kMax, 1);
    ASSERT_TRUE(middle.has_value());
    EXPECT_EQ(*middle, -1);

    EXPECT_EQ(split_point(kMin, kMin + 2 * kMiB, kMiB), kMin + kMiB);
    EXPECT_FALSE(split_point(kMin, kMin + 2 * kMiB - 1, kMiB).has_value());
    EXPECT_EQ(split_point(kMax - 2 * kMiB, kMax, kMiB), kMax - kMiB);
    EXPECT_FALSE(split_point(kMax - 2 * kMiB + 1, kMax, kMiB).has_value());
    EXPECT_EQ(split_point(kMax - 10, kMax, 1), kMax - 5);
}

TEST(DynamicSplitter, NoDecisionWithoutAnIdleSlot) {
    Harness harness;
    const std::int64_t position = harness.feed(1, 0, 10 * kMiB);
    const SplitCandidate candidate{1, position, position + 100 * kMiB};

    EXPECT_FALSE(harness.splitter.consider({candidate}, false).has_value());
    EXPECT_TRUE(harness.splitter.consider({candidate}, true).has_value());
}

TEST(DynamicSplitter, NoDecisionBeforeWarmup) {
    Harness harness;
    const std::int64_t position = harness.feed(1, 0, 10 * kMiB, 2);
    const SplitCandidate candidate{1, position, position + 100 * kMiB};

    EXPECT_FALSE(harness.splitter.speed(1).has_value());
    EXPECT_FALSE(harness.splitter.consider({candidate}, true).has_value());

    harness.advance(harness.settings.sample_interval);
    harness.splitter.on_progress(1, position + 10 * kMiB);
    ASSERT_TRUE(harness.splitter.speed(1).has_value());
    const SplitCandidate warmed{1, position + 10 * kMiB, position + 110 * kMiB};
    EXPECT_TRUE(harness.splitter.consider({warmed}, true).has_value());
}

TEST(DynamicSplitter, PicksTheSlowestCandidate) {
    Harness harness;
    const std::int64_t fast = harness.feed(1, 0, 10 * kMiB);
    const std::int64_t slow = harness.feed(2, 0, 1 * kMiB);
    const std::int64_t medium = harness.feed(3, 0, 5 * kMiB);

    const std::vector<SplitCandidate> active = {
        {1, fast, fast + 100 * kMiB},
        {2, slow, slow + 100 * kMiB},
        {3, medium, medium + 100 * kMiB},
    };
    const auto decision = harness.splitter.consider(active, true);
    ASSERT_TRUE(decision.has_value());
    EXPECT_EQ(decision->donor, 2U);
    EXPECT_EQ(decision->split_at, slow + 50 * kMiB);
}

TEST(DynamicSplitter, DonorIsChosenByEtaNotRemainingBytes) {
    Harness harness;
    // Large but fast: 200 MiB at 20 MiB/s -> 10 s.
    const std::int64_t fast = harness.feed(1, 0, 20 * kMiB);
    // Small but very slow: 20 MiB at 1 MiB/s -> 20 s.
    const std::int64_t slow = harness.feed(2, 0, 1 * kMiB);

    const std::vector<SplitCandidate> active = {
        {1, fast, fast + 200 * kMiB},
        {2, slow, slow + 20 * kMiB},
    };
    const auto decision = harness.splitter.consider(active, true);
    ASSERT_TRUE(decision.has_value());
    EXPECT_EQ(decision->donor, 2U);
    EXPECT_EQ(decision->split_at, slow + 10 * kMiB);
}

TEST(DynamicSplitter, SplitNeedsAtLeastTwoMinimumSegments) {
    Harness harness;
    const std::int64_t position = harness.feed(1, 0, 0);

    const SplitCandidate justShort{1, position, position + 2 * kMiB - 1};
    EXPECT_FALSE(harness.splitter.consider({justShort}, true).has_value());

    const SplitCandidate exact{1, position, position + 2 * kMiB};
    const auto decision = harness.splitter.consider({exact}, true);
    ASSERT_TRUE(decision.has_value());
    EXPECT_EQ(decision->split_at, position + kMiB);
}

TEST(DynamicSplitter, SplitRequiresTheMinimumEta) {
    // alpha 1.0 makes the estimate exactly the sampled rate, so the boundary test is deterministic.
    SplitterSettings settings = tuned();
    settings.ewma_alpha = 1.0;

    {
        Harness harness(settings);
        const std::int64_t position = harness.feed(1, 0, 5 * kMiB);
        const SplitCandidate candidate{1, position, position + 10 * kMiB}; // 2 s exactly
        EXPECT_TRUE(harness.splitter.consider({candidate}, true).has_value());
    }
    {
        Harness harness(settings);
        const std::int64_t position = harness.feed(1, 0, 6 * kMiB);
        const SplitCandidate candidate{1, position, position + 10 * kMiB}; // ~1.67 s
        EXPECT_FALSE(harness.splitter.consider({candidate}, true).has_value());
    }
    {
        Harness harness(settings);
        const std::int64_t position = harness.feed(1, 0, 4 * kMiB);
        const SplitCandidate candidate{1, position, position + 10 * kMiB}; // 2.5 s
        EXPECT_TRUE(harness.splitter.consider({candidate}, true).has_value());
    }
}

TEST(DynamicSplitter, CooldownAndTaskQuotaAreEnforced) {
    SplitterSettings settings = tuned();
    settings.cooldown = 1s;
    settings.max_new_tasks = 2;
    Harness harness(settings);
    const std::int64_t position = harness.feed(1, 0, 10 * kMiB);
    const SplitCandidate candidate{1, position, position + 100 * kMiB};

    ASSERT_TRUE(harness.splitter.consider({candidate}, true).has_value());
    harness.splitter.on_split_applied();

    EXPECT_FALSE(harness.splitter.consider({candidate}, true).has_value())
        << "cooldown must block the next split";
    harness.advance(999ms);
    EXPECT_FALSE(harness.splitter.consider({candidate}, true).has_value());
    harness.advance(1ms);
    ASSERT_TRUE(harness.splitter.consider({candidate}, true).has_value());
    harness.splitter.on_split_applied();

    EXPECT_FALSE(harness.splitter.consider({candidate}, true).has_value());
    harness.advance(1s);
    EXPECT_FALSE(harness.splitter.consider({candidate}, true).has_value())
        << "the quota (two new tasks) must be exhausted";
}

TEST(DynamicSplitter, RejectedDecisionDoesNotSpendTheQuota) {
    SplitterSettings settings = tuned();
    settings.cooldown = 1s;
    settings.max_new_tasks = 1;
    Harness harness(settings);
    const std::int64_t position = harness.feed(1, 0, 10 * kMiB);
    const SplitCandidate candidate{1, position, position + 100 * kMiB};

    EXPECT_FALSE(harness.splitter.consider({candidate}, false).has_value());
    const auto first = harness.splitter.consider({candidate}, true);
    ASSERT_TRUE(first.has_value());
    // A second look without applying the decision must be identical: consider() is read-only.
    const auto second = harness.splitter.consider({candidate}, true);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->donor, first->donor);
    EXPECT_EQ(second->split_at, first->split_at);

    harness.splitter.on_split_applied();
    harness.advance(1s);
    EXPECT_FALSE(harness.splitter.consider({candidate}, true).has_value())
        << "only the applied split spends the single task";
}

TEST(DynamicSplitter, EwmaConvergesAfterAStepChange) {
    Harness harness;
    std::int64_t position = harness.feed(1, 0, 1 * kMiB);
    ASSERT_TRUE(harness.splitter.speed(1).has_value());
    EXPECT_NEAR(*harness.splitter.speed(1), static_cast<double>(kMiB), 1.0);

    for (int sample = 0; sample < 5; ++sample) {
        harness.advance(1s);
        position += 2 * kMiB;
        harness.splitter.on_progress(1, position);
    }
    const auto estimate = harness.splitter.speed(1);
    ASSERT_TRUE(estimate.has_value());
    // 2 - 0.7^5 = 1.832 MiB/s: the step is already more than 80 % complete after five samples.
    EXPECT_GE(*estimate, 1.8 * static_cast<double>(kMiB));
    EXPECT_LE(*estimate, 2.0 * static_cast<double>(kMiB));
}

TEST(DynamicSplitter, FinishedCandidateIsNoLongerADonor) {
    Harness harness;
    const std::int64_t first = harness.feed(1, 0, 1 * kMiB);
    const std::int64_t second = harness.feed(2, 0, 10 * kMiB);
    harness.splitter.on_finished(1);

    EXPECT_FALSE(harness.splitter.speed(1).has_value());
    const std::vector<SplitCandidate> active = {
        {1, first, first + 100 * kMiB},
        {2, second, second + 100 * kMiB},
    };
    const auto decision = harness.splitter.consider(active, true);
    ASSERT_TRUE(decision.has_value());
    EXPECT_EQ(decision->donor, 2U);
}

TEST(DynamicSplitter, RetryResetsTheEstimate) {
    Harness harness;
    const std::int64_t position = harness.feed(1, 0, 10 * kMiB);
    ASSERT_TRUE(harness.splitter.speed(1).has_value());

    // A durable-offset rewind (retry) invalidates the old connection's rate.
    harness.splitter.on_progress(1, position - 5 * kMiB);
    EXPECT_FALSE(harness.splitter.speed(1).has_value());
    const SplitCandidate candidate{1, position - 5 * kMiB, position + 100 * kMiB};
    EXPECT_FALSE(harness.splitter.consider({candidate}, true).has_value());

    // The explicit restart entry point has the same effect.
    harness.feed(1, 0, 10 * kMiB);
    ASSERT_TRUE(harness.splitter.speed(1).has_value());
    harness.splitter.on_started(1, 0);
    EXPECT_FALSE(harness.splitter.speed(1).has_value());
}

TEST(DynamicSplitter, ZeroSpeedCandidateWins) {
    Harness harness;
    const std::int64_t stalled = harness.feed(1, 0, 0);
    const std::int64_t moving = harness.feed(2, 0, 10 * kMiB);
    ASSERT_TRUE(harness.splitter.speed(1).has_value());
    EXPECT_DOUBLE_EQ(*harness.splitter.speed(1), 0.0);

    const std::vector<SplitCandidate> active = {
        {2, moving, moving + 100 * kMiB},
        {1, stalled, stalled + 10 * kMiB},
    };
    const auto decision = harness.splitter.consider(active, true);
    ASSERT_TRUE(decision.has_value());
    EXPECT_EQ(decision->donor, 1U);
    EXPECT_EQ(decision->split_at, stalled + 5 * kMiB);
}

TEST(DynamicSplitter, EqualEtaBreaksTheTieOnTheSmallerId) {
    Harness harness;
    const std::int64_t fifth = harness.feed(5, 0, 1 * kMiB);
    const std::int64_t second = harness.feed(2, 0, 1 * kMiB);
    ASSERT_EQ(fifth, second);

    // The larger id comes first in the vector: the tie must still go to the smaller id.
    const std::vector<SplitCandidate> active = {
        {5, fifth, fifth + 10 * kMiB},
        {2, second, second + 10 * kMiB},
    };
    const auto decision = harness.splitter.consider(active, true);
    ASSERT_TRUE(decision.has_value());
    EXPECT_EQ(decision->donor, 2U);
}

TEST(DynamicSplitter, NoCandidatesMeansNoDecision) {
    Harness harness;
    EXPECT_FALSE(harness.splitter.consider({}, true).has_value());
}

TEST(DynamicSplitter, RandomCandidatesYieldValidSplits) {
    SplitterSettings settings = tuned();
    settings.sample_interval = 1ms;
    settings.min_eta = 0ms;
    settings.cooldown = 0ms;
    settings.max_new_tasks = 1'000;
    settings.min_segment_size = 1024;
    Harness harness(settings);

    std::mt19937 rng{0xC0FFEEU};
    std::uniform_int_distribution<std::int64_t> start_dist(0, std::int64_t{1} << 40);
    std::uniform_int_distribution<std::int64_t> remaining_dist(2 * 1024, std::int64_t{1} << 32);
    std::uniform_int_distribution<int> count_dist(1, 6);

    for (int round = 0; round < 10'000; ++round) {
        const int count = count_dist(rng);
        std::vector<SplitCandidate> active;
        active.reserve(static_cast<std::size_t>(count));
        for (int index = 0; index < count; ++index) {
            const auto id = static_cast<std::size_t>(index);
            const std::int64_t start = start_dist(rng);
            const std::int64_t remaining = remaining_dist(rng);
            const std::int64_t end = start + remaining;
            const std::int64_t step = remaining / 4; // three samples stay below end

            harness.splitter.on_started(id, start);
            std::int64_t position = start;
            for (int sample = 0; sample < 3; ++sample) {
                harness.advance(settings.sample_interval);
                position += step;
                harness.splitter.on_progress(id, position);
            }
            active.push_back(SplitCandidate{id, position, end});
        }

        const auto decision = harness.splitter.consider(active, true);
        if (!decision.has_value()) {
            continue;
        }
        ASSERT_LT(decision->donor, active.size());
        const SplitCandidate& donor = active[decision->donor];
        EXPECT_EQ(donor.id, decision->donor);
        EXPECT_GT(decision->split_at, donor.position);
        EXPECT_LT(decision->split_at, donor.end);
        const auto first = static_cast<std::uint64_t>(decision->split_at) -
                           static_cast<std::uint64_t>(donor.position);
        const auto second =
            static_cast<std::uint64_t>(donor.end) - static_cast<std::uint64_t>(decision->split_at);
        EXPECT_GE(first, static_cast<std::uint64_t>(settings.min_segment_size));
        EXPECT_GE(second, static_cast<std::uint64_t>(settings.min_segment_size));
    }
}

TEST(DynamicSplitter, RandomSplitPointsStayInsideTheRange) {
    std::mt19937 rng{0xBADF00DU};
    std::uniform_int_distribution<std::int64_t> point_dist(
        std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max());
    std::uniform_int_distribution<std::int64_t> minimum_dist(1, std::int64_t{1} << 20);

    for (int round = 0; round < 10'000; ++round) {
        std::int64_t begin = point_dist(rng);
        std::int64_t end = point_dist(rng);
        if (begin > end) {
            std::swap(begin, end);
        }
        if (begin == end) {
            continue;
        }
        const std::int64_t minimum = minimum_dist(rng);
        const auto point = split_point(begin, end, minimum);
        if (!point.has_value()) {
            continue;
        }
        EXPECT_GT(*point, begin);
        EXPECT_LT(*point, end);
        const auto first = static_cast<std::uint64_t>(*point) - static_cast<std::uint64_t>(begin);
        const auto second = static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(*point);
        EXPECT_GE(first, static_cast<std::uint64_t>(minimum));
        EXPECT_GE(second, static_cast<std::uint64_t>(minimum));
    }
}

} // namespace
