#include "probe_args.h"

#include "arg_values.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace flowget::cli {

ProbeParseResult parse_probe_args(const std::vector<std::string>& args) {
    ProbeParseResult result;
    flowget::ProbeOptions& options = result.args.options;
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
            result.ok = true;
            result.help = true;
            return result;
        }

        if (arg == "--user-agent") {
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

    if (url.empty()) {
        return fail("probe requires a URL", true);
    }

    result.args.url = std::move(url);
    result.ok = true;
    return result;
}

} // namespace flowget::cli
