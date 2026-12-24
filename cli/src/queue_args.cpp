#include "queue_args.h"

#include "common_args.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace flowget::cli {

namespace {

struct QueueParser {
    explicit QueueParser(std::span<const std::string> argv) : args(argv) {}

    std::span<const std::string> args;
    QueueParseResult result{};
    CommonOptionValues common{};
    std::size_t index = 2;
    bool have_url = false;
    bool have_id = false;
};

bool fail(QueueParser& parser, std::string message, bool show_usage = false) {
    parser.result.error = std::move(message);
    parser.result.show_usage = show_usage;
    return false;
}

std::string missing_value(std::string_view arg) {
    return "missing value after " + std::string{arg};
}

bool next_value(QueueParser& parser, std::string& target) {
    if (parser.index + 1 >= parser.args.size()) {
        return false;
    }
    target = parser.args[++parser.index];
    return true;
}

std::optional<QueueCommand> lookup_command(std::string_view name) {
    if (name == "add") {
        return QueueCommand::add;
    }
    if (name == "list") {
        return QueueCommand::list;
    }
    if (name == "show") {
        return QueueCommand::show;
    }
    if (name == "pause") {
        return QueueCommand::pause;
    }
    if (name == "resume") {
        return QueueCommand::resume;
    }
    if (name == "cancel") {
        return QueueCommand::cancel;
    }
    if (name == "remove") {
        return QueueCommand::remove;
    }
    if (name == "run") {
        return QueueCommand::run;
    }
    return std::nullopt;
}

std::string_view command_name(QueueCommand command) {
    switch (command) {
    case QueueCommand::add:
        return "add";
    case QueueCommand::list:
        return "list";
    case QueueCommand::show:
        return "show";
    case QueueCommand::pause:
        return "pause";
    case QueueCommand::resume:
        return "resume";
    case QueueCommand::cancel:
        return "cancel";
    case QueueCommand::remove:
        return "remove";
    case QueueCommand::run:
        return "run";
    case QueueCommand::none:
        return "queue";
    }
    return "queue";
}

std::optional<DownloadState> parse_state_name(std::string_view text) {
    for (int value = 0; value < kDownloadStateCount; ++value) {
        const std::optional<DownloadState> state = download_state_from_int(value);
        if (state.has_value() && download_state_name(*state) == text) {
            return state;
        }
    }
    return std::nullopt;
}

bool parse_positive_id(std::string_view text, std::int64_t& out) {
    if (text.empty()) {
        return false;
    }
    std::int64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value <= 0) {
        return false;
    }
    out = value;
    return true;
}

bool parse_priority(std::string_view text, int& out) {
    if (text.empty()) {
        return false;
    }
    int value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        return false;
    }
    out = value;
    return true;
}

bool parse_add_token(QueueParser& parser, const std::string& arg) {
    QueueArgs& out = parser.result.args;
    if (arg == "-o" || arg == "--output") {
        if (!next_value(parser, out.output_path)) {
            return fail(parser, missing_value(arg));
        }
        return true;
    }
    if (arg == "--priority") {
        std::string value;
        if (!next_value(parser, value)) {
            return fail(parser, missing_value(arg));
        }
        int priority = 0;
        if (!parse_priority(value, priority)) {
            return fail(parser, "--priority expects an integer");
        }
        out.priority = priority;
        return true;
    }
    if (const std::optional<CommonFlagId> id = lookup_common_flag(arg); id.has_value()) {
        std::string error;
        if (!parse_common_flag(parser.args, parser.index, arg, *id, parser.common, error)) {
            return fail(parser, std::move(error));
        }
        return true;
    }
    if (!arg.empty() && arg.front() != '-') {
        if (parser.have_url) {
            return fail(parser, "queue add accepts exactly one URL");
        }
        out.url = arg;
        parser.have_url = true;
        return true;
    }
    return fail(parser, "unknown option " + arg);
}

bool parse_list_token(QueueParser& parser, const std::string& arg) {
    if (arg == "--state") {
        std::string value;
        if (!next_value(parser, value)) {
            return fail(parser, missing_value(arg));
        }
        const std::optional<DownloadState> state = parse_state_name(value);
        if (!state.has_value()) {
            return fail(parser,
                        "--state expects queued, running, paused, completed, failed or cancelled");
        }
        parser.result.args.state_filter = state;
        return true;
    }
    if (!arg.empty() && arg.front() != '-') {
        return fail(parser, "queue list accepts no positional arguments");
    }
    return fail(parser, "unknown option " + arg);
}

bool parse_id_token(QueueParser& parser, const std::string& arg) {
    QueueArgs& out = parser.result.args;
    if (arg == "--delete-partial" && out.command == QueueCommand::cancel) {
        out.delete_partial = true;
        return true;
    }
    if (arg == "--delete-files" && out.command == QueueCommand::remove) {
        out.delete_files = true;
        return true;
    }
    if (!arg.empty() && arg.front() != '-') {
        if (parser.have_id) {
            return fail(parser, "only one job id is accepted");
        }
        std::int64_t id = 0;
        if (!parse_positive_id(arg, id)) {
            return fail(parser, "job id must be a positive integer");
        }
        out.id = id;
        parser.have_id = true;
        return true;
    }
    return fail(parser, "unknown option " + arg);
}

