// Unit tests for the probe argument parser lifted out of run_probe in S8a. The rules are pinned
// against the pre-refactor behaviour, including the `--` quirk.

#include "probe_args.h"

#include <initializer_list>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::cli::parse_probe_args;
using flowget::cli::ProbeParseResult;

std::vector<std::string> probe_argv(std::initializer_list<std::string> tail) {
    std::vector<std::string> args{"flowget-cli", "probe"};
    args.insert(args.end(), tail.begin(), tail.end());
    return args;
}

TEST(ProbeArgs, ParsesEveryFlag) {
    const ProbeParseResult result = parse_probe_args(
        probe_argv({"https://example.test/f.bin", "--user-agent", "probe/1", "--header", "A: b"}));

    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.url, "https://example.test/f.bin");
    EXPECT_EQ(result.args.options.user_agent, "probe/1");
    ASSERT_EQ(result.args.options.headers.size(), 1U);
    EXPECT_EQ(result.args.options.headers.at("A"), "b");
}

TEST(ProbeArgs, DefaultsMatchProbeOptions) {
    const ProbeParseResult result = parse_probe_args(probe_argv({"https://example.test/f.bin"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.user_agent, "FlowGet/0.1.0");
    EXPECT_TRUE(result.args.options.headers.empty());
}

TEST(ProbeArgs, LastOccurrenceWins) {
    const ProbeParseResult result =
        parse_probe_args(probe_argv({"url", "--user-agent", "old", "--user-agent", "new"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.user_agent, "new");
}

TEST(ProbeArgs, UnknownOptionFails) {
    const ProbeParseResult result = parse_probe_args(probe_argv({"url", "--bogus"}));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "unknown option --bogus");
}

TEST(ProbeArgs, DoubleDashIsUnknown) {
    const ProbeParseResult result = parse_probe_args(probe_argv({"url", "--"}));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "unknown option --");
}

TEST(ProbeArgs, MissingValueIsReported) {
    for (const std::string& flag : {"--user-agent", "--header"}) {
        const ProbeParseResult result = parse_probe_args(probe_argv({"url", flag}));
        EXPECT_FALSE(result.ok) << flag;
        EXPECT_EQ(result.error, "missing value after " + flag) << flag;
    }
}

TEST(ProbeArgs, RejectsHeaderWithoutColon) {
    const ProbeParseResult result = parse_probe_args(probe_argv({"url", "--header", ": value"}));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "--header expects \"Name: value\"");
}

TEST(ProbeArgs, RequiresUrlAndPrintsUsage) {
    const ProbeParseResult result = parse_probe_args(probe_argv({}));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "probe requires a URL");
    EXPECT_TRUE(result.show_usage);
}

TEST(ProbeArgs, RejectsASecondUrl) {
    const ProbeParseResult result = parse_probe_args(probe_argv({"a", "b"}));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "only one URL is accepted per invocation");
}

TEST(ProbeArgs, AFlagCanSwallowTheNextFlagAsItsValue) {
    const ProbeParseResult result =
        parse_probe_args(probe_argv({"url", "--user-agent", "--header"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.user_agent, "--header");
}

TEST(ProbeArgs, AcceptsNetworkFlagsButRejectsDownloadOnlyFlags) {
    const ProbeParseResult accepted = parse_probe_args(probe_argv({"https://example.test/f.bin",
                                                                   "--referer",
                                                                   "https://ref.example/",
                                                                   "--cookie",
                                                                   "a=b",
                                                                   "--proxy",
                                                                   "http://127.0.0.1:8080",
                                                                   "--verbose"}));
    ASSERT_TRUE(accepted.ok) << accepted.error;
    EXPECT_EQ(accepted.args.options.headers.at("Referer"), "https://ref.example/");
    EXPECT_EQ(accepted.args.options.headers.at("Cookie"), "a=b");
    ASSERT_TRUE(accepted.args.options.proxy.has_value());
    EXPECT_EQ(*accepted.args.options.proxy, "http://127.0.0.1:8080");
    EXPECT_TRUE(accepted.args.verbose);

    for (const std::string& flag : {"--rate-limit", "--sha256", "--no-dynamic-split"}) {
        const ProbeParseResult result =
            parse_probe_args(probe_argv({"https://example.test/a", flag}));
        EXPECT_FALSE(result.ok) << flag;
        EXPECT_EQ(result.error, "unknown option " + flag) << flag;
    }
}

TEST(ProbeArgs, MissingValueForEveryNetworkFlag) {
    for (const std::string& flag : {"--referer", "--cookie", "--proxy"}) {
        const ProbeParseResult result = parse_probe_args(probe_argv({"url", flag}));
        EXPECT_FALSE(result.ok) << flag;
        EXPECT_EQ(result.error, "missing value after " + flag) << flag;
    }
}

} // namespace
