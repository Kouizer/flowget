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

std::string mask_urls_in_text(std::string_view text) {
    std::string masked{text};
    std::size_t search = 0;
    while (true) {
        const std::size_t scheme = masked.find("://", search);
        if (scheme == std::string::npos) {
            break;
        }
        const std::size_t authority_start = scheme + 3;
        const std::size_t end = authority_end(masked, authority_start);
        const std::size_t at = masked.rfind('@', end);
        if (at != std::string::npos && at >= authority_start) {
            masked.replace(authority_start, at + 1 - authority_start, "***@");
            search = authority_start + 4; // past "***@"
        } else {
            search = authority_start;
        }
    }
    return masked;
}

} // namespace flowget
