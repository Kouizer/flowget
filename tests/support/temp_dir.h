#ifndef FLOWGET_TEST_TEMP_DIR_H
#define FLOWGET_TEST_TEMP_DIR_H

#include <filesystem>

namespace flowget::test {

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
