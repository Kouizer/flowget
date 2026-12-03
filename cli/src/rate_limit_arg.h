#ifndef FLOWGET_CLI_RATE_LIMIT_ARG_H
#define FLOWGET_CLI_RATE_LIMIT_ARG_H

#include <charconv>
#include <cstdint>
#include <limits>
#include <string_view>
#include <system_error>

namespace flowget::cli {

// Parses the value of `get --rate-limit`: a decimal byte rate with an optional single K, M or G
// suffix (1024-based, case-insensitive). `0` (and `0K`, ...) means unlimited and parses to 0.
//
// Anything else is rejected and `bytes_per_second` is left untouched: empty input, a suffix without
// a number, a sign, a decimal point, whitespace anywhere, a second or unsupported suffix, other
// characters, and a value that overflows uint64 either before or after the suffix multiplier.
// Leading zeros are accepted ("007" is 7).
inline bool parse_rate_limit(std::string_view text, std::uint64_t& bytes_per_second) {
    if (text.empty()) {
        return false;
    }

    std::uint64_t multiplier = 1;
    const char last = text.back();
    if (last == 'K' || last == 'k') {
        multiplier = 1024ULL;
        text.remove_suffix(1);
    } else if (last == 'M' || last == 'm') {
        multiplier = 1024ULL * 1024ULL;
        text.remove_suffix(1);
    } else if (last == 'G' || last == 'g') {
        multiplier = 1024ULL * 1024ULL * 1024ULL;
        text.remove_suffix(1);
    }
    if (text.empty()) {
        return false;
    }

    std::uint64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        return false;
    }
    if (value > std::numeric_limits<std::uint64_t>::max() / multiplier) {
        return false;
    }
    bytes_per_second = value * multiplier;
    return true;
}

} // namespace flowget::cli

#endif /* FLOWGET_CLI_RATE_LIMIT_ARG_H */
