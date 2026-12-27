#include "soak/soak_content.h"

#include <flowget/sha256.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>

namespace flowget::soak {
namespace {

constexpr std::size_t kBlockSize = 64;
constexpr std::size_t kWordsPerBlock = kBlockSize / 8;
constexpr std::uint64_t kGolden = 0x9e3779b97f4a7c15ULL;
constexpr std::uint64_t kChunkSize = 1U << 20U;

std::uint64_t mix64(std::uint64_t value) {
    value ^= value >> 30U;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27U;
    value *= 0x94d049bb133111ebULL;
    value ^= value >> 31U;
    return value;
}

// Counter-mode block: the seed is a mixing of (file_id, block_index); each 64-bit word comes from a
// splitmix64 step, so a block is independent of every other block and of the block's position in
// a request.
std::array<std::byte, kBlockSize> make_block(std::uint64_t file_id, std::uint64_t block_index) {
    std::array<std::byte, kBlockSize> block{};
    std::uint64_t state = mix64(file_id * kGolden + block_index + 1U);
    for (std::size_t word_index = 0; word_index < kWordsPerBlock; ++word_index) {
        state += kGolden;
        const std::uint64_t word = mix64(state);
        for (std::size_t byte_index = 0; byte_index < 8; ++byte_index) {
            const auto shift = static_cast<unsigned>(byte_index * 8U);
            block[word_index * 8 + byte_index] = static_cast<std::byte>((word >> shift) & 0xffU);
        }
    }
    return block;
}

} // namespace

std::string content_bytes(std::uint64_t file_id, std::uint64_t offset, std::uint64_t length) {
    std::string result;
    if (length == 0) {
        return result;
    }
    const auto total = static_cast<std::size_t>(length);
    result.resize(total);
    std::uint64_t position = offset;
    std::size_t written = 0;
    while (written < total) {
        const std::uint64_t block_index = position / kBlockSize;
        const auto in_block = static_cast<std::size_t>(position % kBlockSize);
        const std::array<std::byte, kBlockSize> block = make_block(file_id, block_index);
        const std::size_t take = std::min(kBlockSize - in_block, total - written);
        std::memcpy(result.data() + written, block.data() + in_block, take);
        written += take;
        position += static_cast<std::uint64_t>(take);
    }
    return result;
}

std::string expected_sha256_hex(std::uint64_t file_id, std::uint64_t size) {
    flowget::Sha256 hasher;
    std::uint64_t offset = 0;
    while (offset < size) {
        const std::uint64_t take = std::min(kChunkSize, size - offset);
        const std::string chunk = content_bytes(file_id, offset, take);
        hasher.update(chunk.data(), chunk.size());
        offset += take;
    }
    return hasher.hex_digest();
}

std::string file_sha256_hex(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {};
    }
    flowget::Sha256 hasher;
    std::string buffer(kChunkSize, '\0');
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0) {
            hasher.update(buffer.data(), static_cast<std::size_t>(count));
        }
    }
    if (input.bad()) {
        return {};
    }
    return hasher.hex_digest();
}

} // namespace flowget::soak
