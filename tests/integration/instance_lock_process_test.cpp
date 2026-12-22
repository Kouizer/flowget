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

bool wait_until_busy(const std::string& db_path, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        InstanceLock probe;
        const InstanceLockResult result = InstanceLock::acquire(db_path, probe);
        if (result.busy()) {
            return true;
        }
        if (result.status == InstanceLockStatus::io) {
            ADD_FAILURE() << result.error;
            return false;
        }
        probe.release();
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    return false;
}

bool start_lock_holder(const TempDir& directory,
                       const std::string& db_path,
                       ChildProcess& child,
                       std::string& error) {
    return child.start({"--test-hold-lock", db_path},
                       directory.path() / "lock_holder.stdout.txt",
                       directory.path() / "lock_holder.stderr.txt",
                       true,
                       error);
}

TEST(InstanceLockProcessTest, ChildProcessHoldingTheLockMakesParentBusy) {
    TempDir directory;
    const std::filesystem::path db = directory.path() / "queue.db";
    const std::string db_utf8 = to_utf8(db);

    ChildProcess child;
    std::string error;
    ASSERT_TRUE(start_lock_holder(directory, db_utf8, child, error)) << error;
    ASSERT_TRUE(wait_until_busy(db_utf8, std::chrono::milliseconds{10'000}))
        << flowget::test::read_text_file(directory.path() / "lock_holder.stderr.txt");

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
    ASSERT_TRUE(wait_until_busy(db_utf8, std::chrono::milliseconds{10'000}));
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
