// S9f1 unit tests for the offline `queue` argument parser. Every usage error must be rejected with
// ok=false (the CLI maps that to exit code 2) before any lock or database work happens.

#include "get_args.h"
#include "queue_args.h"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadState;
using flowget::cli::parse_get_args;
using flowget::cli::parse_queue_args;
using flowget::cli::QueueArgs;
using flowget::cli::QueueCommand;
using flowget::cli::QueueParseResult;

std::vector<std::string> queue_argv(std::initializer_list<std::string> tail) {
    std::vector<std::string> args{"flowget-cli", "queue"};
    args.insert(args.end(), tail.begin(), tail.end());
    return args;
}

std::vector<std::string> get_argv(std::initializer_list<std::string> tail) {
    std::vector<std::string> args{"flowget-cli", "get"};
    args.insert(args.end(), tail.begin(), tail.end());
    return args;
}

std::string header_value(const flowget::JobOptions& options, std::string_view name) {
    for (const auto& [key, value] : options.headers) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

TEST(QueueArgs, AddParsesSharedOptionsAndDb) {
    const QueueParseResult result = parse_queue_args(
        queue_argv({"add",
                    "https://example.test/f.bin?x=1",
                    "-o",
                    "out.bin",
                    "--priority",
                    "5",
                    "--connections",
                    "4",
                    "--rate-limit",
                    "2M",
                    "--sha256",
                    "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD",
                    "-H",
                    "X-One: 1",
                    "--header",
                    "Authorization: Bearer token",
                    "--referer",
                    "https://ref.test/",
                    "--cookie",
                    "a=b",
                    "--user-agent",
                    "FlowGet-test/1",
                    "--proxy",
                    "http://127.0.0.1:8080",
                    "--db",
                    "queue.db"}));

    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_FALSE(result.help);
    const QueueArgs& args = result.args;
    EXPECT_EQ(args.command, QueueCommand::add);
    EXPECT_EQ(args.db_path, "queue.db");
    EXPECT_EQ(args.url, "https://example.test/f.bin?x=1");
    EXPECT_EQ(args.output_path, "out.bin");
    EXPECT_EQ(args.priority, 5);
    EXPECT_EQ(args.rate_limit_bps, 2U * 1024U * 1024U);
    EXPECT_EQ(args.job_options.connections, 4);
    EXPECT_EQ(args.job_options.user_agent, "FlowGet-test/1");
    ASSERT_TRUE(args.job_options.proxy.has_value());
    EXPECT_EQ(*args.job_options.proxy, "http://127.0.0.1:8080");
    EXPECT_EQ(args.job_options.expected_sha256,
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    ASSERT_EQ(args.job_options.headers.size(), 4U);
    EXPECT_EQ(header_value(args.job_options, "X-One"), "1");
    EXPECT_EQ(header_value(args.job_options, "Authorization"), "Bearer token");
    EXPECT_EQ(header_value(args.job_options, "Referer"), "https://ref.test/");
    EXPECT_EQ(header_value(args.job_options, "Cookie"), "a=b");
}

TEST(QueueArgs, AddLeavesUnspecifiedJobOptionsUnset) {
    const QueueParseResult result =
        parse_queue_args(queue_argv({"add", "https://example.test/f.bin", "-o", "out.bin"}));
    ASSERT_TRUE(result.ok) << result.error;
    const flowget::JobOptions& options = result.args.job_options;
    EXPECT_TRUE(options.user_agent.empty());
    EXPECT_FALSE(options.proxy.has_value());
    EXPECT_EQ(options.connections, 0);
    EXPECT_TRUE(options.expected_sha256.empty());
    EXPECT_TRUE(options.headers.empty());
    EXPECT_EQ(result.args.rate_limit_bps, 0U);
    EXPECT_EQ(result.args.priority, 0);
    EXPECT_TRUE(result.args.db_path.empty());
}

TEST(QueueArgs, AddAcceptsLongOutputAliasAndLastOccurrenceWins) {
    const QueueParseResult result = parse_queue_args(queue_argv({"add",
                                                                 "https://example.test/f.bin",
                                                                 "--output",
                                                                 "first.bin",
                                                                 "-o",
                                                                 "second.bin",
                                                                 "--priority",
                                                                 "1",
                                                                 "--priority",
                                                                 "9",
                                                                 "--connections",
                                                                 "2",
                                                                 "--connections",
                                                                 "8"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.output_path, "second.bin");
    EXPECT_EQ(result.args.priority, 9);
    EXPECT_EQ(result.args.job_options.connections, 8);
}

TEST(QueueArgs, AddRejectsMissingOutputUnknownOptionAndBadValues) {
    EXPECT_FALSE(parse_queue_args(queue_argv({"add", "https://example.test/f.bin"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"add", "-o", "out.bin"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"add", "https://example.test/f.bin", "-o"})).ok);
    EXPECT_FALSE(parse_queue_args(
                     queue_argv({"add", "https://example.test/f.bin", "-o", "out.bin", "--bogus"}))
                     .ok);
    EXPECT_FALSE(
        parse_queue_args(
            queue_argv(
                {"add", "https://example.test/f.bin", "-o", "out.bin", "--connections", "0"}))
            .ok);
    EXPECT_FALSE(
        parse_queue_args(
            queue_argv(
                {"add", "https://example.test/a", "https://example.test/b", "-o", "out.bin"}))
            .ok);
    EXPECT_FALSE(
        parse_queue_args(
            queue_argv({"add", "https://example.test/f.bin", "-o", "out.bin", "--priority", "abc"}))
            .ok);
}

TEST(QueueArgs, ListParsesStateFilter) {
    for (const DownloadState state : {DownloadState::queued,
                                      DownloadState::running,
                                      DownloadState::paused,
                                      DownloadState::completed,
                                      DownloadState::failed,
                                      DownloadState::cancelled}) {
        const std::string name = flowget::download_state_name(state);
        const QueueParseResult result =
            parse_queue_args(queue_argv({"list", "--state", name, "--db", "x.db"}));
        ASSERT_TRUE(result.ok) << name << ": " << result.error;
        EXPECT_EQ(result.args.command, QueueCommand::list);
        ASSERT_TRUE(result.args.state_filter.has_value());
        EXPECT_EQ(*result.args.state_filter, state);
        EXPECT_EQ(result.args.db_path, "x.db");
    }

    QueueParseResult result = parse_queue_args(queue_argv({"list"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_FALSE(result.args.state_filter.has_value());

    EXPECT_FALSE(parse_queue_args(queue_argv({"list", "--state", "bogus"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"list", "--state"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"list", "extra"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"list", "--delete-partial"})).ok);
}

TEST(QueueArgs, IdCommandsRequireExactlyOnePositiveId) {
    const QueueCommand commands[] = {
        QueueCommand::show,
        QueueCommand::pause,
        QueueCommand::resume,
        QueueCommand::cancel,
        QueueCommand::remove,
    };
    const char* names[] = {"show", "pause", "resume", "cancel", "remove"};
    for (std::size_t index = 0; index < 5; ++index) {
        QueueParseResult ok = parse_queue_args(queue_argv({names[index], "42"}));
        ASSERT_TRUE(ok.ok) << names[index] << ": " << ok.error;
        EXPECT_EQ(ok.args.command, commands[index]);
        EXPECT_EQ(ok.args.id, 42);

        EXPECT_FALSE(parse_queue_args(queue_argv({names[index]})).ok) << names[index];
        EXPECT_FALSE(parse_queue_args(queue_argv({names[index], "abc"})).ok) << names[index];
        EXPECT_FALSE(parse_queue_args(queue_argv({names[index], "0"})).ok) << names[index];
        EXPECT_FALSE(parse_queue_args(queue_argv({names[index], "-4"})).ok) << names[index];
        EXPECT_FALSE(parse_queue_args(queue_argv({names[index], "1", "2"})).ok) << names[index];
    }
}

TEST(QueueArgs, CancelAndRemoveDeleteFlags) {
    QueueParseResult cancel = parse_queue_args(queue_argv({"cancel", "7", "--delete-partial"}));
    ASSERT_TRUE(cancel.ok) << cancel.error;
    EXPECT_TRUE(cancel.args.delete_partial);
    EXPECT_FALSE(cancel.args.delete_files);

    QueueParseResult remove = parse_queue_args(queue_argv({"remove", "7", "--delete-files"}));
    ASSERT_TRUE(remove.ok) << remove.error;
    EXPECT_TRUE(remove.args.delete_files);
    EXPECT_FALSE(remove.args.delete_partial);

    EXPECT_FALSE(parse_queue_args(queue_argv({"cancel", "7", "--delete-files"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"remove", "7", "--delete-partial"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"pause", "7", "--delete-partial"})).ok);
}

TEST(QueueArgs, DbIsGlobalAndMustHaveAValue) {
    for (const auto& tail : {std::initializer_list<std::string>{"--db", "q.db", "list"},
                             std::initializer_list<std::string>{"list", "--db", "q.db"},
                             std::initializer_list<std::string>{"show", "3", "--db", "q.db"}}) {
        const QueueParseResult result = parse_queue_args(queue_argv(tail));
        ASSERT_TRUE(result.ok) << result.error;
        EXPECT_EQ(result.args.db_path, "q.db");
    }
    EXPECT_FALSE(parse_queue_args(queue_argv({"list", "--db"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"list", "--db", ""})).ok);
    EXPECT_FALSE(
        parse_queue_args(queue_argv({"add", "https://example.test/a", "-o", "x", "--db"})).ok);
}

TEST(QueueArgs, UnknownSubcommandAndMissingSubcommandAreUsageErrors) {
    EXPECT_FALSE(parse_queue_args(queue_argv({})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"--bogus"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"bogus"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"start"})).ok);
}

TEST(QueueArgs, RunParsesOptionsAndDefaults) {
    const QueueParseResult defaults = parse_queue_args(queue_argv({"run"}));
    ASSERT_TRUE(defaults.ok) << defaults.error;
    EXPECT_EQ(defaults.args.command, QueueCommand::run);
    EXPECT_FALSE(defaults.args.max_concurrent_override.has_value());
    EXPECT_FALSE(defaults.args.keep_running);
    EXPECT_FALSE(defaults.args.no_progress);
    EXPECT_TRUE(defaults.args.db_path.empty());

    const QueueParseResult result = parse_queue_args(queue_argv(
        {"run", "--max-concurrent", "4", "--keep-running", "--no-progress", "--db", "q.db"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.command, QueueCommand::run);
    ASSERT_TRUE(result.args.max_concurrent_override.has_value());
    EXPECT_EQ(*result.args.max_concurrent_override, 4);
    EXPECT_TRUE(result.args.keep_running);
    EXPECT_TRUE(result.args.no_progress);
    EXPECT_EQ(result.args.db_path, "q.db");

    const QueueParseResult last_wins =
        parse_queue_args(queue_argv({"run", "--max-concurrent", "2", "--max-concurrent", "64"}));
    ASSERT_TRUE(last_wins.ok) << last_wins.error;
    ASSERT_TRUE(last_wins.args.max_concurrent_override.has_value());
    EXPECT_EQ(*last_wins.args.max_concurrent_override, 64);
}

TEST(QueueArgs, RunRejectsBadValuesPositionalsAndUnknownOptions) {
    for (const std::string& value : {"0", "65", "-1", "abc", "1.5", ""}) {
        const QueueParseResult result =
            parse_queue_args(queue_argv({"run", "--max-concurrent", value}));
        EXPECT_FALSE(result.ok) << value;
    }
    EXPECT_FALSE(parse_queue_args(queue_argv({"run", "--max-concurrent"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"run", "--bogus"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"run", "extra"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"run", "7"})).ok);
    EXPECT_FALSE(parse_queue_args(queue_argv({"run", "--delete-partial"})).ok);
}

TEST(QueueArgs, HelpWorksBeforeAndAfterTheSubcommand) {
    QueueParseResult global = parse_queue_args(queue_argv({"--help"}));
    ASSERT_TRUE(global.ok);
    EXPECT_TRUE(global.help);
    EXPECT_EQ(global.args.command, QueueCommand::none);

    global = parse_queue_args(queue_argv({"-h"}));
    ASSERT_TRUE(global.ok);
    EXPECT_TRUE(global.help);

    const QueueCommand commands[] = {
        QueueCommand::add,
        QueueCommand::list,
        QueueCommand::show,
        QueueCommand::pause,
        QueueCommand::resume,
        QueueCommand::cancel,
        QueueCommand::remove,
        QueueCommand::run,
    };
    const char* names[] = {"add", "list", "show", "pause", "resume", "cancel", "remove", "run"};
    for (std::size_t index = 0; index < 8; ++index) {
        for (const char* flag : {"--help", "-h"}) {
            const QueueParseResult result = parse_queue_args(queue_argv({names[index], flag}));
            ASSERT_TRUE(result.ok) << names[index] << " " << flag;
            EXPECT_TRUE(result.help) << names[index] << " " << flag;
            EXPECT_EQ(result.args.command, commands[index]);
        }
    }
}

TEST(QueueArgs, HeaderShortAliasIsSharedWithGet) {
    const flowget::cli::GetParseResult result =
        parse_get_args(get_argv({"https://example.test/f.bin", "-o", "x", "-H", "X-A: 1"}));
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.args.options.headers.at("X-A"), "1");
}

} // namespace
