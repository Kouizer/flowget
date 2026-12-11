#include "get_args.h"

#include <flowget/hash_verifier.h>
#include <flowget/segment_planner.h>

#include "arg_values.h"
#include "get_switch_arg.h"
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

} // namespace

GetParseResult parse_get_args(const std::vector<std::string>& args) {
    GetParseResult result;
    flowget::DownloadOptions& options = result.args.options;
    std::string url;

    const auto fail = [&result](std::string message, bool show_usage) {
        result.error = std::move(message);
        result.show_usage = show_usage;
        return std::move(result);
    };

    for (std::size_t index = 2; index < args.size(); ++index) {
        const std::string_view arg = args[index];
        const auto next_value = [&](std::string& target) {
            if (index + 1 >= args.size()) {
                return false;
            }
            target = args[++index];
            return true;
        };
        const auto missing_value = [&arg]() { return "missing value after " + std::string{arg}; };

        if (arg == "-h" || arg == "--help") {
            // Handled as an argument token, not as a pre-scan: `-o --help` still names an output
            // file called "--help", which is the pre-S8a behaviour.
            result.ok = true;
            result.help = true;
            return result;
        }

        if (arg == "-o" || arg == "--output") {
            if (!next_value(options.output_path)) {
                return fail(missing_value(), false);
            }
        } else if (arg == "--connections") {
            std::string value;
            if (!next_value(value)) {
                return fail(missing_value(), false);
            }
            if (!parse_connections(value, options.connections)) {
                return fail("--connections expects an integer between 1 and 64", false);
            }
        } else if (flowget::cli::apply_get_switch(arg, options.resume, options.dynamic_split)) {
            continue;
        } else if (arg == "--rate-limit") {
            std::string value;
            if (!next_value(value)) {
                return fail(missing_value(), false);
            }
            std::uint64_t rate = 0;
            if (!flowget::cli::parse_rate_limit(value, rate)) {
                return fail("--rate-limit expects bytes per second with an optional K, M or G "
                            "suffix (e.g. 512K, 2M; 0 = unlimited)",
                            false);
            }
            // 0 means unlimited; the engine treats a null limiter as "no limiting".
            options.rate_limiter =
                rate == 0 ? nullptr : std::make_shared<flowget::RateLimiter>(rate);
        } else if (arg == "--sha256") {
            std::string value;
            if (!next_value(value)) {
                return fail(missing_value(), false);
            }
            const std::optional<std::string> normalized = flowget::normalize_sha256_hex(value);
            if (!normalized.has_value()) {
                return fail("--sha256 expects exactly 64 hexadecimal characters", false);
            }
            options.expected_sha256 = *normalized;
        } else if (arg == "--user-agent") {
            if (!next_value(options.user_agent)) {
                return fail(missing_value(), false);
            }
        } else if (arg == "--header") {
            std::string header;
            if (!next_value(header)) {
                return fail(missing_value(), false);
            }
            if (!add_header(options.headers, header)) {
                return fail("--header expects \"Name: value\"", false);
            }
        } else if (!arg.empty() && arg.front() == '-') {
            return fail("unknown option " + std::string{arg}, false);
        } else if (url.empty()) {
            url = arg;
        } else {
            return fail("only one URL is accepted per invocation", false);
        }
    }

    if (url.empty() || options.output_path.empty()) {
        return fail("get requires a URL and -o <file>", true);
    }

    result.args.url = std::move(url);
    result.ok = true;
    return result;
}

} // namespace flowget::cli
