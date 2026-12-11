#include <flowget/hash_verifier.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace flowget {

// S8c step 1 stub: the interface and the tests exist, the behaviour does not yet. Every call
// returns "not implemented" so the tests fail for the right reason.
std::optional<std::string> normalize_sha256_hex(std::string_view /*text*/) {
    return std::nullopt;
}

HashVerifier::HashVerifier(std::string normalized_expected)
    : expected_(std::move(normalized_expected)) {}

void HashVerifier::update(const void* /*data*/, std::size_t /*size*/) {}

VerifyOutcome HashVerifier::finish() {
    return {};
}

VerifyResult verify_file_sha256(const std::string& /*path_utf8*/,
                                const std::string& /*expected_hex*/,
                                const std::atomic<bool>* /*cancel*/,
                                std::int64_t* bytes_read) {
    if (bytes_read != nullptr) {
        *bytes_read = 0;
    }
    return {};
}

} // namespace flowget
