#ifndef FLOWGET_CLI_ARG_VALUES_H
#define FLOWGET_CLI_ARG_VALUES_H

#include <cctype>
#include <cstddef>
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

// HTTP header names are case-insensitive. `--header "referer: a"` and `--referer b` are the same
// header, so the later value replaces the earlier one instead of adding a second map entry. The
// caller's spelling is preserved for what goes on the wire (S8d D1).
inline bool header_name_equals(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        const auto as_unsigned = [](char character) {
            return static_cast<unsigned char>(character);
        };
        if (std::tolower(as_unsigned(left[index])) != std::tolower(as_unsigned(right[index]))) {
            return false;
        }
    }
    return true;
}

// Stores `name: value`, removing every earlier spelling of the same header first.
inline void set_header(std::map<std::string, std::string>& headers,
                       std::string_view name,
                       std::string_view value) {
    for (auto iterator = headers.begin(); iterator != headers.end();) {
        if (header_name_equals(iterator->first, name)) {
            iterator = headers.erase(iterator);
        } else {
            ++iterator;
        }
    }
    headers.emplace(std::string{name}, std::string{value});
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
    set_header(headers, name, trim(header.substr(colon + 1)));
    return true;
}

} // namespace flowget::cli

#endif /* FLOWGET_CLI_ARG_VALUES_H */
