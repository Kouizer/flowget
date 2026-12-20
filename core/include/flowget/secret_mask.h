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

// "https://host/path?a=1&token=abc#frag" -> "https://host/path?a=***&token=***#frag".
// Every query value becomes "***"; keys, valueless flags, the path, userinfo and the fragment stay
// as they are. `?`/`&`/`;` delimit values; percent-encoded separators are data. A missing/empty
// query, or a '?' after '#' (inside the fragment), returns the URL unchanged (S9e, ADR-0009).
[[nodiscard]] std::string mask_url_query(std::string_view url);

// Applies both masks above to every embedded URL (scheme://...) in free text (error messages,
// log events). A '?' outside any URL is not treated as a query.
[[nodiscard]] std::string mask_urls_in_text(std::string_view text);

// Masks the value of every sensitive header found in free text:
// "Authorization: Bearer x" -> "Authorization: ***", "Cookie: a=1; b=2" -> "Cookie: ***". A header
// name is recognized ASCII case-insensitively at the start of the text or after whitespace or one
// of "( [ { < ; , \" '", followed by optional spaces/tabs and ':'. The value is replaced up to the
// end of its line (CR/LF are kept) regardless of ';' or ',' inside it, so a cookie value cannot
// leak after a separator. Names that are not sensitive, colon-less mentions and names embedded in
// a token/path are left unchanged.
[[nodiscard]] std::string mask_sensitive_headers_in_text(std::string_view text);

} // namespace flowget

#endif /* FLOWGET_SECRET_MASK_H */
