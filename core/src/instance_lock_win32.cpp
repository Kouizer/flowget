#include <flowget/instance_lock.h>

#include "instance_lock_internal.h"

#include <cstdint>
#include <string>
#include <string_view>

#include <windows.h>

namespace flowget {
namespace {

// The byte-range lock sits far past the pid text at offset 0: other processes can still open the
// file with read sharing and read the pid while the lock is held.
constexpr DWORD kLockOffsetLow = 1'000'000'000UL;

OVERLAPPED lock_range() {
    OVERLAPPED overlapped{};
    overlapped.Offset = kLockOffsetLow;
    overlapped.OffsetHigh = 0;
    return overlapped;
}

std::int64_t read_owner_pid(const std::wstring& lock_path) {
    const HANDLE handle = ::CreateFileW(lock_path.c_str(),
                                        GENERIC_READ,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr,
                                        OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL,
                                        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return 0;
    }
    char buffer[64] = {};
    DWORD read = 0;
    const BOOL ok = ::ReadFile(handle, buffer, static_cast<DWORD>(sizeof(buffer)), &read, nullptr);
    static_cast<void>(::CloseHandle(handle));
    if (ok == FALSE || read == 0) {
        return 0;
    }
    return detail::parse_owner_pid(std::string_view{buffer, static_cast<std::size_t>(read)});
}

// Diagnostic only: failure to record the pid never changes the lock outcome.
void write_owner_pid(HANDLE handle) {
    const std::string text =
        std::to_string(static_cast<std::uint64_t>(::GetCurrentProcessId())) + "\n";
    const LARGE_INTEGER zero{};
    if (::SetFilePointerEx(handle, zero, nullptr, FILE_BEGIN) == FALSE) {
        return;
    }
    static_cast<void>(::SetEndOfFile(handle));
    DWORD written = 0;
    static_cast<void>(
        ::WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr));
}

std::string win32_failure(std::string_view operation, DWORD code) {
    std::string message(operation);
    message += " failed: ";
    message += detail::win32_error_text(code);
    return message;
}

} // namespace

InstanceLock::~InstanceLock() {
    release();
}

InstanceLock::InstanceLock(InstanceLock&& other) noexcept : handle_(other.handle_) {
    other.handle_ = nullptr;
}

InstanceLock& InstanceLock::operator=(InstanceLock&& other) noexcept {
    if (this != &other) {
        release();
        handle_ = other.handle_;
        other.handle_ = nullptr;
    }
    return *this;
}

void InstanceLock::release() noexcept {
    if (handle_ == nullptr) {
        return;
    }
    const HANDLE handle = static_cast<HANDLE>(handle_);
    handle_ = nullptr;
    OVERLAPPED overlapped = lock_range();
    static_cast<void>(::UnlockFileEx(handle, 0, 1, 0, &overlapped));
    static_cast<void>(::CloseHandle(handle));
}

bool InstanceLock::held() const noexcept {
    return handle_ != nullptr;
}

InstanceLockResult InstanceLock::acquire(std::string_view utf8_db_path, InstanceLock& out) {
    out.release();
    InstanceLockResult result;

    std::string path_error;
    const std::string lock_path = detail::lock_path_for_database(utf8_db_path, path_error);
    if (lock_path.empty()) {
        result.status = InstanceLockStatus::io;
        result.error = path_error;
        return result;
    }
    std::wstring wide_path;
    if (!detail::utf8_to_wide(lock_path, wide_path)) {
        result.status = InstanceLockStatus::io;
        result.error = "lock path is not valid UTF-8";
        return result;
    }

    // Reading and writing stay shared so another process can inspect the pid while we hold the
    // byte-range lock; the file is never deleted.
    const HANDLE handle = ::CreateFileW(wide_path.c_str(),
                                        GENERIC_READ | GENERIC_WRITE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr,
                                        OPEN_ALWAYS,
                                        FILE_ATTRIBUTE_NORMAL,
                                        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        result.status = InstanceLockStatus::io;
        result.error = win32_failure("CreateFileW", ::GetLastError());
        return result;
    }

    OVERLAPPED overlapped = lock_range();
    if (::LockFileEx(
            handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped) ==
        FALSE) {
        const DWORD code = ::GetLastError();
        static_cast<void>(::CloseHandle(handle));
        if (code == ERROR_LOCK_VIOLATION) {
            result.status = InstanceLockStatus::busy;
            result.owner_pid = read_owner_pid(wide_path);
            return result;
        }
        result.status = InstanceLockStatus::io;
        result.error = win32_failure("LockFileEx", code);
        return result;
    }

    out.handle_ = handle;
    write_owner_pid(handle);
    result.status = InstanceLockStatus::locked;
    return result;
}

} // namespace flowget
