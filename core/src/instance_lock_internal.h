#ifndef FLOWGET_SRC_INSTANCE_LOCK_INTERNAL_H
#define FLOWGET_SRC_INSTANCE_LOCK_INTERNAL_H

#include <flowget/instance_lock.h>

#include "download_util.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include "utf8_path.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// Helpers shared by the two platform implementations of InstanceLock. Not installed with the
// public headers.
namespace flowget::detail {

// <canonical(database path)>.lock. Returns an empty string and fills `error` on failure.
inline std::string lock_path_for_database(std::string_view utf8_db_path, std::string& error) {
    if (utf8_db_path.empty()) {
        error = "database path is empty";
        return {};
    }
    const std::filesystem::path path = path_from_utf8(std::string{utf8_db_path});
    if (path.empty()) {
        error = "database path is not valid UTF-8";
        return {};
    }
    std::error_code ec;
    const std::filesystem::path absolute = std::filesystem::absolute(path, ec);
    if (ec) {
        error = "cannot make database path absolute: " + ec.message();
        return {};
    }
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(absolute, ec);
    if (ec) {
        error = "cannot resolve database path: " + ec.message();
        return {};
    }
#ifdef _WIN32
    // Windows paths are case-insensitive: normalise so "A.DB" and "a.db" name one lock file.
    std::wstring lowered;
    std::string converted;
    const std::wstring native = canonical.native();
    if (!native.empty()) {
        const int length = static_cast<int>(native.size());
        lowered.resize(native.size());
        if (::LCMapStringEx(LOCALE_NAME_INVARIANT,
                            LCMAP_LOWERCASE,
                            native.data(),
                            length,
                            lowered.data(),
                            length,
                            nullptr,
                            nullptr,
                            0) == 0) {
            error = "cannot normalise database path case";
            return {};
        }
    }
    lowered += L".lock";
    converted = wide_to_utf8(lowered);
    if (converted.empty()) {
        error = "cannot encode lock path";
        return {};
    }
    return converted;
#else
    return canonical.native() + ".lock";
#endif
}

// Parses the first line of the lock file content ("pid\n"). Returns 0 when the content is not a
// positive decimal integer.
inline std::int64_t parse_owner_pid(std::string_view content) {
    std::size_t begin = 0;
    while (begin < content.size() && (content[begin] == ' ' || content[begin] == '\t')) {
        ++begin;
    }
    std::size_t end = begin;
    while (end < content.size() && content[end] >= '0' && content[end] <= '9') {
        ++end;
    }
    if (end == begin) {
        return 0;
    }
    // The file is tiny and truncated at a fixed buffer; ignore the remaining bytes after the
    // first run of digits and reject absurdly long numbers instead of overflowing.
    if (end - begin > 18) {
        return 0;
    }
    std::int64_t value = 0;
    for (std::size_t index = begin; index < end; ++index) {
        value = value * 10 + static_cast<std::int64_t>(content[index] - '0');
    }
    return value > 0 ? value : 0;
}

} // namespace flowget::detail

#endif /* FLOWGET_SRC_INSTANCE_LOCK_INTERNAL_H */