bool parse_run_token(QueueParser& parser, const std::string& arg) {
    QueueArgs& out = parser.result.args;
    if (arg == "--max-concurrent") {
        std::string value;
        if (!next_value(parser, value)) {
            return fail(parser, missing_value(arg));
        }
        int parsed_value = 0;
        const auto parsed =
            std::from_chars(value.data(), value.data() + value.size(), parsed_value);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
            parsed_value < 1 || parsed_value > 64) {
            return fail(parser, "--max-concurrent expects an integer between 1 and 64");
        }
        out.max_concurrent_override = parsed_value;
        return true;
    }
    if (arg == "--keep-running") {
        out.keep_running = true;
        return true;
    }
    if (arg == "--no-progress") {
        out.no_progress = true;
        return true;
    }
    if (!arg.empty() && arg.front() != '-') {
        return fail(parser, "queue run accepts no positional arguments");
    }
    return fail(parser, "unknown option " + arg);
}

bool parse_command_token(QueueParser& parser, const std::string& arg) {
    switch (parser.result.args.command) {
    case QueueCommand::add:
        return parse_add_token(parser, arg);
    case QueueCommand::list:
        return parse_list_token(parser, arg);
    case QueueCommand::run:
        return parse_run_token(parser, arg);
    case QueueCommand::show:
    case QueueCommand::pause:
    case QueueCommand::resume:
    case QueueCommand::cancel:
    case QueueCommand::remove:
        return parse_id_token(parser, arg);
    case QueueCommand::none:
        break;
    }
    return false;
}

void apply_common_options(QueueParser& parser) {
    QueueArgs& args = parser.result.args;
    JobOptions& options = args.job_options;
    if (parser.common.connections.has_value()) {
        options.connections = *parser.common.connections;
    }
    if (parser.common.rate_limit_bps.has_value()) {
        args.rate_limit_bps = *parser.common.rate_limit_bps;
    }
    if (parser.common.expected_sha256.has_value()) {
        options.expected_sha256 = *parser.common.expected_sha256;
    }
    if (parser.common.user_agent.has_value()) {
        options.user_agent = *parser.common.user_agent;
    }
    if (parser.common.proxy.has_value()) {
        options.proxy = *parser.common.proxy;
    }
    options.headers.reserve(parser.common.headers.size());
    for (const auto& [name, value] : parser.common.headers) {
        options.headers.emplace_back(name, value);
    }
}

bool parse_global_token(QueueParser& parser, const std::string& arg) {
    if (arg == "--db") {
        if (!next_value(parser, parser.result.args.db_path)) {
            return fail(parser, missing_value(arg));
        }
        if (parser.result.args.db_path.empty()) {
            return fail(parser, "--db expects a non-empty path");
        }
        return true;
    }
    if (parser.result.args.command == QueueCommand::none) {
        if (!arg.empty() && arg.front() == '-') {
            return fail(parser, "unknown option " + arg);
        }
        const std::optional<QueueCommand> command = lookup_command(arg);
        if (!command.has_value()) {
            return fail(parser, "unknown queue command " + arg);
        }
        parser.result.args.command = *command;
        return true;
    }
    return parse_command_token(parser, arg);
}

bool finalize_queue_args(QueueParser& parser) {
    const QueueArgs& parsed = parser.result.args;
    if (parsed.command == QueueCommand::none) {
        return fail(parser,
                    "queue requires a subcommand (add, list, show, pause, resume, "
                    "cancel, remove, run)",
                    true);
    }
    if (parsed.command == QueueCommand::add) {
        if (!parser.have_url || parsed.output_path.empty()) {
            return fail(parser, "queue add requires a URL and -o <file>", true);
        }
        apply_common_options(parser);
        return true;
    }
    if (parsed.command != QueueCommand::list && parsed.command != QueueCommand::run &&
        !parser.have_id) {
        return fail(parser,
                    "queue " + std::string{command_name(parsed.command)} + " requires a job id",
                    true);
    }
    return true;
}

} // namespace

QueueParseResult parse_queue_args(const std::vector<std::string>& args) {
    QueueParser parser{args};

    for (; parser.index < args.size(); ++parser.index) {
        const std::string& arg = args[parser.index];
        if (arg == "-h" || arg == "--help") {
            parser.result.ok = true;
            parser.result.help = true;
            return std::move(parser.result);
        }
        if (!parse_global_token(parser, arg)) {
            return std::move(parser.result);
        }
    }
    if (!finalize_queue_args(parser)) {
        return std::move(parser.result);
    }

    parser.result.ok = true;
    return std::move(parser.result);
}

} // namespace flowget::cli
