#ifndef FLOWGET_PROXY_URL_H
#define FLOWGET_PROXY_URL_H

#include <array>
#include <string_view>

namespace flowget {

// Validates a proxy URL for `get --proxy`, `probe --proxy` and per-job/global settings.
//
// The empty string is valid and means "no proxy", which is libcurl's explicit way of ignoring
// http_proxy, https_proxy and NO_PROXY. Otherwise the value must name a scheme libcurl knows how to
// route through and a non-empty host part: the six spellings below, then something that is not a
// path separator. A missing scheme ("127.0.0.1:8080") or any other scheme ("ftp://...") is rejected
// before a request is issued (S8d D1).
inline bool is_valid_proxy_url(std::string_view value) {
    if (value.empty()) {
        return true;
    }
    constexpr std::array<std::string_view, 6> kSchemes = {
        "http://", "https://", "socks5://", "socks5h://", "socks4://", "socks4a://"};
    for (const std::string_view scheme : kSchemes) {
        if (value.starts_with(scheme)) {
            const std::string_view host = value.substr(scheme.size());
            return !host.empty() && host.front() != '/';
        }
    }
    return false;
}

} // namespace flowget

#endif /* FLOWGET_PROXY_URL_H */
