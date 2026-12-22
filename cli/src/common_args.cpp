#include "common_args.h"

#include <flowget/hash_verifier.h>
#include <flowget/proxy_url.h>
#include <flowget/segment_planner.h>

#include "arg_values.h"
#include "rate_limit_arg.h"

#include <charconv>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace flowget::cli {

namespace {

bool next_value(std::span<const std::string> args, std::size_t& index, std::string& target) {
    if (index + 1 >= args.size()) {
        return false;
    }
    target = args[++index];
    return true;
}

std::string missing_value(std::string_view arg) {
    return "missing value after " + std::string{arg};
}

bool fail(std::string message, std::string& error) {
    error = std::move(message);
    return false;
}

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

bool parse_connections_flag(std::span<const std::string> args,
                            std::size_t& index,
                            std::string_view arg,
                            CommonOptionValues& values,
                            std::string& error) {
    std::string value;
    if (!next_value(args, index, value)) {
        return fail(missing_value(arg), error);
    }
    int connections = 0;
    if (!parse_connections(value, connections)) {
        return fail("--connections expects an integer between 1 and 64", error);
    }
    values.connections = connections;
    return true;
}

bool parse_rate_limit_flag(std::span<const std::string> args,
                           std::size_t& index,
                           std::string_view arg,
                           CommonOptionValues& values,
                           std::string& error) {
    std::string value;
    if (!next_value(args, index, value)) {
        return fail(missing_value(arg), error);
    }
    std::uint64_t rate = 0;
    if (!parse_rate_limit(value, rate)) {
        return fail("--rate-limit expects bytes per second with an optional K, M or G suffix "
                    "(e.g. 512K, 2M; 0 = unlimited)",
                    error);
    }
    // 0 means unlimited; the engine treats a null limiter as "no limiting".
    values.rate_limit_bps = rate;
    return true;
}

bool parse_sha256(std::span<const std::string> args,
                  std::size_t& index,
                  std::string_view arg,
                  CommonOptionValues& values,
                  std::string& error) {
    std::string value;
    if (!next_value(args, index, value)) {
        return fail(missing_value(arg), error);
    }
    const std::optional<std::string> normalized = flowget::normalize_sha256_hex(value);
    if (!normalized.has_value()) {
        return fail("--sha256 expects exactly 64 hexadecimal characters", error);
    }
    values.expected_sha256 = *normalized;
    return true;
}

bool parse_user_agent(std::span<const std::string> args,
                      std::size_t& index,
                      std::string_view arg,
                      CommonOptionValues& values,
                      std::string& error) {
    std::string value;
    if (!next_value(args, index, value)) {
        return fail(missing_value(arg), error);
    }
    values.user_agent = std::move(value);
    return true;
}

bool parse_header(std::span<const std::string> args,
                  std::size_t& index,
                  std::string_view arg,
                  CommonOptionValues& values,
                  std::string& error) {
    std::string header;
    if (!next_value(args, index, header)) {
        return fail(missing_value(arg), error);
    }
    if (!add_header(values.headers, header)) {
        return fail("--header expects \"Name: value\"", error);
    }
    return true;
}

// --referer and --cookie write the same map entries as --header, so the case-insensitive replace in
// set_header makes the last spelling win (S8d D1).
bool parse_referer(std::span<const std::string> args,
                   std::size_t& index,
                   std::string_view arg,
                   CommonOptionValues& values,
                   std::string& error) {
    std::string value;
    if (!next_value(args, index, value)) {
        return fail(missing_value(arg), error);
    }
    set_header(values.headers, "Referer", value);
    return true;
}

bool parse_cookie(std::span<const std::string> args,
                  std::size_t& index,
                  std::string_view arg,
                  CommonOptionValues& values,
                  std::string& error) {
    std::string value;
    if (!next_value(args, index, value)) {
        return fail(missing_value(arg), error);
    }
    set_header(values.headers, "Cookie", value);
    return true;
}

bool parse_proxy(std::span<const std::string> args,
                 std::size_t& index,
                 std::string_view arg,
                 CommonOptionValues& values,
                 std::string& error) {
    std::string value;
    if (!next_value(args, index, value)) {
        return fail(missing_value(arg), error);
    }
    if (!is_valid_proxy_url(value)) {
        return fail("--proxy expects http://, https://, socks5://, socks5h://, socks4:// or "
                    "socks4a:// followed by the proxy host, or \"\" to disable proxying",
                    error);
    }
    values.proxy = std::move(value);
    return true;
}

} // namespace

bool parse_common_flag(std::span<const std::string> args,
                       std::size_t& index,
                       std::string_view arg,
                       CommonFlagId id,
                       CommonOptionValues& values,
                       std::string& error) {
    switch (id) {
    case CommonFlagId::connections:
        return parse_connections_flag(args, index, arg, values, error);
    case CommonFlagId::rate_limit:
        return parse_rate_limit_flag(args, index, arg, values, error);
    case CommonFlagId::sha256:
        return parse_sha256(args, index, arg, values, error);
    case CommonFlagId::user_agent:
        return parse_user_agent(args, index, arg, values, error);
    case CommonFlagId::header:
        return parse_header(args, index, arg, values, error);
    case CommonFlagId::referer:
        return parse_referer(args, index, arg, values, error);
    case CommonFlagId::cookie:
        return parse_cookie(args, index, arg, values, error);
    case CommonFlagId::proxy:
        return parse_proxy(args, index, arg, values, error);
    }
    return false; // unreachable: the switch covers every CommonFlagId value
}

} // namespace flowget::cli
