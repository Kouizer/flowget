#include "rate_limit_arg.h"

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::cli::parse_rate_limit;

struct ValidCase {
    std::string_view text;
    std::uint64_t expected;
};

TEST(RateLimitArg, ParsesDecimalBytesAndOneKiloSuffix) {
    const std::vector<ValidCase> cases = {
        {"0", 0},
        {"1", 1},
        {"007", 7},
        {"512K", 512ULL * 1024ULL},
        {"2M", 2ULL * 1024ULL * 1024ULL},
        {"1G", 1024ULL * 1024ULL * 1024ULL},
        // The suffix is case-insensitive.
        {"512k", 512ULL * 1024ULL},
        {"2m", 2ULL * 1024ULL * 1024ULL},
        {"1g", 1024ULL * 1024ULL * 1024ULL},
        // Zero with a suffix is still "unlimited".
        {"0K", 0},
        {"0M", 0},
        {"0G", 0},
    };

    for (const ValidCase& test_case : cases) {
        std::uint64_t parsed = 42;
        EXPECT_TRUE(parse_rate_limit(test_case.text, parsed)) << test_case.text;
        EXPECT_EQ(parsed, test_case.expected) << test_case.text;
    }
}

TEST(RateLimitArg, AcceptsTheLargestValueThatFitsAfterTheMultiplier) {
    const auto max = std::numeric_limits<std::uint64_t>::max();

    struct Boundary {
        std::uint64_t multiplier;
        std::string_view suffix;
    };

    const Boundary boundaries[] = {
        {1024ULL, "K"}, {1024ULL * 1024ULL, "M"}, {1024ULL * 1024ULL * 1024ULL, "G"}};

    for (const Boundary& boundary : boundaries) {
        const std::uint64_t limit = max / boundary.multiplier;
        const std::string accepted = std::to_string(limit) + std::string{boundary.suffix};
        std::uint64_t parsed = 0;
        EXPECT_TRUE(parse_rate_limit(accepted, parsed)) << accepted;
        EXPECT_EQ(parsed, limit * boundary.multiplier) << accepted;

        // One more overflows the multiplication and must be rejected.
        const std::string rejected = std::to_string(limit + 1) + std::string{boundary.suffix};
        std::uint64_t untouched = 7;
        EXPECT_FALSE(parse_rate_limit(rejected, untouched)) << rejected;
        EXPECT_EQ(untouched, 7U) << rejected;
    }
}

TEST(RateLimitArg, RejectsOverflowingPlainNumbers) {
    std::uint64_t parsed = 11;
    EXPECT_FALSE(parse_rate_limit("18446744073709551616", parsed));
    EXPECT_EQ(parsed, 11U);
}

TEST(RateLimitArg, RejectsEverythingElseAndLeavesTheOutputUnchanged) {
    const std::vector<std::string_view> rejected = {
        "",      // empty
        "K",     // suffix only
        "M",     //
        "-1",    // sign
        "+5",    //
        "1.5M",  // decimal
        " 1",    // leading space
        "1 ",    // trailing space
        "1 K",   // inner space
        "1KB",   // second suffix
        "1MM",   //
        "1T",    // unsupported suffix
        "abc",   // letters
        "12x",   // trailing garbage
        "0x10",  // hex prefix
        "1G ",   // suffix followed by space
        "1_000", // digit separator
        "--1",   //
    };

    for (const std::string_view text : rejected) {
        std::uint64_t parsed = 12345;
        EXPECT_FALSE(parse_rate_limit(text, parsed)) << "'" << text << "'";
        EXPECT_EQ(parsed, 12345U) << "'" << text << "'";
    }
}

} // namespace
