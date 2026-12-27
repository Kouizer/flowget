#include <flowget/sha256.h>

#include "soak/soak_content.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace flowget::soak {
namespace {

TEST(SoakContent, AnyRangeMatchesTheFullFile) {
    constexpr std::uint64_t kFileId = 0x123456789abcdefULL;
    constexpr std::uint64_t kSize = 5003;
    const std::string full = content_bytes(kFileId, 0, kSize);
    ASSERT_EQ(full.size(), kSize);

    struct Range {
        std::uint64_t offset;
        std::uint64_t length;
    };

    const std::vector<Range> ranges = {
        {0, 0},
        {0, 1},
        {0, 64},
        {1, 63},
        {63, 2},
        {64, 64},
        {100, 777},
        {4096, 1},
        {4095, 70},
        {kSize - 1, 1},
        {kSize - 100, 100},
        {17, kSize - 17},
    };
    for (const Range& range : ranges) {
        const std::string piece = content_bytes(kFileId, range.offset, range.length);
        ASSERT_EQ(piece.size(), range.length);
        EXPECT_EQ(piece,
                  full.substr(static_cast<std::size_t>(range.offset),
                              static_cast<std::size_t>(range.length)))
            << "offset=" << range.offset << " length=" << range.length;
    }
}

TEST(SoakContent, UnionOfRandomRangesRebuildsTheFile) {
    constexpr std::uint64_t kFileId = 77;
    constexpr std::uint64_t kSize = 3000;
    const std::string full = content_bytes(kFileId, 0, kSize);
    std::string rebuilt(kSize, '\0');
    std::uint64_t state = 0x9e3779b97f4a7c15ULL;
    std::uint64_t cursor = 0;
    while (cursor < kSize) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        const std::uint64_t remaining = kSize - cursor;
        const std::uint64_t length = std::min<std::uint64_t>(1U + (state >> 33U) % 211U, remaining);
        const std::string piece = content_bytes(kFileId, cursor, length);
        rebuilt.replace(static_cast<std::size_t>(cursor), piece.size(), piece);
        cursor += length;
    }
    EXPECT_EQ(rebuilt, full);
}

TEST(SoakContent, DifferentFileIdsProduceDifferentBytes) {
    EXPECT_NE(content_bytes(1, 0, 256), content_bytes(2, 0, 256));
    EXPECT_NE(content_bytes(1, 64, 64), content_bytes(1, 128, 64));
    EXPECT_EQ(content_bytes(9, 10, 100), content_bytes(9, 10, 100));
}

TEST(SoakContent, ExpectedSha256MatchesOneShotHashOfTheGenerator) {
    constexpr std::uint64_t kFileId = 4242;
    constexpr std::uint64_t kSize = 70000;
    const std::string full = content_bytes(kFileId, 0, kSize);
    EXPECT_EQ(expected_sha256_hex(kFileId, kSize),
              flowget::Sha256::hex_digest(full.data(), full.size()));
    EXPECT_EQ(expected_sha256_hex(kFileId, kSize).size(), 64U);
}

TEST(SoakContent, FileSha256MatchesExpectedAndMissingFileIsEmpty) {
    test::TempDir temp_dir;
    const std::uint64_t file_id = 123;
    const std::uint64_t size = 8193;
    const std::filesystem::path path = temp_dir.path() / "soak_file.bin";
    const std::string bytes = content_bytes(file_id, 0, size);
    {
        std::ofstream output(path, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    EXPECT_EQ(file_sha256_hex(path), expected_sha256_hex(file_id, size));
    EXPECT_TRUE(file_sha256_hex(temp_dir.path() / "missing.bin").empty());
}

} // namespace
} // namespace flowget::soak
