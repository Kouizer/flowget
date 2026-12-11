// S8c HashVerifier: normalisation, known NIST vectors, chunk-boundary independence, and the file
// verifier (match/mismatch, cancellation, missing file, non-ASCII path).

#include <flowget/hash_verifier.h>
#include <flowget/sha256.h>

#include "support/temp_dir.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace {

using flowget::HashVerifier;
using flowget::normalize_sha256_hex;
using flowget::Sha256;
using flowget::VerifyOutcome;
using flowget::VerifyResult;
using flowget::VerifyStatus;
using flowget::verify_file_sha256;
using flowget::test::TempDir;

constexpr const char* kEmptyDigest =
    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
constexpr const char* kAbcDigest =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr const char* kMillionADigest =
    "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";

std::string digest_of(std::string_view text) {
    return Sha256::hex_digest(text.data(), text.size());
}

VerifyOutcome verify_text(std::string_view text, std::string_view expected) {
    const std::optional<std::string> normalised = normalize_sha256_hex(expected);
    EXPECT_TRUE(normalised.has_value()) << expected;
    HashVerifier verifier{normalised.value_or(std::string{})};
    verifier.update(text.data(), text.size());
    return verifier.finish();
}

std::filesystem::path from_utf8(std::string_view utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

void write_file(const std::filesystem::path& path, std::string_view contents) {
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}

std::string read_file(const std::string& utf8_path) {
    std::ifstream file{from_utf8(utf8_path), std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

TEST(HashVerifier, Sha256KnownVectors) {
    // Empty, "abc" and the FIPS 180-2 one-million-'a' vector.
    EXPECT_TRUE(verify_text("", kEmptyDigest).matches);
    EXPECT_TRUE(verify_text("abc", kAbcDigest).matches);
    EXPECT_TRUE(verify_text(std::string(1000U * 1000U, 'a'), kMillionADigest).matches);
}

TEST(HashVerifier, ChunkingDoesNotChangeTheDigest) {
    // Deterministic xorshift payload; the split points are drawn from a fixed-seed LCG so a failure
    // is reproducible without printing the payload.
    std::string payload(256U * 1024U, '\0');
    std::uint64_t state = 0x9e3779b97f4a7c15ULL;
    for (char& byte : payload) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        byte = static_cast<char>(state & 0xFFU);
    }
    const std::string expected = digest_of(payload);

    std::uint64_t random = 0x2545f4914f6cdd1dULL;
    for (int round = 0; round < 200; ++round) {
        HashVerifier verifier{expected};
        std::size_t offset = 0;
        while (offset < payload.size()) {
            random ^= random << 13;
            random ^= random >> 7;
            random ^= random << 17;
            const std::size_t remaining = payload.size() - offset;
            const std::size_t chunk = 1U + static_cast<std::size_t>(random % remaining);
            verifier.update(payload.data() + offset, chunk);
            offset += chunk;
        }
        const VerifyOutcome outcome = verifier.finish();
        ASSERT_TRUE(outcome.ok) << "round " << round;
        ASSERT_TRUE(outcome.matches) << "round " << round;
        ASSERT_EQ(outcome.actual_hex, expected);
    }
}

TEST(HashVerifier, NormalizeAcceptsBothCasesAndRejectsGarbage) {
    const std::string upper =
        "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
    EXPECT_EQ(normalize_sha256_hex(upper), std::string{kAbcDigest});

    // Exactly 63/65 digits, surrounding whitespace, a prefix, and a non-hex letter.
    EXPECT_FALSE(normalize_sha256_hex(std::string(63, 'a')).has_value());
    EXPECT_FALSE(normalize_sha256_hex(std::string(65, 'a')).has_value());
    EXPECT_FALSE(normalize_sha256_hex(" " + std::string{63, 'a'}).has_value());
    EXPECT_FALSE(normalize_sha256_hex(std::string{"0x"} + std::string{62, 'a'}).has_value());
    EXPECT_FALSE(normalize_sha256_hex(std::string(63, 'a') + "z").has_value());
    EXPECT_FALSE(normalize_sha256_hex("").has_value());
}

TEST(HashVerifier, VerifyFileMatchesAndMismatches) {
    const TempDir temp;
    const std::string payload = "hash verifier file payload";
    const std::filesystem::path path = temp.path() / "payload.bin";
    write_file(path, payload);
    const std::string expected = digest_of(payload);

    std::int64_t bytes_read = -1;
    VerifyResult result = verify_file_sha256(to_utf8(path), expected, nullptr, &bytes_read);
    EXPECT_EQ(result.status, VerifyStatus::match);
    EXPECT_EQ(result.actual_hex, expected);
    EXPECT_EQ(bytes_read, static_cast<std::int64_t>(payload.size()));

    // Same size, one byte different: the digest must change.
    std::string corrupted = payload;
    corrupted[corrupted.size() / 2] ^= 0x01;
    write_file(path, corrupted);

    bytes_read = -1;
    result = verify_file_sha256(to_utf8(path), expected, nullptr, &bytes_read);
    EXPECT_EQ(result.status, VerifyStatus::mismatch);
    EXPECT_EQ(result.actual_hex, digest_of(corrupted));
    EXPECT_EQ(bytes_read, static_cast<std::int64_t>(corrupted.size()));
}

TEST(HashVerifier, VerifyFileHonoursCancelAndMissingFile) {
    const TempDir temp;
    const std::string payload(4U * 1024U * 1024U, 'x');
    const std::filesystem::path path = temp.path() / "cancelled.bin";
    write_file(path, payload);

    // Already cancelled: the file must not even be opened/hashed.
    std::atomic<bool> cancel{true};
    std::int64_t bytes_read = -1;
    VerifyResult result =
        verify_file_sha256(to_utf8(path), digest_of(payload), &cancel, &bytes_read);
    EXPECT_EQ(result.status, VerifyStatus::cancelled);
    EXPECT_EQ(bytes_read, 0);

    cancel = false;
    result = verify_file_sha256(to_utf8(temp.path() / "missing.bin"), digest_of(payload), nullptr,
                                &bytes_read);
    EXPECT_EQ(result.status, VerifyStatus::io);
    EXPECT_FALSE(result.message.empty());
}

TEST(HashVerifier, VerifyFileWorksWithNonAsciiPath) {
    // Turkish, CJK and an emoji in one name: on Windows a narrow std::string path would be
    // interpreted in the ANSI code page and open a different file (S3 decision).
    const TempDir temp;
    const std::filesystem::path path =
        temp.path() / from_utf8("ölçü-\u6d4b\u8bd5-\U0001F4E5.bin");
    const std::string payload = "non-ascii path payload";
    write_file(path, payload);

    const std::string expected = digest_of(payload);
    std::int64_t bytes_read = 0;
    const VerifyResult result =
        verify_file_sha256(to_utf8(path), expected, nullptr, &bytes_read);
    EXPECT_EQ(result.status, VerifyStatus::match);
    EXPECT_EQ(result.actual_hex, expected);
    EXPECT_EQ(bytes_read, static_cast<std::int64_t>(payload.size()));
}

} // namespace
