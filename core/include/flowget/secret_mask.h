#ifndef FLOWGET_SECRET_MASK_H
#define FLOWGET_SECRET_MASK_H

#include <string>
#include <string_view>

namespace flowget {

// True for request header names whose value must never be printed: authorization,
// proxy-authorization, cookie, set-cookie, x-api-key, x-auth-token. ASCII case-insensitive.
[[nodiscard]] bool is_sensitive_header(std::string_view name);

// "scheme://user:password@host/..." -> "scheme://***@host/...". A URL without userinfo (or without
// a scheme separator) is returned unchanged, so a path that contains '@' is not mangled.
[[nodiscard]] std::string mask_url_userinfo(std::string_view url);

// Applies the userinfo masking above to every embedded URL in free text (error messages).
[[nodiscard]] std::string mask_urls_in_text(std::string_view text);

} // namespace flowget

#endif /* FLOWGET_SECRET_MASK_H */
