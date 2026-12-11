#include <flowget/hash_verifier.h>
#include <flowget/storage.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flowget {
namespace {

constexpr std::size_t kSha256HexLength = 64;
constexpr std::size_t kVerifyBlockSize = std::size_t{1} << 20;

char lowercase_hex(char character) {
    if (character >= 'A' && character <= 'F') {
        return static_cast<char>(character - 'A' + 'a');
    }
    return character;
}

bool is_lowercase_hex(char character) {
    return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
}

bool cancel_requested(const std::atomic<bool>* cancel) {
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

std::string storage_reason(const StorageResult& result) {
    return result.message.empty() ? storage_error_name(result.error) : result.message;
}

VerifyResult io_failure(std::string message) {
    VerifyResult result;
    result.status = VerifyStatus::io;
    result.message = std::move(message);
    return result;
}

VerifyResult cancelled_result(std::int64_t read_total, std::int64_t* bytes_read) {
    if (bytes_read != nullptr) {
        *bytes_read = read_total;
    }
    VerifyResult result;
    result.status = VerifyStatus::cancelled;
    return result;
}

// Reads the already-open file from start to end and hashes it. Split from the public entry point so
// the storage/error checks and the block loop each stay small enough for the clang-tidy gate.
VerifyResult hash_stream(IStorage& storage,
                         FileOffset size,
                         const std::string& path_utf8,
                         const std::string& expected_hex,
                         const std::atomic<bool>* cancel,
                         std::int64_t* bytes_read) {
    HashVerifier verifier{expected_hex};
    std::vector<std::byte> buffer(kVerifyBlockSize);
    FileOffset offset = 0;
    std::int64_t read_total = 0;
    while (offset < size) {
        if (cancel_requested(cancel)) {
            return cancelled_result(read_total, bytes_read);
        }
        const auto remaining = static_cast<std::size_t>(size - offset);
        const std::size_t chunk = std::min(kVerifyBlockSize, remaining);
        std::size_t read = 0;
        const StorageResult result = storage.read_at(offset, buffer.data(), chunk, read);
        if (!result.ok() || read != chunk) {
            if (bytes_read != nullptr) {
                *bytes_read = read_total;
            }
            return io_failure("cannot read \"" + path_utf8 + "\": " + storage_reason(result));
        }
        verifier.update(buffer.data(), read);
        offset += static_cast<FileOffset>(read);
        read_total += static_cast<std::int64_t>(read);
    }

    const VerifyOutcome outcome = verifier.finish();
    VerifyResult result;
    result.actual_hex = outcome.actual_hex;
    if (!outcome.ok) {
        result.status = VerifyStatus::io;
        result.message = "the SHA-256 calculation failed for \"" + path_utf8 + "\"";
        return result;
    }
    result.status = outcome.matches ? VerifyStatus::match : VerifyStatus::mismatch;
    if (bytes_read != nullptr) {
        *bytes_read = read_total;
    }
    return result;
}

} // namespace

std::optional<std::string> normalize_sha256_hex(std::string_view text) {
    if (text.size() != kSha256HexLength) {
        return std::nullopt;
    }
    std::string normalized;
    normalized.reserve(kSha256HexLength);
    for (const char character : text) {
        const char lowered = lowercase_hex(character);
        if (!is_lowercase_hex(lowered)) {
            return std::nullopt;
        }
        normalized.push_back(lowered);
    }
    return normalized;
}

HashVerifier::HashVerifier(std::string normalized_expected)
    : expected_(std::move(normalized_expected)) {}

void HashVerifier::update(const void* data, std::size_t size) {
    hasher_.update(data, size);
}

VerifyOutcome HashVerifier::finish() {
    VerifyOutcome outcome;
    outcome.actual_hex = hasher_.hex_digest();
    outcome.ok = hasher_.ok() && outcome.actual_hex.size() == kSha256HexLength;
    outcome.matches = outcome.ok && outcome.actual_hex == expected_;
    return outcome;
}

VerifyResult verify_file_sha256(const std::string& path_utf8,
                                const std::string& expected_hex,
                                const std::atomic<bool>* cancel,
                                std::int64_t* bytes_read) {
    if (bytes_read != nullptr) {
        *bytes_read = 0;
    }
    if (cancel_requested(cancel)) {
        return cancelled_result(0, bytes_read);
    }

    // The storage layer owns the UTF-8 -> UTF-16 conversion (Windows) and opens the file with
    // FILE_SHARE_READ|WRITE|DELETE, so verification never blocks a concurrent replacement.
    const std::unique_ptr<IStorage> storage = make_platform_storage();
    const StorageResult opened = storage->open(path_utf8, OpenMode::read_only);
    if (!opened.ok()) {
        return io_failure("cannot open \"" + path_utf8 + "\": " + storage_reason(opened));
    }

    FileOffset size = 0;
    const StorageResult sized = storage->size(size);
    if (!sized.ok()) {
        return io_failure("cannot query the size of \"" + path_utf8 +
                          "\": " + storage_reason(sized));
    }
    if (size < 0) {
        return io_failure("\"" + path_utf8 + "\" has an invalid size");
    }
    return hash_stream(*storage, size, path_utf8, expected_hex, cancel, bytes_read);
}

} // namespace flowget
