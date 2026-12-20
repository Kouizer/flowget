#include <flowget/secret_mask.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>

namespace flowget {
namespace {

std::string ascii_lower(std::string_view text) {
    std::string result{text};
    for (char& character : result) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return result;
}

// The request header names whose values must never reach a log line (S8d D3).
constexpr std::array<std::string_view, 6> kSensitiveHeaders = {
    "authorization", "proxy-authorization", "cookie", "set-cookie", "x-api-key", "x-auth-token"};

// End of the authority component (host[:port]) inside `url`, starting after the scheme separator.
std::size_t authority_end(std::string_view url, std::size_t authority_start) {
    const std::size_t found = url.find_first_of("/?#", authority_start);
    return found == std::string_view::npos ? url.size() : found;
}

// Characters that end an embedded URL token in free text. Whitespace and quotes/brackets around a
// URL in an error line are prose, not part of the address.
bool ends_url_token(unsigned char character) {
    return character <= 0x20 || character == '"' || character == '\'' || character == '<' ||
           character == '>' || character == '`';
}

bool is_header_token_char(unsigned char character) {
    if ((character >= '0' && character <= '9') || (character >= 'a' && character <= 'z') ||
        (character >= 'A' && character <= 'Z')) {
        return true;
    }
    switch (character) {
    case '!':
    case '#':
    case '$':
    case '%':
    case '&':
    case '\'':
    case '*':
    case '+':
    case '-':
    case '.':
    case '^':
    case '_':
    case '`':
    case '|':
    case '~':
        return true;
    default:
        return false;
    }
}

bool is_header_boundary(unsigned char character) {
    return character <= 0x20 || character == '(' || character == '[' || character == '{' ||
           character == '<' || character == ';' || character == ',' || character == '"' ||
           character == '\'';
}

} // namespace

bool is_sensitive_header(std::string_view name) {
    const std::string lowered = ascii_lower(name);
    return std::ranges::any_of(
        kSensitiveHeaders, [&lowered](std::string_view sensitive) { return lowered == sensitive; });
}

std::string mask_url_userinfo(std::string_view url) {
    const std::size_t scheme = url.find("://");
    if (scheme == std::string_view::npos) {
        return std::string{url};
    }
    const std::size_t authority_start = scheme + 3;
    const std::size_t end = authority_end(url, authority_start);
    // The last '@' inside the authority is the boundary between userinfo and host; an '@' in the
    // path or query is outside `end` and stays untouched.
    const std::size_t at = url.rfind('@', end);
    if (at == std::string_view::npos || at < authority_start) {
        return std::string{url};
    }

    std::string masked;
    masked.reserve(url.size());
    masked.append(url.substr(0, authority_start));
    masked.append("***");
    masked.append(url.substr(at));
    return masked;
}

std::string mask_url_query(std::string_view url) {
    const std::size_t question = url.find('?');
    if (question == std::string_view::npos) {
        return std::string{url};
    }
    // A '?' after '#' is part of the fragment, not a query.
    const std::size_t hash = url.find('#');
    if (hash != std::string_view::npos && hash < question) {
        return std::string{url};
    }
    const std::size_t query_end = hash == std::string_view::npos ? url.size() : hash;
    if (query_end == question + 1) {
        return std::string{url};
    }

    std::string masked;
    masked.reserve(url.size());
    masked.append(url.substr(0, question + 1));
    std::size_t position = question + 1;
    while (position < query_end) {
        std::size_t separator = position;
        while (separator < query_end && url[separator] != '&' && url[separator] != ';') {
            ++separator;
        }
        const std::string_view pair = url.substr(position, separator - position);
        const std::size_t equals = pair.find('=');
        if (equals == std::string_view::npos) {
            masked.append(pair);
        } else {
            masked.append(pair.substr(0, equals + 1));
            masked.append("***");
        }
        if (separator < query_end) {
            masked.push_back(url[separator]);
            position = separator + 1;
        } else {
            position = separator;
        }
    }
    masked.append(url.substr(query_end));
    return masked;
}

std::string mask_urls_in_text(std::string_view text) {
    std::string masked;
    masked.reserve(text.size());
    std::size_t cursor = 0;
    while (cursor < text.size()) {
        const std::size_t scheme = text.find("://", cursor);
        if (scheme == std::string_view::npos) {
            masked.append(text.substr(cursor));
            break;
        }
        // The scheme name before "://" is copied untouched; the URL token starts at the separator
        // so the two masking helpers see an ordinary "://..." string.
        masked.append(text.substr(cursor, scheme - cursor));
        std::size_t end = scheme;
        while (end < text.size() && !ends_url_token(static_cast<unsigned char>(text[end]))) {
            ++end;
        }
        masked.append(mask_url_query(mask_url_userinfo(text.substr(scheme, end - scheme))));
        cursor = end;
    }
    return masked;
}

std::string mask_sensitive_headers_in_text(std::string_view text) {
    std::string masked;
    masked.reserve(text.size());
    std::size_t cursor = 0;
    while (cursor < text.size()) {
        const unsigned char current = static_cast<unsigned char>(text[cursor]);
        const bool at_boundary =
            cursor == 0 || is_header_boundary(static_cast<unsigned char>(text[cursor - 1]));
        if (!is_header_token_char(current) || !at_boundary) {
            masked.push_back(text[cursor]);
            ++cursor;
            continue;
        }
        std::size_t token_end = cursor;
        while (token_end < text.size() &&
               is_header_token_char(static_cast<unsigned char>(text[token_end]))) {
            ++token_end;
        }
        const std::string_view name = text.substr(cursor, token_end - cursor);
        if (!is_sensitive_header(name)) {
            masked.append(text.substr(cursor, token_end - cursor));
            cursor = token_end;
            continue;
        }
        std::size_t colon = token_end;
        while (colon < text.size() && (text[colon] == ' ' || text[colon] == '\t')) {
            ++colon;
        }
        if (colon >= text.size() || text[colon] != ':') {
            masked.append(text.substr(cursor, token_end - cursor));
            cursor = token_end;
            continue;
        }
        std::size_t value = colon + 1;
        while (value < text.size() && (text[value] == ' ' || text[value] == '\t')) {
            ++value;
        }
        masked.append(text.substr(cursor, value - cursor));
        masked.append("***");
        // Everything to the end of the line is the header value; keep the line break.
        cursor = value;
        while (cursor < text.size() && text[cursor] != '\r' && text[cursor] != '\n') {
            ++cursor;
        }
    }
    return masked;
}

} // namespace flowget
