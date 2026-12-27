#ifndef FLOWGET_TEST_THREAD_COUNT_H
#define FLOWGET_TEST_THREAD_COUNT_H

#include <cstddef>

namespace flowget::test {

// Number of OS threads started by the current executable. On Windows, OS thread-pool threads
// (ntdll.dll start address) are excluded. Used to prove manager/worker/runner teardown leaks no
// threads (Windows Toolhelp snapshot, Linux /proc/self/task). Returns 0 when unavailable.
std::size_t current_process_thread_count();

// Raw OS thread count of the current process, including OS-managed pool threads on Windows
// (all live threads in a Toolhelp snapshot; Linux /proc/self/status `Threads`). The soak criterion
// is defined on the raw count; the filtered count above is its diagnostic companion. Returns 0
// when unavailable.
std::size_t current_process_thread_count_raw();

} // namespace flowget::test

#endif /* FLOWGET_TEST_THREAD_COUNT_H */
