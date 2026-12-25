#ifndef FLOWGET_TEST_TEMP_DIR_H
#define FLOWGET_TEST_TEMP_DIR_H

#include <filesystem>
#include <string>
#include <string_view>

namespace flowget::test {

// UTF-8 bridge for filesystem paths. On Windows narrow strings are in the ANSI code page, so
// tests keep paths UTF-8 end to end and convert only at the std::filesystem boundary.
inline std::string utf8_path(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

inline std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

// Owns a unique scratch directory under <cwd>/tmp/test-<pid>-<n>. The destructor removes it, but
// keeps it when the current test has already failed so the artifacts can be inspected.
class TempDir {
public:
    TempDir();
    ~TempDir();

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const {
        return path_;
    }

private:
    std::filesystem::path path_;
};

} // namespace flowget::test

#endif /* FLOWGET_TEST_TEMP_DIR_H */
