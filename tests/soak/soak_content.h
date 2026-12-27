#ifndef FLOWGET_SOAK_CONTENT_H
#define FLOWGET_SOAK_CONTENT_H

#include <cstdint>
#include <filesystem>
#include <string>

namespace flowget::soak {

// Deterministic counter-mode PRNG content for soak jobs. A byte depends only on (file_id, offset),
// so any Range can be generated on demand without storing the file and independently of request
// order, chunking or which process serves it.
std::string content_bytes(std::uint64_t file_id, std::uint64_t offset, std::uint64_t length);

// Expected SHA-256 (64 lowercase hex characters) of content_bytes(file_id, 0, size), computed from
// the same generator with a streaming hash.
std::string expected_sha256_hex(std::uint64_t file_id, std::uint64_t size);

// SHA-256 of a file on disk; empty string on an I/O error. Used by the harness to compare the
// finished download with expected_sha256_hex().
std::string file_sha256_hex(const std::filesystem::path& path);

} // namespace flowget::soak

#endif /* FLOWGET_SOAK_CONTENT_H */
