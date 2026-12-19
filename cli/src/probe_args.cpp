#include "probe_args.h"

#include <flowget/proxy_url.h>

#include "arg_values.h"
#include "help_text.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flowget::cli {

namespace {

// Same shape as the get parser: the table maps a spelling to an id, and one small handler per id
// keeps parse_probe_args a lookup + dispatch loop (S8d step 0).
struct ProbeParser {
    explicit ProbeParser(std::span<const std::string> argv) : args(argv) {}

    // Same shape and same clang-tidy/Clang reasons as GetParser (see get_args.cpp).
    std::span<const std::string> args;
    ProbeParseResult result{};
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

bool fail(ProbeParser& parser, std::string message, bool show_usage) {
    parser.result.error = std::move(message);
    parser.result.show_usage = show_usage;
    return false;
}

std::string missing_value(std::string_view arg) {
    return "missing value after " + std::string{arg};
}

bool parse_user_agent(ProbeParser& parser, std::string_view arg) {
    if (!parser.next_value(parser.result.args.options.user_agent)) {
        return fail(parser, missing_value(arg), false);
    }
    return true;
}

bool parse_header(ProbeParser& parser, std::string_view arg) {
    std::string header;
    if (!parser.next_value(header)) {
        return fail(parser, missing_value(arg), false);
    }
    if (!add_header(parser.result.args.options.headers, header)) {
        return fail(parser, "--header expects \"Name: value\"", false);
    }
    return true;
}

bool parse_referer(ProbeParser& parser, std::string_view arg) {
    std::string value;
    if (!parser.next_value(value)) {
        return fail(parser, missing_value(arg), false);
    }
    set_header(parser.result.args.options.headers, "Referer", value);
    return true;
}

bool parse_cookie(ProbeParser& parser, std::string_view arg) {
    std::string value;
    if (!parser.next_value(value)) {
        return fail(parser, missing_value(arg), false);
    }
    set_header(parser.result.args.options.headers, "Cookie", value);
    return true;
}

bool parse_proxy(ProbeParser& parser, std::string_view arg) {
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

bool parse_verbose(ProbeParser& parser) {
    parser.result.args.verbose = true;
    return true;
}

bool parse_help(ProbeParser& parser) {
    parser.result.ok = true;
    parser.result.help = true;
    return true;
}

bool apply_probe_flag(ProbeParser& parser, ProbeFlagId id, std::string_view arg) {
    switch (id) {
    case ProbeFlagId::help:
        return parse_help(parser);
    case ProbeFlagId::user_agent:
        return parse_user_agent(parser, arg);
    case ProbeFlagId::header:
        return parse_header(parser, arg);
    case ProbeFlagId::referer:
        return parse_referer(parser, arg);
    case ProbeFlagId::cookie:
        return parse_cookie(parser, arg);
    case ProbeFlagId::proxy:
        return parse_proxy(parser, arg);
    case ProbeFlagId::verbose:
        return parse_verbose(parser);
    }
    return false; // unreachable: the switch covers every ProbeFlagId value
}

bool parse_positional(ProbeParser& parser, std::string_view arg) {
    if (!parser.url.empty()) {
        return fail(parser, "only one URL is accepted per invocation", false);
    }
    parser.url = std::string{arg};
    return true;
}

} // namespace

ProbeParseResult parse_probe_args(const std::vector<std::string>& args) {
    ProbeParser parser{args};

    for (; parser.index < args.size(); ++parser.index) {
        const std::string_view arg = args[parser.index];
        if (!arg.empty() && arg.front() != '-') {
            if (!parse_positional(parser, arg)) {
                return std::move(parser.result);
            }
            continue;
        }

        const std::optional<ProbeFlagId> id = lookup_probe_flag(arg);
        if (!id.has_value()) {
            static_cast<void>(fail(parser, "unknown option " + std::string{arg}, false));
            return std::move(parser.result);
        }
        if (!apply_probe_flag(parser, *id, arg) || parser.result.help) {
            return std::move(parser.result);
        }
    }

    if (parser.url.empty()) {
        static_cast<void>(fail(parser, "probe requires a URL", true));
        return std::move(parser.result);
    }

    parser.result.args.url = std::move(parser.url);
    parser.result.ok = true;
    return std::move(parser.result);
}

} // namespace flowget::cli
