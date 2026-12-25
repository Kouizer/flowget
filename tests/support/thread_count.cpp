#include "support/thread_count.h"

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#else
#include <filesystem>
#include <system_error>
#endif

namespace flowget::test {

std::size_t current_process_thread_count() {
#ifdef _WIN32
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return 0;
    }
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    const DWORD process = GetCurrentProcessId();
    std::size_t count = 0;
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID != process) {
                continue;
            }
            // A joined thread can linger in the system snapshot briefly; only count live ones.
            const HANDLE thread =
                OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
            if (thread == nullptr) {
                continue;
            }
            DWORD exit_code = 0;
            const bool active = GetExitCodeThread(thread, &exit_code) != 0 &&
                                exit_code == STILL_ACTIVE;
            CloseHandle(thread);
            if (active) {
                ++count;
            }
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return count;
#else
    std::error_code error;
    std::size_t count = 0;
    std::filesystem::directory_iterator it{"/proc/self/task", error};
    const std::filesystem::directory_iterator end{};
    while (!error && it != end) {
        ++count;
        it.increment(error);
    }
    return error ? 0 : count;
#endif
}

} // namespace flowget::test
