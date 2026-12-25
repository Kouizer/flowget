#include "support/crash_snapshot.h"

#include "support/temp_dir.h"

#include <array>
#include <filesystem>
#include <system_error>

namespace flowget::test {

namespace {

std::string append_suffix(const std::string& path, const char* suffix) {
    return path + suffix;
}

bool copy_one(const std::string& source, const std::string& dest, std::string& error) {
    std::error_code ec;
    const std::filesystem::path source_path = path_from_utf8(source);
    const std::filesystem::path dest_path = path_from_utf8(dest);
    if (!std::filesystem::exists(source_path, ec)) {
        ec.clear();
        std::filesystem::remove(dest_path, ec);
        return true;
    }
    std::filesystem::copy_file(
        source_path, dest_path, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        error = "copy " + source + " -> " + dest + " failed: " + ec.message();
        return false;
    }
    return true;
}

} // namespace

SnapshotResult copy_database_snapshot(const std::string& source_db_utf8,
                                      const std::string& dest_db_utf8) {
    SnapshotResult result;
    std::error_code ec;
    const std::filesystem::path source_path = path_from_utf8(source_db_utf8);
    const std::filesystem::path dest_path = path_from_utf8(dest_db_utf8);
    std::filesystem::create_directories(dest_path.parent_path(), ec);
    if (ec) {
        result.error = "create snapshot directory failed: " + ec.message();
        return result;
    }
    if (!std::filesystem::exists(source_path, ec)) {
        result.error = "source database does not exist: " + source_db_utf8;
        return result;
    }
    constexpr std::array<const char*, 3> kSuffixes = {"", "-wal", "-shm"};
    for (const char* suffix : kSuffixes) {
        if (!copy_one(append_suffix(source_db_utf8, suffix),
                      append_suffix(dest_db_utf8, suffix),
                      result.error)) {
            return result;
        }
    }
    result.ok = true;
    return result;
}

} // namespace flowget::test
