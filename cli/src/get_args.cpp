#include "get_args.h"

#include "arg_values.h"
#include "common_args.h"
#include "get_switch_arg.h"
#include "help_text.h"
#include "rate_limit_arg.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flowget::cli {

namespace {

// Mutable state shared by the small per-flag handlers. Keeping it out of parse_get_args is what
// keeps that function a plain lookup + dispatch loop (S8d step 0).
struct GetParser {
    explicit GetParser(std::span<const std::string> argv) : args(argv) {}

    // A span instead of a reference member: clang-tidy rejects const/ref data members
    // (cppcoreguidelines-avoid-const-or-ref-data-members) and the explicit constructor also keeps
    // Clang's -Wmissing-field-initializers quiet without a redundant `url{}` initializer (S8d).
    std::span<const std::string> args;
    GetParseResult result{};
    CommonOptionValues common{};
    std::string url;
    std::size_t index = 2;

    [[nodiscard]] bool next_value(std::string& target) {
        if (index + 1 >= args.size()) {
            return false;
        }
        target = args[++index];
        return true;
    }
};

bool fail(GetParser& parser, std::string message, bool show_usage) {
    parser.result.error = std::move(message);
    parser.result.show_usage = show_usage;
    return false;
}

std::string missing_value(std::string_view arg) {
    return "missing value after " + std::string{arg};
}

std::optional<CommonFlagId> common_id_for(GetFlagId id) {
    switch (id) {
    case GetFlagId::connections:
        return CommonFlagId::connections;
    case GetFlagId::rate_limit:
        return CommonFlagId::rate_limit;
    case GetFlagId::sha256:
        return CommonFlagId::sha256;
    case GetFlagId::user_agent:
        return CommonFlagId::user_agent;
    case GetFlagId::header:
        return CommonFlagId::header;
    case GetFlagId::referer:
        return CommonFlagId::referer;
    case GetFlagId::cookie:
        return CommonFlagId::cookie;
    case GetFlagId::proxy:
        return CommonFlagId::proxy;
    case GetFlagId::help:
    case GetFlagId::output:
    case GetFlagId::no_resume:
    case GetFlagId::no_dynamic_split:
    case GetFlagId::verbose:
        return std::nullopt;
    }
    return std::nullopt;
}

bool parse_output(GetParser& parser, std::string_view arg) {
    if (!parser.next_value(parser.result.args.options.output_path)) {
        return fail(parser, missing_value(arg), false);
    }
    return true;
}

bool parse_verbose(GetParser& parser) {
    parser.result.args.verbose = true;
    return true;
}

bool parse_switch(GetParser& parser, std::string_view arg) {
    // apply_get_switch is the single place that knows the valueless spellings; the table has
    // already proven `arg` is one of them.
    return apply_get_switch(
        arg, parser.result.args.options.resume, parser.result.args.options.dynamic_split);
}

bool parse_help(GetParser& parser) {
    // `-o --help` is still an output file named "--help": the value handler consumes the token
    // before this one would see it.
    parser.result.ok = true;
    parser.result.help = true;
    return true;
}

bool apply_get_flag(GetParser& parser, GetFlagId id, std::string_view arg) {
    if (const std::optional<CommonFlagId> common = common_id_for(id); common.has_value()) {
        std::string error;
        if (!parse_common_flag(parser.args, parser.index, arg, *common, parser.common, error)) {
            return fail(parser, std::move(error), false);
        }
        return true;
    }
    switch (id) {
    case GetFlagId::help:
        return parse_help(parser);
    case GetFlagId::output:
        return parse_output(parser, arg);
    case GetFlagId::no_resume:
    case GetFlagId::no_dynamic_split:
        return parse_switch(parser, arg);
    case GetFlagId::verbose:
        return parse_verbose(parser);
    case GetFlagId::connections:
    case GetFlagId::rate_limit:
    case GetFlagId::sha256:
    case GetFlagId::user_agent:
    case GetFlagId::header:
    case GetFlagId::referer:
    case GetFlagId::cookie:
    case GetFlagId::proxy:
        break;
    }
    return false; // unreachable: the switch covers every GetFlagId value
}

void apply_common_options(GetParser& parser) {
    DownloadOptions& options = parser.result.args.options;
    if (parser.common.connections.has_value()) {
        options.connections = *parser.common.connections;
    }
    if (parser.common.rate_limit_bps.has_value()) {
        const std::uint64_t rate = *parser.common.rate_limit_bps;
        options.rate_limiter = rate == 0 ? nullptr : std::make_shared<RateLimiter>(rate);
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
    options.headers = std::move(parser.common.headers);
}

bool parse_positional(GetParser& parser, std::string_view arg) {
    if (!parser.url.empty()) {
        return fail(parser, "only one URL is accepted per invocation", false);
    }
    parser.url = std::string{arg};
    return true;
}

} // namespace

GetParseResult parse_get_args(const std::vector<std::string>& args) {
    GetParser parser{args};

    for (; parser.index < args.size(); ++parser.index) {
        const std::string_view arg = args[parser.index];
        if (!arg.empty() && arg.front() != '-') {
            if (!parse_positional(parser, arg)) {
                return std::move(parser.result);
            }
            continue;
        }

        const std::optional<GetFlagId> id = lookup_get_flag(arg);
        if (!id.has_value()) {
            static_cast<void>(fail(parser, "unknown option " + std::string{arg}, false));
            return std::move(parser.result);
        }
        if (!apply_get_flag(parser, *id, arg) || parser.result.help) {
            return std::move(parser.result);
        }
    }

    if (parser.url.empty() || parser.result.args.options.output_path.empty()) {
        static_cast<void>(fail(parser, "get requires a URL and -o <file>", true));
        return std::move(parser.result);
    }

    apply_common_options(parser);
    parser.result.args.url = std::move(parser.url);
    parser.result.ok = true;
    return std::move(parser.result);
}

} // namespace flowget::cli
