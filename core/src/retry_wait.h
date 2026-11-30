#ifndef FLOWGET_RETRY_WAIT_H
#define FLOWGET_RETRY_WAIT_H

// Internal, cancellable wait for the retry loop (S6 plan §6). No thread and no sleep: an easy
// handle-less curl multi performs the wait, and the cancel flag is read on every slice.

#include <atomic>
#include <chrono>

namespace flowget::detail {

// Waits until `deadline` or until `cancel` becomes true. Returns false when cancelled, true when
// the deadline was reached. A slice never exceeds 50 ms, so a Ctrl+C is seen within ~50 ms; a
// remaining time below 1 ms still polls for 1 ms instead of spinning.
bool wait_until(std::chrono::steady_clock::time_point deadline, const std::atomic<bool>* cancel);

} // namespace flowget::detail

#endif /* FLOWGET_RETRY_WAIT_H */
