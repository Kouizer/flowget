// S9f1 single-instance lock across real processes: a child CLI mode holds the lock, the parent
// sees busy with the child's pid, and killing the child releases the OS lock (the lock file stays).

#include <flowget/instance_lock.h>

#include "support/child_process.h"
#include "support/temp_dir.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

using flowget::InstanceLock;
using flowget::InstanceLockResult;
using flowget::InstanceLockStatus;
using flowget::test::ChildProcess;
using flowget::test::TempDir;
using flowget::test::to_utf8;

constexpr const char* kHolderStdout = "lock_holder.stdout.txt";
constexpr const char* kHolderStderr = "lock_holder.stderr.txt";

bool start_lock_holder(const TempDir& directory,
                       const std::string& db_path,
                       ChildProcess& child,
                       std::string& error) {
    return child.start({"--test-hold-lock", db_path},
                       directory.path() / kHolderStdout,
                       directory.path() / kHolderStderr,
                       true,
                       error);
}

// Waits for the child's own "locked" marker instead of probing the lock from the parent: a parent
// probe briefly takes the lock and can make the one-shot child acquire fail as busy (observed
// flake in S9f1 repeat runs). The marker is printed only after the child holds the lock.
bool wait_until_holder_locked(const TempDir& directory, ChildProcess& child, std::string& error) {
    if (flowget::test::wait_for_output(
            directory.path() / kHolderStdout, "locked", child, std::chrono::seconds{10}, error)) {
        return true;
    }
    error += ": " + flowget::test::read_text_file(directory.path() / kHolderStderr);
    return false;
}

TEST(InstanceLockProcessTest, ChildProcessHoldingTheLockMakesParentBusy) {
    TempDir directory;
    const std::filesystem::path db = directory.path() / "queue.db";
    const std::string db_utf8 = to_utf8(db);

    ChildProcess child;
    std::string error;
    ASSERT_TRUE(start_lock_holder(directory, db_utf8, child, error)) << error;
    ASSERT_TRUE(wait_until_holder_locked(directory, child, error)) << error;

    InstanceLock probe;
    const InstanceLockResult result = InstanceLock::acquire(db_utf8, probe);
    ASSERT_EQ(result.status, InstanceLockStatus::busy);
    EXPECT_EQ(result.owner_pid, static_cast<std::int64_t>(child.pid()));
    EXPECT_FALSE(probe.held());

    ASSERT_TRUE(child.kill(error)) << error;
    EXPECT_TRUE(std::filesystem::exists(flowget::test::from_utf8(db_utf8 + ".lock")));
}

TEST(InstanceLockProcessTest, LockIsAcquirableAfterTheOwnerIsKilled) {
    TempDir directory;
    const std::filesystem::path db = directory.path() / "queue.db";
    const std::string db_utf8 = to_utf8(db);

    ChildProcess child;
    std::string error;
    ASSERT_TRUE(start_lock_holder(directory, db_utf8, child, error)) << error;
    ASSERT_TRUE(wait_until_holder_locked(directory, child, error)) << error;
    ASSERT_TRUE(child.kill(error)) << error;

    // Windows may release the killed process's handle a little later; retry for at most 2 s at
    // 20 ms intervals.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
    InstanceLock acquired;
    bool got_lock = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const InstanceLockResult result = InstanceLock::acquire(db_utf8, acquired);
        if (result.locked()) {
            got_lock = true;
            break;
        }
        if (result.status == InstanceLockStatus::io) {
            ADD_FAILURE() << result.error;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    EXPECT_TRUE(got_lock);
    acquired.release();
    // A crash leaves a stale lock file, but it must not block and must not be removed.
    EXPECT_TRUE(std::filesystem::exists(flowget::test::from_utf8(db_utf8 + ".lock")));
}

} // namespace
