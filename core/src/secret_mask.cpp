#include <flowget/secret_mask.h>

#include <string>
#include <string_view>

namespace flowget {

// S8d step 1 placeholder: the tests are written first and fail until step 2 implements the masking.
bool is_sensitive_header(std::string_view /*name*/) {
    return false;
}

std::string mask_url_userinfo(std::string_view url) {
    return std::string{url};
}

std::string mask_urls_in_text(std::string_view text) {
    return std::string{text};
}

} // namespace flowget
