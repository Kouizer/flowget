#ifndef FLOWGET_CLI_ARG_VALUES_H
#define FLOWGET_CLI_ARG_VALUES_H

#include <cctype>
#include <map>
#include <string>
#include <string_view>

namespace flowget::cli {

// Shared value helpers for the `get` and `probe` argument parsers. Both accept
// `--header "Name: value"` and trim the same way, so the spelling rules live in one place.

inline std::string_view trim(std::string_view text) {
    const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
    while (!text.empty() && is_space(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return text;
}

// Accepts `Name: value` (the space is optional, like an HTTP header) and stores the trimmed value.
// Returns false when there is no colon or the name is empty; the map is left untouched then.
inline bool add_header(std::map<std::string, std::string>& headers, std::string_view header) {
    const std::size_t colon = header.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    const std::string_view name = trim(header.substr(0, colon));
    if (name.empty()) {
        return false;
    }
    headers[std::string{name}] = std::string{trim(header.substr(colon + 1))};
    return true;
}

} // namespace flowget::cli

#endif /* FLOWGET_CLI_ARG_VALUES_H */
