// Unit tests for the S8a argument parser. The parser was lifted out of run_get without changing a
// rule, so the behaviour pinned here is the pre-refactor behaviour, including the quirks: `--` is
// an unknown option and a flag can swallow the next flag as its value.

#include "get_args.h"

#include <initializer_list>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::cli::GetParseResult;
using flowget::cli::parse_get_args;

std::vector<std::string> get_argv(std::initializer_list<std::string> tail) {
    std::vector<std::string> args{"flowget-cli", "get"};
    args.insert(args.end(), tail.begin(), tail.end());
    return args;
}

TEST(GetArgs, ParsesEveryFlag) {
    const GetParseResult result = parse_get_args(get_argv({"https://example.test/f.bin",
                                                           "-o",
                                                           "out.bin",
                                                           "--connections",
                                                           "4",
                                                           "--no-resume",
                                                           "--no-dynamic-split",
                                                           "--rate-limit",
                                                           "2M",
                                                           "--user-agent",
                                                           "FlowGet-test/1",
                                                           "--header",
                                                           "X-One: 1",
                                                           "--header",
                                                           "X-Two:2",
                                                           "--sha256",
                                                           "BA7816BF8F01CFEA414140DE5DAE2223B00361"
                                                           "A396177A9CB410FF61F20015AD"}));

    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.url, "https://example.test/f.bin");
    EXPECT_EQ(result.args.options.output_path, "out.bin");
    EXPECT_EQ(result.args.options.connections, 4);
    EXPECT_FALSE(result.args.options.resume);
    EXPECT_FALSE(result.args.options.dynamic_split);
    EXPECT_EQ(result.args.options.user_agent, "FlowGet-test/1");
    ASSERT_NE(result.args.options.rate_limiter, nullptr);
    EXPECT_EQ(result.args.options.rate_limiter->rate(), 2U * 1024U * 1024U);
    ASSERT_EQ(result.args.options.headers.size(), 2U);
    EXPECT_EQ(result.args.options.headers.at("X-One"), "1");
    EXPECT_EQ(result.args.options.headers.at("X-Two"), "2");
    // The parser normalises the digest once; core never sees an uppercase form.
    EXPECT_EQ(result.args.options.expected_sha256,
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(GetArgs, DefaultsMatchDownloadOptions) {
    const GetParseResult result =
        parse_get_args(get_argv({"https://example.test/f.bin", "-o", "x"}));

    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.connections, 8);
    EXPECT_TRUE(result.args.options.resume);
    EXPECT_TRUE(result.args.options.dynamic_split);
    EXPECT_EQ(result.args.options.user_agent, "FlowGet/0.1.0");
    EXPECT_EQ(result.args.options.rate_limiter, nullptr);
    EXPECT_TRUE(result.args.options.headers.empty());
}

