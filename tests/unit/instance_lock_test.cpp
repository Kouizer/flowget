// S9f1 single-instance lock: same-process second acquire, release/reacquire, canonical path
// spellings and symlink resolution (advisory lock, persistent lock file).

#include <flowget/instance_lock.h>

#include "support/temp_dir.h"

#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

using flowget::InstanceLock;
using flowget::InstanceLockResult;
using flowget::InstanceLockStatus;
using flowget::test::TempDir;

std::string utf8_of(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

std::int64_t current_pid() {
#ifdef _WIN32
    return static_cast<std::int64_t>(::_getpid());
#else
    return static_cast<std::int64_t>(::getpid());
#endif
}

void create_empty_file(const std::filesystem::path& path) {
    std::ofstream stream{path, std::ios::binary | std::ios::trunc};
    ASSERT_TRUE(stream.is_open()) << path.string();
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream stream{path, std::ios::binary};
    return std::string{(std::istreambuf_iterator<char>{stream}), std::istreambuf_iterator<char>{}};
}

#ifdef _WIN32
std::string upper_ascii(std::string text) {
    for (char& character : text) {
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    }
    return text;
}
#endif

class CurrentPathGuard {
public:
    CurrentPathGuard() {
        std::error_code error;
        original_ = std::filesystem::current_path(error);
        original_ok_ = !error;
    }

    ~CurrentPathGuard() {
        if (original_ok_) {
            std::error_code ignored;
            std::filesystem::current_path(original_, ignored);
        }
    }

    CurrentPathGuard(const CurrentPathGuard&) = delete;
    CurrentPathGuard& operator=(const CurrentPathGuard&) = delete;

    [[nodiscard]] bool valid() const noexcept {
        return original_ok_;
    }

private:
    std::filesystem::path original_;
    bool original_ok_ = false;
};

TEST(InstanceLockTest, SecondAcquireInSameProcessIsBusyAndReleaseAllowsReacquire) {
    TempDir directory;
    const std::filesystem::path db = directory.path() / "a.db";
    const std::filesystem::path lock_file = std::filesystem::path{db.string() + ".lock"};

    InstanceLock first;
    const InstanceLockResult initial = InstanceLock::acquire(utf8_of(db), first);
    ASSERT_EQ(initial.status, InstanceLockStatus::locked) << initial.error;
    EXPECT_TRUE(first.held());
    EXPECT_TRUE(std::filesystem::exists(lock_file));
    EXPECT_EQ(read_file(lock_file), std::to_string(current_pid()) + "\n");

    // A real second open() of the same path: acquiring again in the same process must be busy.
    InstanceLock second;
    const InstanceLockResult busy = InstanceLock::acquire(utf8_of(db), second);
    EXPECT_EQ(busy.status, InstanceLockStatus::busy);
    EXPECT_EQ(busy.owner_pid, current_pid());
    EXPECT_TRUE(busy.error.empty());
    EXPECT_FALSE(second.held());

    first.release();
    EXPECT_FALSE(first.held());
    // The lock file is persistent: releasing must never delete it.
    EXPECT_TRUE(std::filesystem::exists(lock_file));

    const InstanceLockResult again = InstanceLock::acquire(utf8_of(db), second);
    ASSERT_EQ(again.status, InstanceLockStatus::locked) << again.error;
    EXPECT_TRUE(second.held());
    second.release();
    EXPECT_TRUE(std::filesystem::exists(lock_file));
}

TEST(InstanceLockTest, DifferentSpellingsOfTheSameDatabaseShareOneLock) {
    TempDir directory;
    const std::filesystem::path db = directory.path() / "a.db";
    create_empty_file(db);
    create_empty_file(directory.path() / "A.DB");
    ASSERT_TRUE(std::filesystem::create_directories(directory.path() / "sub"));

    InstanceLock holder;
    const InstanceLockResult initial = InstanceLock::acquire(utf8_of(db), holder);
    ASSERT_EQ(initial.status, InstanceLockStatus::locked) << initial.error;

    CurrentPathGuard cwd;
    ASSERT_TRUE(cwd.valid());
    std::error_code error;
    std::filesystem::current_path(directory.path(), error);
    ASSERT_FALSE(error) << error.message();

    const std::string separator = std::string{std::filesystem::path::preferred_separator};
    std::vector<std::string> spellings;
    spellings.push_back(utf8_of(db)); // absolute
    spellings.push_back("a.db");      // relative
    spellings.push_back("." + separator + "a.db");
    spellings.push_back("sub" + separator + ".." + separator + "a.db");
#ifdef _WIN32
    spellings.push_back(upper_ascii(utf8_of(db)));
    spellings.push_back("A.DB");
#endif

    for (const std::string& spelling : spellings) {
        InstanceLock other;
        const InstanceLockResult result = InstanceLock::acquire(spelling, other);
        EXPECT_EQ(result.status, InstanceLockStatus::busy) << spelling;
        EXPECT_FALSE(other.held()) << spelling;
        other.release();
    }
    holder.release();
}

TEST(InstanceLockTest, SymlinksAndMissingFileParentsResolveToOneLock) {
    TempDir directory;
    const std::filesystem::path real_dir = directory.path() / "real";
    const std::filesystem::path link_dir = directory.path() / "link";
    ASSERT_TRUE(std::filesystem::create_directories(real_dir));
    std::error_code error;
    std::filesystem::create_directory_symlink(real_dir, link_dir, error);
    if (error) {
#ifdef _WIN32
        GTEST_SKIP() << "cannot create directory symlink (no privilege): " << error.message();
#else
        FAIL() << "cannot create directory symlink: " << error.message();
#endif
    }

    // The database file does not exist yet: the parent symlink must still be resolved.
    const std::filesystem::path real_missing = real_dir / "missing.db";
    const std::filesystem::path link_missing = link_dir / "missing.db";
    InstanceLock first;
    const InstanceLockResult locked = InstanceLock::acquire(utf8_of(real_missing), first);
    ASSERT_EQ(locked.status, InstanceLockStatus::locked) << locked.error;
    InstanceLock second;
    const InstanceLockResult busy = InstanceLock::acquire(utf8_of(link_missing), second);
    EXPECT_EQ(busy.status, InstanceLockStatus::busy);
    second.release();
    first.release();

    // Existing file reached through a file symlink resolves to the same lock as its target.
    const std::filesystem::path target = real_dir / "target.db";
    create_empty_file(target);
    const std::filesystem::path alias = directory.path() / "alias.db";
    error.clear();
    std::filesystem::create_symlink(target, alias, error);
    if (error) {
#ifdef _WIN32
        GTEST_SKIP() << "cannot create file symlink (no privilege): " << error.message();
#else
        FAIL() << "cannot create file symlink: " << error.message();
#endif
    }
    const InstanceLockResult target_locked = InstanceLock::acquire(utf8_of(target), first);
    ASSERT_EQ(target_locked.status, InstanceLockStatus::locked) << target_locked.error;
    const InstanceLockResult alias_busy = InstanceLock::acquire(utf8_of(alias), second);
    EXPECT_EQ(alias_busy.status, InstanceLockStatus::busy);
    second.release();
    first.release();
}

} // namespace
