#ifndef FLOWGET_HASH_VERIFIER_H
#define FLOWGET_HASH_VERIFIER_H

#include <flowget/sha256.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace flowget {

// Accepts exactly 64 hexadecimal digits (upper or lower case) and returns the lowercase form.
// Anything else - a shorter/longer string, surrounding spaces, a "0x" prefix, a non-hex character -
// is rejected with std::nullopt. A caller that needs to compare digests therefore normalises once
// and never has to think about case again.
std::optional<std::string> normalize_sha256_hex(std::string_view text);

// Result of a streaming hash. `ok` is false when the underlying Sha256 failed (allocation or
// libcrypto error); `matches` is only ever true when the hash completed and the digest equals the
// normalised expectation.
struct VerifyOutcome {
    bool ok = false;
    bool matches = false;
    std::string actual_hex;
};

// Wraps Sha256 for the post-download gate (S8c). The expected digest must already be normalised
// (lowercase, 64 hex digits); Downloader does that before constructing the verifier.
class HashVerifier {
public:
    explicit HashVerifier(std::string normalized_expected);

    void update(const void* data, std::size_t size);

    // Finalises the stream. Never throws; a failed Sha256 is reported through `ok`.
    VerifyOutcome finish();

private:
    std::string expected_;
    Sha256 hasher_;
};

enum class VerifyStatus {
    match,
    mismatch,
    cancelled,
    io,
};

struct VerifyResult {
    VerifyStatus status = VerifyStatus::io;
    std::string actual_hex;
    // Human-readable reason for `io`; empty for the other statuses.
    std::string message;
};

// Reads `path_utf8` from start to end in 1 MiB blocks and hashes it. `cancel` is checked before
// every block, so a Ctrl+C during verification stops promptly (`cancelled`, file untouched). The
// UTF-8 path is converted by the storage layer, so non-ASCII names work on Windows too. A missing
// or unreadable file is `io` with a message. `bytes_read` (optional) receives the bytes consumed.
VerifyResult verify_file_sha256(const std::string& path_utf8,
                                const std::string& expected_hex,
                                const std::atomic<bool>* cancel,
                                std::int64_t* bytes_read);

} // namespace flowget

#endif /* FLOWGET_HASH_VERIFIER_H */
