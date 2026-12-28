#ifndef FLOWGET_TEST_CHILD_PROCESS_H
#define FLOWGET_TEST_CHILD_PROCESS_H

// Shared helpers for the real-process tests: the CLI runs as a child process, so the Windows Ctrl+C
// handler, a killed transfer and the on-disk sidecar are exercised for real. Both the resume tests
// and the rate-limit tests use this file.

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/types.h>
#endif

#include <flowget/resume_state.h>

#include "support/temp_dir.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flowget::test {

// Deterministic payload: xorshift output, identical on every run, so a mismatch points at the
// download path and never at the fixture.
std::string make_payload(std::size_t size, std::uint64_t seed = 0x9e3779b97f4a7c15ULL);

std::string to_utf8(const std::filesystem::path& path);
std::filesystem::path from_utf8(const std::string& utf8);

// The flowget-cli binary, baked in at compile time by tests/CMakeLists.txt.
std::filesystem::path cli_path();

std::string read_text_file(const std::filesystem::path& path);

// The sidecar is replaced while it is polled. Windows needs FILE_SHARE_DELETE for the atomic rename
// to succeed next to an open reader; POSIX has no share modes.
std::optional<std::string> read_text_file_shared(const std::filesystem::path& path);

std::optional<flowget::ResumeState> read_sidecar_state(const std::string& output_path);

std::string hash_of(const std::string& contents);
std::string hash_of_file(const std::string& utf8_path);
std::string hash_of_payload(const std::string& payload);

// Starts the CLI and owns its process handle. The output goes to files so a test can read the
// stderr line after the child exits; stdout is captured only for diagnostics.
class ChildProcess {
public:
    ChildProcess() = default;
    ~ChildProcess();

    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ChildProcess(ChildProcess&&) = delete;
    ChildProcess& operator=(ChildProcess&&) = delete;

    // `hidden` prevents a console window for the kill test. The interrupt test needs a shared
    // console, so it passes false.
    bool start(const std::vector<std::string>& arguments,
               const std::filesystem::path& stdout_path,
               const std::filesystem::path& stderr_path,
               bool hidden,
               std::string& error);

    // Same as start(), but runs an explicit executable (for helpers other than flowget-cli such as
    // flowget_soak and flowget_soak_server).
    bool start_program(const std::filesystem::path& executable,
                       const std::vector<std::string>& arguments,
                       const std::filesystem::path& stdout_path,
                       const std::filesystem::path& stderr_path,
                       bool hidden,
                       std::string& error);

    // Process id of the running child; 0 when no child is running/reaped.
    [[nodiscard]] std::uint64_t pid() const noexcept;

    // Non-blocking: returns true when the child has already exited.
    bool try_wait(int& exit_code);

    // Waits up to `timeout`; returns false on timeout (the child keeps running).
    bool wait(std::chrono::milliseconds timeout, int& exit_code);

    // Forceful termination (TerminateProcess / SIGKILL) and reaping.
    bool kill(std::string& error);

    // Ctrl+C equivalent: CTRL_BREAK_EVENT to the child's process group on Windows, SIGINT on POSIX.
    bool send_interrupt(std::string& error);

private:
    void close_handles();

#ifdef _WIN32
    HANDLE process_ = nullptr;
    DWORD pid_ = 0;
#else
    pid_t pid_ = -1;
    bool reaped_ = false;
#endif
};

// Ensures the test process is attached to a console so CTRL_BREAK_EVENT can reach the child that
// inherits it. Returns false (and fills `reason`) on a console-less runner, where the Ctrl+C path
// is not testable and the caller must GTEST_SKIP with that reason instead of passing silently.
bool ensure_console(std::string& reason);

struct CompletedRun {
    bool exited = false;
    int exit_code = -1;
    std::string out;
    std::string err;
};

CompletedRun run_to_completion(const std::vector<std::string>& arguments,
                               const std::filesystem::path& directory,
                               std::string_view name);

// Polls a child's captured output file until it contains `marker` (for example "locked" after a
// helper acquired the queue lock). Fails fast when the child exits first instead of waiting out the
// whole timeout. Returns false and fills `error` on timeout or early exit.
bool wait_for_output(const std::filesystem::path& output_path,
                     std::string_view marker,
                     ChildProcess& child,
                     std::chrono::milliseconds timeout,
                     std::string& error);

// Polls the sidecar until it reports at least `threshold` durable bytes. A fixed sleep would make
// the test both slow and timing-dependent; the sidecar is the state the production code acts on.
// Returns -1 (and fills `error`) on timeout or when the child exits first.
std::int64_t wait_for_durable(const std::string& output_path,
                              std::int64_t threshold,
                              ChildProcess& process,
                              std::string& error);

} // namespace flowget::test

#endif /* FLOWGET_TEST_CHILD_PROCESS_H */
