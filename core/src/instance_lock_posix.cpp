#include <flowget/instance_lock.h>

#include "instance_lock_internal.h"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace flowget {
namespace {

std::string errno_text(int code) {
    const char* text = std::strerror(code);
    return text != nullptr ? std::string{text} : std::string{"unknown error"};
}

std::int64_t read_owner_pid(const std::string& lock_path) {
    const int fd = ::open(lock_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return 0;
    }
    std::array<char, 64> buffer{};
    std::size_t total = 0;
    while (total < buffer.size()) {
        const ssize_t got = ::read(fd, buffer.data() + total, buffer.size() - total);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (got == 0) {
            break;
        }
        total += static_cast<std::size_t>(got);
    }
    static_cast<void>(::close(fd));
    if (total == 0) {
        return 0;
    }
    return detail::parse_owner_pid(std::string_view{buffer.data(), total});
}

// Diagnostic only: failure to record the pid never changes the lock outcome.
void write_owner_pid(int fd) {
    const std::string text = std::to_string(static_cast<std::uint64_t>(::getpid())) + "\n";
    while (::ftruncate(fd, 0) != 0 && errno == EINTR) {
    }
    while (::lseek(fd, 0, SEEK_SET) < 0 && errno == EINTR) {
    }
    std::size_t written = 0;
    while (written < text.size()) {
        const ssize_t result = ::write(fd, text.data() + written, text.size() - written);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (result == 0) {
            break;
        }
        written += static_cast<std::size_t>(result);
    }
}

} // namespace

InstanceLock::~InstanceLock() {
    release();
}

InstanceLock::InstanceLock(InstanceLock&& other) noexcept : fd_(other.fd_) {
    other.fd_ = -1;
}

InstanceLock& InstanceLock::operator=(InstanceLock&& other) noexcept {
    if (this != &other) {
        release();
        fd_ = other.fd_;
        other.fd_ = -1;
    }
    return *this;
}

void InstanceLock::release() noexcept {
    if (fd_ < 0) {
        return;
    }
    const int fd = fd_;
    fd_ = -1;
    static_cast<void>(::flock(fd, LOCK_UN));
    static_cast<void>(::close(fd));
}

bool InstanceLock::held() const noexcept {
    return fd_ >= 0;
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

    // O_CLOEXEC: a spawned child must not inherit the descriptor (and with it the shared open
    // file description). The lock file is persistent and never unlinked.
    const int fd =
        ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, static_cast<mode_t>(0600));
    if (fd < 0) {
        const int code = errno;
        result.status = InstanceLockStatus::io;
        result.error = "open(" + lock_path + ") failed: " + errno_text(code);
        return result;
    }

    // flock, not fcntl: a second open() in the same process gets a separate open file description
    // and must fail with busy just like another process would.
    while (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const int code = errno;
        if (code == EINTR) {
            continue;
        }
        static_cast<void>(::close(fd));
        if (code == EWOULDBLOCK || code == EAGAIN) {
            result.status = InstanceLockStatus::busy;
            result.owner_pid = read_owner_pid(lock_path);
            return result;
        }
        result.status = InstanceLockStatus::io;
        result.error = "flock(" + lock_path + ") failed: " + errno_text(code);
        return result;
    }

    out.fd_ = fd;
    write_owner_pid(fd);
    result.status = InstanceLockStatus::locked;
    return result;
}

} // namespace flowget
