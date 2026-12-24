// `get --help` / `probe --help` coverage. The flag table in help_text.h is the single source for
// the rendered text; these tests also feed every listed spelling back into the parser, so a flag
// added to (or removed from) the parser without updating the help fails here.

#include "get_args.h"
#include "help_text.h"
#include "probe_args.h"

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::vector<std::string> get_argv(std::initializer_list<std::string> tail) {
    std::vector<std::string> args{"flowget-cli", "get"};
    args.insert(args.end(), tail.begin(), tail.end());
    return args;
}

std::vector<std::string> probe_argv(std::initializer_list<std::string> tail) {
    std::vector<std::string> args{"flowget-cli", "probe"};
    args.insert(args.end(), tail.begin(), tail.end());
    return args;
}

// "-o, --output <file>" -> "-o"; "--header \"Name: v\"" -> "--header".
std::string first_spelling(std::string_view spelling) {
    std::string token{spelling.substr(0, spelling.find(' '))};
    if (!token.empty() && token.back() == ',') {
        token.pop_back();
    }
    return token;
}

bool is_help_flag(const std::string& flag) {
    return flag == "-h" || flag == "--help";
}

} // namespace

TEST(SubcommandHelp, GetHelpNeedsNoUrl) {
    for (const std::string& flag : {"--help", "-h"}) {
        const flowget::cli::GetParseResult result = flowget::cli::parse_get_args(get_argv({flag}));
        EXPECT_TRUE(result.ok) << flag;
        EXPECT_TRUE(result.help) << flag;
    }
}

TEST(SubcommandHelp, ProbeHelpNeedsNoUrl) {
    for (const std::string& flag : {"--help", "-h"}) {
        const flowget::cli::ProbeParseResult result =
            flowget::cli::parse_probe_args(probe_argv({flag}));
        EXPECT_TRUE(result.ok) << flag;
        EXPECT_TRUE(result.help) << flag;
    }
}

TEST(SubcommandHelp, GetHelpTextIsComplete) {
    const std::string text = flowget::cli::get_help_text("flowget-cli");

    EXPECT_NE(text.find("Usage: flowget-cli get <url> -o <file> [options]"), std::string::npos);
    for (const flowget::cli::FlagHelp& flag : flowget::cli::kGetFlags) {
        EXPECT_NE(text.find(flag.spelling), std::string::npos) << flag.spelling;
    }
    EXPECT_NE(text.find("--no-dynamic-split"), std::string::npos);
    EXPECT_NE(text.find("debugging/A-B only"), std::string::npos);
    EXPECT_NE(text.find("Exit codes:"), std::string::npos);
    EXPECT_NE(text.find("130"), std::string::npos);
    EXPECT_NE(text.find("https://example.org/file.iso"), std::string::npos);
    // S8c: the hash gate is documented, including its exit code.
    EXPECT_NE(text.find("--sha256"), std::string::npos);
    EXPECT_NE(text.find("  3    "), std::string::npos);
    EXPECT_NE(text.find("checksum mismatch"), std::string::npos);
}

TEST(SubcommandHelp, ProbeHelpTextIsComplete) {
    const std::string text = flowget::cli::probe_help_text("flowget-cli");

    EXPECT_NE(text.find("Usage: flowget-cli probe <url> [options]"), std::string::npos);
    for (const flowget::cli::FlagHelp& flag : flowget::cli::kProbeFlags) {
        EXPECT_NE(text.find(flag.spelling), std::string::npos) << flag.spelling;
    }
    EXPECT_NE(text.find("Exit codes:"), std::string::npos);
    EXPECT_NE(text.find("https://example.org/file.iso"), std::string::npos);
    // `probe` has no hash flag; the exit-code 3 line stays get-only.
    EXPECT_EQ(text.find("  3    "), std::string::npos);
    EXPECT_EQ(text.find("--sha256"), std::string::npos);
}

TEST(SubcommandHelp, GetHelpTableMatchesTheParser) {
    for (const flowget::cli::FlagHelp& help : flowget::cli::kGetFlags) {
        const std::string flag = first_spelling(help.spelling);
        const flowget::cli::GetParseResult result =
            flowget::cli::parse_get_args(get_argv({"https://example.test/a", "-o", "x", flag}));
        if (is_help_flag(flag)) {
            EXPECT_TRUE(result.help) << flag;
        } else {
            ASSERT_TRUE(result.ok || result.error.rfind("unknown option", 0) != 0)
                << flag << " is documented but the parser does not know it";
        }
    }
}

TEST(SubcommandHelp, ProbeHelpTableMatchesTheParser) {
    for (const flowget::cli::FlagHelp& help : flowget::cli::kProbeFlags) {
        const std::string flag = first_spelling(help.spelling);
        const flowget::cli::ProbeParseResult result =
            flowget::cli::parse_probe_args(probe_argv({"https://example.test/a", flag}));
        if (is_help_flag(flag)) {
            EXPECT_TRUE(result.help) << flag;
        } else {
            ASSERT_TRUE(result.ok || result.error.rfind("unknown option", 0) != 0)
                << flag << " is documented but the parser does not know it";
        }
    }
}

// S8d: every spelling the parsers accept must appear in the matching help text. The parse table is
// the authoritative list, so a flag can no longer be added to the parser without documenting it.
TEST(SubcommandHelp, QueueRunHelpIsCompleteAndListed) {
    const std::string help = flowget::cli::queue_run_help_text("flowget-cli");
    EXPECT_NE(help.find("Usage: flowget-cli queue run [--db <path>] [--max-concurrent N] "
                        "[--keep-running] [--no-progress]"),
              std::string::npos)
        << help;
    for (const flowget::cli::FlagHelp& flag : flowget::cli::kQueueRunFlags) {
        EXPECT_NE(help.find(flag.spelling), std::string::npos) << flag.spelling;
    }
    EXPECT_NE(help.find("--max-concurrent"), std::string::npos);
    EXPECT_NE(help.find("1-64"), std::string::npos);

    const std::string queue = flowget::cli::queue_help_text("flowget-cli");
    EXPECT_NE(queue.find("  run "), std::string::npos) << queue;
}

TEST(SubcommandHelp, HelpListsEveryFlag) {
    const std::string get_text = flowget::cli::get_help_text("flowget-cli");
    for (const flowget::cli::GetFlagName& flag : flowget::cli::kGetFlagNames) {
        EXPECT_NE(get_text.find(flag.spelling), std::string::npos)
            << "get help is missing " << flag.spelling;
    }
    EXPECT_NE(get_text.find("http_proxy"), std::string::npos) << "proxy environment note missing";

    const std::string probe_text = flowget::cli::probe_help_text("flowget-cli");
    for (const flowget::cli::ProbeFlagName& flag : flowget::cli::kProbeFlagNames) {
        EXPECT_NE(probe_text.find(flag.spelling), std::string::npos)
            << "probe help is missing " << flag.spelling;
    }
}
