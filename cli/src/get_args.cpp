#include "get_args.h"

#include <flowget/hash_verifier.h>
#include <flowget/segment_planner.h>

#include "arg_values.h"
#include "get_switch_arg.h"
#include "help_text.h"
#include "rate_limit_arg.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace flowget::cli {

namespace {

bool parse_connections(std::string_view text, int& out) {
    int value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        return false;
    }
    if (value < 1 || value > flowget::kMaxConnections) {
        return false;
    }
    out = value;
    return true;
}

// Mutable state shared by the small per-flag handlers. Keeping it out of parse_get_args is what
// keeps that function a plain lookup + dispatch loop (S8d step 0).
struct GetParser {
    const std::vector<std::string>& args;
    GetParseResult result;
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

bool parse_output(GetParser& parser, std::string_view arg) {
    if (!parser.next_value(parser.result.args.options.output_path)) {
        return fail(parser, missing_value(arg), false);
    }
    return true;
}

bool parse_connections_flag(GetParser& parser, std::string_view arg) {
    std::string value;
    if (!parser.next_value(value)) {
        return fail(parser, missing_value(arg), false);
    }
    if (!parse_connections(value, parser.result.args.options.connections)) {
        return fail(parser, "--connections expects an integer between 1 and 64", false);
    }
    return true;
}

bool parse_rate_limit_flag(GetParser& parser, std::string_view arg) {
    std::string value;
    if (!parser.next_value(value)) {
        return fail(parser, missing_value(arg), false);
    }
    std::uint64_t rate = 0;
    if (!flowget::cli::parse_rate_limit(value, rate)) {
        return fail(parser,
                    "--rate-limit expects bytes per second with an optional K, M or G suffix "
                    "(e.g. 512K, 2M; 0 = unlimited)",
                    false);
    }
    // 0 means unlimited; the engine treats a null limiter as "no limiting".
    parser.result.args.options.rate_limiter =
        rate == 0 ? nullptr : std::make_shared<flowget::RateLimiter>(rate);
    return true;
}

bool parse_sha256(GetParser& parser, std::string_view arg) {
    std::string value;
    if (!parser.next_value(value)) {
        return fail(parser, missing_value(arg), false);
    }
    const std::optional<std::string> normalized = flowget::normalize_sha256_hex(value);
    if (!normalized.has_value()) {
        return fail(parser, "--sha256 expects exactly 64 hexadecimal characters", false);
    }
    parser.result.args.options.expected_sha256 = *normalized;
    return true;
}

bool parse_user_agent(GetParser& parser, std::string_view arg) {
    if (!parser.next_value(parser.result.args.options.user_agent)) {
        return fail(parser, missing_value(arg), false);
    }
    return true;
}

bool parse_header(GetParser& parser, std::string_view arg) {
    std::string header;
    if (!parser.next_value(header)) {
        return fail(parser, missing_value(arg), false);
    }
    if (!add_header(parser.result.args.options.headers, header)) {
        return fail(parser, "--header expects \"Name: value\"", false);
    }
    return true;
}

bool parse_switch(GetParser& parser, std::string_view arg) {
    // apply_get_switch is the single place that knows the valueless spellings; the table has
    // already proven `arg` is one of them.
    return apply_get_switch(
        arg, parser.result.args.options.resume, parser.result.args.options.dynamic_split);
}

// S8d step 1: the flag spellings are registered, but the handlers are intentionally inert so the
// new tests fail until step 2 wires the behaviour.
bool parse_inert_value(GetParser& parser, std::string_view arg) {
    std::string ignored;
    if (!parser.next_value(ignored)) {
        return fail(parser, missing_value(arg), false);
    }
    return true;
}

bool parse_inert_switch(GetParser& /*parser*/) {
    return true;
}

bool parse_help(GetParser& parser) {
    // `-o --help` is still an output file named "--help": the value handler consumes the token
    // before this one would see it.
    parser.result.ok = true;
    parser.result.help = true;
    return true;
}

bool apply_get_flag(GetParser& parser, GetFlagId id, std::string_view arg) {
    switch (id) {
    case GetFlagId::help:
        return parse_help(parser);
    case GetFlagId::output:
        return parse_output(parser, arg);
    case GetFlagId::connections:
        return parse_connections_flag(parser, arg);
    case GetFlagId::no_resume:
    case GetFlagId::no_dynamic_split:
        return parse_switch(parser, arg);
    case GetFlagId::rate_limit:
        return parse_rate_limit_flag(parser, arg);
    case GetFlagId::sha256:
        return parse_sha256(parser, arg);
    case GetFlagId::user_agent:
        return parse_user_agent(parser, arg);
    case GetFlagId::header:
        return parse_header(parser, arg);
    case GetFlagId::referer:
    case GetFlagId::cookie:
    case GetFlagId::proxy:
        return parse_inert_value(parser, arg);
    case GetFlagId::verbose:
        return parse_inert_switch(parser);
    }
    return false; // unreachable: the switch covers every GetFlagId value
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

    parser.result.args.url = std::move(parser.url);
    parser.result.ok = true;
    return std::move(parser.result);
}

} // namespace flowget::cli
