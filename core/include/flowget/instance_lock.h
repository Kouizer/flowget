#ifndef FLOWGET_INSTANCE_LOCK_H
#define FLOWGET_INSTANCE_LOCK_H

#include <cstdint>
#include <string>
#include <string_view>

namespace flowget {

enum class InstanceLockStatus {
    locked = 0,
    // Another process (or another open file description in this process) holds the lock.
    busy,
    // The lock file could not be created, opened or locked for an I/O reason.
    io,
};

struct InstanceLockResult {
    InstanceLockStatus status = InstanceLockStatus::io;
    // PID found in the lock file when status is busy; 0 when the content is missing or unreadable.
    std::int64_t owner_pid = 0;
    // Short diagnostic for io failures; empty otherwise.
    std::string error;

    [[nodiscard]] bool locked() const noexcept {
        return status == InstanceLockStatus::locked;
    }

    [[nodiscard]] bool busy() const noexcept {
        return status == InstanceLockStatus::busy;
    }
};

// Advisory single-instance lock for the queue database (S9f1, ADR-0010).
//
// The lock file is <canonical(database path)>.lock where the database path is made absolute, "."
// and ".." are resolved, existing symlinks are resolved, a missing file canonicalizes its parent
// directory and Windows paths are case-normalised. Every path that reaches the database must use
// this protocol; the lock is advisory, so nothing outside this class is forced to take it.
//
// The lock is exclusive and non-blocking: an OS file lock (LockFileEx on Windows, flock(LOCK_EX)
// on POSIX) that the operating system releases when the owning process exits, so a stale lock
// file left behind by a crash never blocks the next process. The lock file itself is persistent
// and is NEVER deleted, neither on release nor at exit: deleting and recreating it would let two
// processes lock different file objects. The file contains "pid\n" for diagnostics only; the lock
// decision never depends on its content.
//
// Move-only RAII: the lock is held until release() or destruction. No exceptions.
class InstanceLock {
public:
    InstanceLock() noexcept = default;
    ~InstanceLock();

    InstanceLock(const InstanceLock&) = delete;
    InstanceLock& operator=(const InstanceLock&) = delete;
    InstanceLock(InstanceLock&& other) noexcept;
    InstanceLock& operator=(InstanceLock&& other) noexcept;

    // Takes the lock for the database at `utf8_db_path`. On success `out` holds the lock and the
    // result is locked; on busy/io `out` holds nothing. Any lock previously held by `out` is
    // released first. `out` must not be the same object currently holding the lock via another
    // acquire call.
    static InstanceLockResult acquire(std::string_view utf8_db_path, InstanceLock& out);

    // Unlocks and closes the OS handle, leaving the lock file on disk. Idempotent.
    void release() noexcept;

    [[nodiscard]] bool held() const noexcept;

private:
#ifdef _WIN32
    // HANDLE stored as void* so this public header does not pull in windows.h.
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

} // namespace flowget

#endif /* FLOWGET_INSTANCE_LOCK_H */
