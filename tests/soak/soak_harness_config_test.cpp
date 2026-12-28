#include "soak/soak_harness_config.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace flowget::soak {
namespace {

std::vector<std::string> base_args() {
    return {
        "--db", "queue.db", "--out", "out", "--server", "http://127.0.0.1:1234", "--jobs", "10"};
}

TEST(SoakHarnessConfig, ParsesEventBasedRunWithDefaults) {
    HarnessOptions options;
    std::string error;
    ASSERT_TRUE(parse_harness_options(base_args(), options, error)) << error;
    EXPECT_EQ(options.db_path, "queue.db");
    EXPECT_EQ(options.out_dir, std::filesystem::path("out"));
    EXPECT_EQ(options.server_url, "http://127.0.0.1:1234");
    EXPECT_TRUE(options.has_jobs);
    EXPECT_FALSE(options.has_duration);
    EXPECT_EQ(options.jobs, 10U);
    EXPECT_EQ(options.seed, 1U);
    EXPECT_EQ(options.phase, SoakPhase::steady);
    EXPECT_DOUBLE_EQ(options.sample_sec, 30.0);
    EXPECT_DOUBLE_EQ(options.drain_every_min, 20.0);
    EXPECT_EQ(options.max_concurrent, 4);
    EXPECT_DOUBLE_EQ(options.jobs_per_min, 0.0);
    EXPECT_EQ(options.size_min_bytes, 4096U);
    EXPECT_EQ(options.size_max_bytes, 32ULL * 1024ULL * 1024ULL);
    EXPECT_EQ(options.inject_leak_kib_per_job, 0);
    EXPECT_EQ(options.inject_corrupt_every, 0U);
}

TEST(SoakHarnessConfig, ParsesDurationChaosAndInjectionOptions) {
    const std::vector<std::string> args = {
        "--db",
        "queue.db",
        "--out",
        "run_out",
        "--server",
        "http://127.0.0.1:9",
        "--seed",
        "42",
        "--phase",
        "chaos",
        "--duration-min",
        "0.25",
        "--sample-sec",
        "5",
        "--drain-every-min",
        "2",
        "--max-concurrent",
        "8",
        "--jobs-per-min",
        "30",
        "--inject-leak-kib-per-job",
        "64",
        "--inject-corrupt-every",
        "50",
        "--size-min-kib",
        "8",
        "--size-max-kib",
        "1024",
    };
    HarnessOptions options;
    std::string error;
    ASSERT_TRUE(parse_harness_options(args, options, error)) << error;
    EXPECT_TRUE(options.has_duration);
    EXPECT_DOUBLE_EQ(options.duration_min, 0.25);
    EXPECT_FALSE(options.has_jobs);
    EXPECT_EQ(options.seed, 42U);
    EXPECT_EQ(options.phase, SoakPhase::chaos);
    EXPECT_DOUBLE_EQ(options.sample_sec, 5.0);
    EXPECT_DOUBLE_EQ(options.drain_every_min, 2.0);
    EXPECT_EQ(options.max_concurrent, 8);
    EXPECT_DOUBLE_EQ(options.jobs_per_min, 30.0);
    EXPECT_EQ(options.inject_leak_kib_per_job, 64);
    EXPECT_EQ(options.inject_corrupt_every, 50U);
    EXPECT_EQ(options.size_min_bytes, 8U * 1024U);
    EXPECT_EQ(options.size_max_bytes, 1024U * 1024U);
    EXPECT_STREQ(soak_phase_name(options.phase), "chaos");
}

TEST(SoakHarnessConfig, RejectsInvalidCombinations) {
    struct Case {
        std::vector<std::string> args;
    };

    std::vector<std::vector<std::string>> bad;
    {
        auto args = base_args();
        args.push_back("--duration-min");
        args.push_back("1");
        bad.push_back(args); // both termination modes
    }
    {
        auto args = base_args();
        args[5] = "0";
        bad.push_back(args); // jobs=0
    }
    {
        auto args = base_args();
        args.push_back("--duration-min");
        args.push_back("-1");
        bad.push_back(args);
    }
    {
        auto args = base_args();
        args.push_back("--phase");
        args.push_back("bogus");
        bad.push_back(args);
    }
    {
        auto args = base_args();
        args.push_back("--max-concurrent");
        args.push_back("65");
        bad.push_back(args);
    }
    {
        auto args = base_args();
        args.push_back("--jobs-per-min");
        args.push_back("0");
        bad.push_back(args);
    }
    {
        auto args = base_args();
        args.push_back("--size-min-kib");
        args.push_back("64");
        args.push_back("--size-max-kib");
        args.push_back("32");
        bad.push_back(args);
    }
    {
        auto args = base_args();
        args.push_back("--unknown");
        bad.push_back(args);
    }
    {
        auto args = base_args();
        args[4] = "ftp://example";
        bad.push_back(args);
    }
    {
        bad.push_back({"--jobs", "5"}); // missing required paths/server
    }
    for (const auto& args : bad) {
        HarnessOptions options;
        std::string error;
        EXPECT_FALSE(parse_harness_options(args, options, error));
        EXPECT_FALSE(error.empty());
    }
}

TEST(SoakHarnessConfig, SizeDistributionIsLogUniformAndBounded) {
    HarnessOptions options;
    options.size_min_bytes = 4096;
    options.size_max_bytes = 32ULL * 1024ULL * 1024ULL;
    std::mt19937_64 rng(1234567);
    double log_sum = 0.0;
    std::uint64_t min_seen = UINT64_MAX;
    std::uint64_t max_seen = 0;
    constexpr int kCount = 4000;
    for (int index = 0; index < kCount; ++index) {
        const std::uint64_t size = choose_soak_size(options, rng);
        EXPECT_GE(size, options.size_min_bytes);
        EXPECT_LE(size, options.size_max_bytes);
        min_seen = std::min(min_seen, size);
        max_seen = std::max(max_seen, size);
        log_sum += std::log(static_cast<double>(size));
    }
    EXPECT_LT(min_seen, 20ULL * 1024ULL);
    EXPECT_GT(max_seen, 20ULL * 1024ULL * 1024ULL);
    const double geometric_mean = std::exp(log_sum / kCount);
    const double expected_geometric_mean = std::sqrt(static_cast<double>(options.size_min_bytes) *
                                                     static_cast<double>(options.size_max_bytes));
    EXPECT_NEAR(geometric_mean / expected_geometric_mean, 1.0, 0.10);
}

TEST(SoakHarnessConfig, BehaviorDistributionMatchesTargetMix) {
    std::mt19937_64 rng(98765);
    int ok = 0;
    int flaky = 0;
    int notfound = 0;
    constexpr int kCount = 10000;
    for (int index = 0; index < kCount; ++index) {
        switch (choose_soak_behavior(rng)) {
        case SoakBehavior::ok:
            ++ok;
            break;
        case SoakBehavior::flaky:
            ++flaky;
            break;
        case SoakBehavior::notfound:
            ++notfound;
            break;
        }
    }
    EXPECT_NEAR(static_cast<double>(ok) / kCount, 0.90, 0.03);
    EXPECT_NEAR(static_cast<double>(flaky) / kCount, 0.07, 0.025);
    EXPECT_NEAR(static_cast<double>(notfound) / kCount, 0.03, 0.02);
    EXPECT_GT(ok, flaky);
    EXPECT_GT(flaky, notfound);
}

} // namespace
} // namespace flowget::soak
