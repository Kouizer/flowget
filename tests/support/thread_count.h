#ifndef FLOWGET_TEST_THREAD_COUNT_H
#define FLOWGET_TEST_THREAD_COUNT_H

#include <cstddef>

namespace flowget::test {

// Number of OS threads started by the current executable. On Windows, OS thread-pool threads
// (ntdll.dll start address) are excluded. Used to prove manager/worker/runner teardown leaks no
// threads (Windows Toolhelp snapshot, Linux /proc/self/task). Returns 0 when unavailable.
std::size_t current_process_thread_count();

} // namespace flowget::test

#endif /* FLOWGET_TEST_THREAD_COUNT_H */
