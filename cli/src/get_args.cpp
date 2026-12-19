#include "get_args.h"

#include <flowget/hash_verifier.h>
#include <flowget/proxy_url.h>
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
#include <span>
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
    explicit GetParser(std::span<const std::string> argv) : args(argv) {}

    // A span instead of a reference member: clang-tidy rejects const/ref data members
    // (cppcoreguidelines-avoid-const-or-ref-data-members) and the explicit constructor also keeps
    // Clang's -Wmissing-field-initializers quiet without a redundant `url{}` initializer (S8d).
    std::span<const std::string> args;
    GetParseResult result{};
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

// --referer and --cookie write the same map entries as --header, so the case-insensitive replace in
// set_header makes the last spelling win (S8d D1).
bool parse_referer(GetParser& parser, std::string_view arg) {
    std::string value;
    if (!parser.next_value(value)) {
        return fail(parser, missing_value(arg), false);
    }
    set_header(parser.result.args.options.headers, "Referer", value);
    return true;
}

bool parse_cookie(GetParser& parser, std::string_view arg) {
    std::string value;
    if (!parser.next_value(value)) {
        return fail(parser, missing_value(arg), false);
    }
    set_header(parser.result.args.options.headers, "Cookie", value);
    return true;
}

bool parse_proxy(GetParser& parser, std::string_view arg) {
    std::string value;
    if (!parser.next_value(value)) {
        return fail(parser, missing_value(arg), false);
    }
    if (!is_valid_proxy_url(value)) {
        return fail(parser,
                    "--proxy expects http://, https://, socks5://, socks5h://, socks4:// or "
                    "socks4a:// followed by the proxy host, or \"\" to disable proxying",
                    false);
    }
    parser.result.args.options.proxy = std::move(value);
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
        return parse_referer(parser, arg);
    case GetFlagId::cookie:
        return parse_cookie(parser, arg);
    case GetFlagId::proxy:
        return parse_proxy(parser, arg);
    case GetFlagId::verbose:
        return parse_verbose(parser);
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