TEST(GetArgs, AcceptsTheLongOutputAlias) {
    const GetParseResult result =
        parse_get_args(get_argv({"https://example.test/f.bin", "--output", "long.bin"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.output_path, "long.bin");
}

TEST(GetArgs, LastOccurrenceWins) {
    const GetParseResult result = parse_get_args(get_argv({"https://example.test/a",
                                                           "-o",
                                                           "first.bin",
                                                           "-o",
                                                           "second.bin",
                                                           "--connections",
                                                           "2",
                                                           "--connections",
                                                           "16",
                                                           "--user-agent",
                                                           "old",
                                                           "--user-agent",
                                                           "new",
                                                           "--header",
                                                           "X-A: old",
                                                           "--header",
                                                           "X-A: new",
                                                           "--rate-limit",
                                                           "0",
                                                           "--rate-limit",
                                                           "1M"}));

    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.output_path, "second.bin");
    EXPECT_EQ(result.args.options.connections, 16);
    EXPECT_EQ(result.args.options.user_agent, "new");
    EXPECT_EQ(result.args.options.headers.at("X-A"), "new");
    ASSERT_NE(result.args.options.rate_limiter, nullptr);
    EXPECT_EQ(result.args.options.rate_limiter->rate(), 1024U * 1024U);
}

TEST(GetArgs, ZeroRateLimitMeansUnlimited) {
    const GetParseResult result =
        parse_get_args(get_argv({"https://example.test/f.bin", "-o", "x", "--rate-limit", "0"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.rate_limiter, nullptr);
}

TEST(GetArgs, UnknownOptionFailsWithoutUsage) {
    const GetParseResult result = parse_get_args(get_argv({"url", "-o", "x", "--bogus"}));
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.show_usage);
    EXPECT_EQ(result.error, "unknown option --bogus");
}

TEST(GetArgs, DoubleDashIsUnknown) {
    const GetParseResult result = parse_get_args(get_argv({"url", "-o", "x", "--"}));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "unknown option --");
}

TEST(GetArgs, MissingValueIsReportedForEveryValueFlag) {
    for (const std::string& flag : {"-o",
                                    "--output",
                                    "--connections",
                                    "--rate-limit",
                                    "--user-agent",
                                    "--header",
                                    "--sha256"}) {
        const GetParseResult result = parse_get_args(get_argv({"url", flag}));
        EXPECT_FALSE(result.ok) << flag;
        EXPECT_EQ(result.error, "missing value after " + flag) << flag;
        EXPECT_FALSE(result.show_usage) << flag;
    }
}

TEST(GetArgs, RejectsOutOfRangeConnections) {
    for (const std::string& value : {"0", "65", "-1", "abc", "4x", ""}) {
        const GetParseResult result =
            parse_get_args(get_argv({"url", "-o", "x", "--connections", value}));
        EXPECT_FALSE(result.ok) << value;
        EXPECT_EQ(result.error, "--connections expects an integer between 1 and 64") << value;
    }
}

TEST(GetArgs, RejectsInvalidRateLimit) {
    const GetParseResult result =
        parse_get_args(get_argv({"url", "-o", "x", "--rate-limit", "12Z"}));
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("--rate-limit expects bytes per second"), std::string::npos);
}

TEST(GetArgs, RejectsHeaderWithoutColon) {
    const GetParseResult result =
        parse_get_args(get_argv({"url", "-o", "x", "--header", "no-colon"}));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "--header expects \"Name: value\"");
}

TEST(GetArgs, RequiresUrlAndOutputAndPrintsUsage) {
    const GetParseResult no_url = parse_get_args(get_argv({"-o", "x"}));
    EXPECT_FALSE(no_url.ok);
    EXPECT_EQ(no_url.error, "get requires a URL and -o <file>");
    EXPECT_TRUE(no_url.show_usage);

    const GetParseResult no_output = parse_get_args(get_argv({"https://example.test/a"}));
    EXPECT_FALSE(no_output.ok);
    EXPECT_EQ(no_output.error, "get requires a URL and -o <file>");
    EXPECT_TRUE(no_output.show_usage);
}

TEST(GetArgs, RejectsASecondUrl) {
    const GetParseResult result =
        parse_get_args(get_argv({"https://example.test/a", "https://example.test/b"}));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "only one URL is accepted per invocation");
}

TEST(GetArgs, AFlagCanSwallowTheNextFlagAsItsValue) {
    // Pre-refactor quirk: -o takes the next token even when it starts with '-'. Pinned so the
    // refactor cannot silently change the user-visible behaviour.
    const GetParseResult result = parse_get_args(get_argv({"url", "-o", "--connections"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.output_path, "--connections");
}

TEST(GetArgs, HelpAfterTheOutputFlagIsStillAValue) {
    const GetParseResult result = parse_get_args(get_argv({"url", "-o", "--help"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_FALSE(result.help);
    EXPECT_EQ(result.args.options.output_path, "--help");
}

} // namespace
