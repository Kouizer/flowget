#include "support/thread_count.h"

#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define FLOWGET_TEST_TSAN_RUNTIME 1
#endif
#endif

#ifdef _WIN32
// clang-format off
#include <windows.h>
#include <tlhelp32.h>
// clang-format on
#else
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#ifdef FLOWGET_TEST_TSAN_RUNTIME
#include <thread>
#endif
#endif

namespace flowget::test {

#ifdef _WIN32
namespace {

// Threads created by the executable itself (std::thread/manager/workers) start in the main module.
// OS thread-pool threads start in ntdll and appear/expire asynchronously, so counting them would
// produce false leak failures.
bool starts_in_main_module(HANDLE thread) {
    using NtQuery = long(NTAPI*)(HANDLE, int, void*, unsigned long, unsigned long*);
    static const auto query = reinterpret_cast<NtQuery>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    if (query == nullptr) {
        return false;
    }
    constexpr int kThreadQuerySetWin32StartAddress = 9;
    void* start = nullptr;
    unsigned long returned = 0;
    if (query(thread, kThreadQuerySetWin32StartAddress, &start, sizeof(start), &returned) != 0 ||
        start == nullptr) {
        return false;
    }
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(start),
                           &module) == 0) {
        return false;
    }
    return module == GetModuleHandleW(nullptr);
}

// A joined thread can linger in the system snapshot briefly; only count live ones. The raw count
// keeps OS thread-pool threads (ntdll start address); the filtered count drops them.
std::size_t count_process_threads(bool only_main_module) {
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
            const HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
            if (thread == nullptr) {
                continue;
            }
            DWORD exit_code = 0;
            const bool active =
                GetExitCodeThread(thread, &exit_code) != 0 && exit_code == STILL_ACTIVE;
            if (active && (!only_main_module || starts_in_main_module(thread))) {
                ++count;
            }
            CloseHandle(thread);
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return count;
}

} // namespace
#endif

#ifdef FLOWGET_TEST_TSAN_RUNTIME
namespace {

// ThreadSanitizer lazily creates its own background thread during the first thread creation.
// Start it before taking a baseline so the runtime thread is counted both before and after; it is
// runtime bookkeeping, not a manager/worker leak.
void start_tsan_background_thread() {
    static const bool started = [] {
        std::thread worker([] {});
        worker.join();
        return true;
    }();
    static_cast<void>(started);
}

} // namespace
#endif

std::size_t current_process_thread_count() {
#ifdef _WIN32
    return count_process_threads(true);
#else
#ifdef FLOWGET_TEST_TSAN_RUNTIME
    start_tsan_background_thread();
#endif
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

std::size_t current_process_thread_count_raw() {
#ifdef _WIN32
    return count_process_threads(false);
#else
#ifdef FLOWGET_TEST_TSAN_RUNTIME
    start_tsan_background_thread();
#endif
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        constexpr const char* kPrefix = "Threads:";
        if (line.rfind(kPrefix, 0) == 0) {
            std::size_t value = 0;
            for (const char character : line.substr(7)) {
                if (character >= '0' && character <= '9') {
                    value = value * 10U + static_cast<std::size_t>(character - '0');
                } else if (value > 0) {
                    break;
                }
            }
            if (value > 0) {
                return value;
            }
        }
    }
    return current_process_thread_count();
#endif
}

} // namespace flowget::test
