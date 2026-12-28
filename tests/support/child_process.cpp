#include "support/child_process.h"

#include <flowget/sha256.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <thread>
#include <utility>

#include <gtest/gtest.h>

#ifdef _WIN32
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

#ifndef FLOWGET_CLI_PATH
#error "FLOWGET_CLI_PATH must point at the flowget-cli binary (tests/CMakeLists.txt)"
#endif

namespace flowget::test {

std::string make_payload(std::size_t size, std::uint64_t seed) {
    std::string payload(size, '\0');
    std::uint64_t state = seed;
    for (char& byte : payload) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        byte = static_cast<char>(state & 0xFFU);
    }
    return payload;
}

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

std::filesystem::path from_utf8(const std::string& utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

std::filesystem::path cli_path() {
    std::filesystem::path path = from_utf8(std::string{FLOWGET_CLI_PATH});
#ifdef _WIN32
    path.make_preferred();
#endif
    return path;
}

std::string read_text_file(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

std::optional<std::string> read_text_file_shared(const std::filesystem::path& path) {
#ifdef _WIN32
    const HANDLE handle = ::CreateFileW(path.c_str(),
                                        GENERIC_READ,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr,
                                        OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL,
                                        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    std::string contents;
    char buffer[4096];
    DWORD read = 0;
    while (::ReadFile(handle, buffer, static_cast<DWORD>(sizeof(buffer)), &read, nullptr) !=
               FALSE &&
           read > 0) {
        contents.append(buffer, static_cast<std::size_t>(read));
    }
    static_cast<void>(::CloseHandle(handle));
    return contents;
#else
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::nullopt;
    }
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
#endif
}

std::optional<flowget::ResumeState> read_sidecar_state(const std::string& output_path) {
    const std::optional<std::string> text =
        read_text_file_shared(from_utf8(flowget::resume_sidecar_path(output_path)));
    if (!text.has_value()) {
        return std::nullopt;
    }
    flowget::ResumeParseResult parsed = flowget::parse_resume_state(*text);
    if (!parsed.ok()) {
        return std::nullopt;
    }
    return std::move(parsed.state);
}

std::string hash_of(const std::string& contents) {
    return flowget::Sha256::hex_digest(contents.data(), contents.size());
}

std::string hash_of_file(const std::string& utf8_path) {
    return hash_of(read_text_file(from_utf8(utf8_path)));
}

std::string hash_of_payload(const std::string& payload) {
    return hash_of(payload);
}

ChildProcess::~ChildProcess() {
#ifdef _WIN32
    if (process_ != nullptr) {
        static_cast<void>(::TerminateProcess(process_, 9));
        static_cast<void>(::WaitForSingleObject(process_, 10 * 1000));
        close_handles();
    }
#else
    if (pid_ > 0 && !reaped_) {
        static_cast<void>(::kill(pid_, SIGKILL));
        int status = 0;
        static_cast<void>(::waitpid(pid_, &status, 0));
    }
#endif
}

void ChildProcess::close_handles() {
#ifdef _WIN32
    if (process_ != nullptr) {
        static_cast<void>(::CloseHandle(process_));
        process_ = nullptr;
    }
#endif
}

std::uint64_t ChildProcess::pid() const noexcept {
#ifdef _WIN32
    return static_cast<std::uint64_t>(pid_);
#else
    return pid_ > 0 ? static_cast<std::uint64_t>(pid_) : 0U;
#endif
}

#ifdef _WIN32

namespace {

std::wstring widen_utf8(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    static_cast<void>(::MultiByteToWideChar(CP_UTF8, 0, text.data(), length, wide.data(), size));
    return wide;
}

// Quotes one argv element for CreateProcessW using the documented CommandLineToArgvW rules.
std::wstring quote_argument(const std::wstring& argument) {
    if (argument.empty()) {
        return L"\"\"";
    }
    if (argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return argument;
    }
    std::wstring quoted;
    quoted.push_back(L'"');
    for (std::size_t index = 0; index < argument.size();) {
        std::size_t backslashes = 0;
        while (index < argument.size() && argument[index] == L'\\') {
            ++index;
            ++backslashes;
        }
        if (index == argument.size()) {
            quoted.append(backslashes * 2, L'\\');
            break;
        }
        if (argument[index] == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
        } else {
            quoted.append(backslashes, L'\\');
        }
        quoted.push_back(argument[index]);
        ++index;
    }
    quoted.push_back(L'"');
    return quoted;
}

} // namespace

bool ChildProcess::start(const std::vector<std::string>& arguments,
                         const std::filesystem::path& stdout_path,
                         const std::filesystem::path& stderr_path,
                         bool hidden,
                         std::string& error) {
    return start_program(cli_path(), arguments, stdout_path, stderr_path, hidden, error);
}

bool ChildProcess::start_program(const std::filesystem::path& executable,
                                 const std::vector<std::string>& arguments,
                                 const std::filesystem::path& stdout_path,
                                 const std::filesystem::path& stderr_path,
                                 bool hidden,
                                 std::string& error) {
    std::wstring command_line = quote_argument(executable.wstring());
    for (const std::string& argument : arguments) {
        command_line.push_back(L' ');
        command_line += quote_argument(widen_utf8(argument));
    }

    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;

    const auto open_file = [&security](const std::filesystem::path& path, DWORD access) {
        return ::CreateFileW(path.c_str(),
                             access,
                             FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &security,
                             CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL,
                             nullptr);
    };
    const HANDLE out = open_file(stdout_path, GENERIC_WRITE);
    const HANDLE err = open_file(stderr_path, GENERIC_WRITE);
    const HANDLE in = ::CreateFileW(L"NUL",
                                    GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    &security,
                                    OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL,
                                    nullptr);
    if (out == INVALID_HANDLE_VALUE || err == INVALID_HANDLE_VALUE || in == INVALID_HANDLE_VALUE) {
        error = "cannot open the child's standard handles (error " +
                std::to_string(::GetLastError()) + ")";
        if (out != INVALID_HANDLE_VALUE) {
            static_cast<void>(::CloseHandle(out));
        }
        if (err != INVALID_HANDLE_VALUE) {
            static_cast<void>(::CloseHandle(err));
        }
        if (in != INVALID_HANDLE_VALUE) {
            static_cast<void>(::CloseHandle(in));
        }
        return false;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = in;
    startup.hStdOutput = out;
    startup.hStdError = err;

    PROCESS_INFORMATION information{};
    DWORD flags = CREATE_NEW_PROCESS_GROUP;
    if (hidden) {
        flags |= CREATE_NO_WINDOW;
    }
    const BOOL created = ::CreateProcessW(nullptr,
                                          command_line.data(),
                                          nullptr,
                                          nullptr,
                                          TRUE,
                                          flags,
                                          nullptr,
                                          nullptr,
                                          &startup,
                                          &information);
    static_cast<void>(::CloseHandle(out));
    static_cast<void>(::CloseHandle(err));
    static_cast<void>(::CloseHandle(in));
    if (created == FALSE) {
        error = "CreateProcessW failed (error " + std::to_string(::GetLastError()) + ")";
        return false;
    }
    static_cast<void>(::CloseHandle(information.hThread));
    process_ = information.hProcess;
    pid_ = information.dwProcessId;
    return true;
}

bool ChildProcess::try_wait(int& exit_code) {
    if (process_ == nullptr) {
        return false;
    }
    if (::WaitForSingleObject(process_, 0) != WAIT_OBJECT_0) {
        return false;
    }
    DWORD code = 0;
    if (::GetExitCodeProcess(process_, &code) == FALSE) {
        return false;
    }
    exit_code = static_cast<int>(code);
    return true;
}

bool ChildProcess::wait(std::chrono::milliseconds timeout, int& exit_code) {
    if (process_ == nullptr) {
        return false;
    }
    const DWORD milliseconds = static_cast<DWORD>(timeout.count());
    if (::WaitForSingleObject(process_, milliseconds) != WAIT_OBJECT_0) {
        return false;
    }
    DWORD code = 0;
    if (::GetExitCodeProcess(process_, &code) == FALSE) {
        return false;
    }
    exit_code = static_cast<int>(code);
    return true;
}

bool ChildProcess::kill(std::string& error) {
    if (process_ == nullptr) {
        error = "no child process";
        return false;
    }
    if (::TerminateProcess(process_, 9) == FALSE) {
        error = "TerminateProcess failed (error " + std::to_string(::GetLastError()) + ")";
        return false;
    }
    int ignored = 0;
    static_cast<void>(wait(std::chrono::milliseconds{10 * 1000}, ignored));
    return true;
}

bool ChildProcess::send_interrupt(std::string& error) {
    if (pid_ == 0) {
        error = "no child process";
        return false;
    }
    if (::GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, pid_) == FALSE) {
        error = "GenerateConsoleCtrlEvent failed (error " + std::to_string(::GetLastError()) + ")";
        return false;
    }
    return true;
}

#else

namespace {

int decode_wait_status(int status) {
    if (WIFEXITED(status) != 0) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status) != 0) {
        // Shell convention: 128 + the terminating signal (SIGINT -> 130).
        return 128 + WTERMSIG(status);
    }
    return -1;
}

} // namespace

bool ChildProcess::start(const std::vector<std::string>& arguments,
                         const std::filesystem::path& stdout_path,
                         const std::filesystem::path& stderr_path,
                         bool hidden,
                         std::string& error) {
    return start_program(cli_path(), arguments, stdout_path, stderr_path, hidden, error);
}

bool ChildProcess::start_program(const std::filesystem::path& executable,
                                 const std::vector<std::string>& arguments,
                                 const std::filesystem::path& stdout_path,
                                 const std::filesystem::path& stderr_path,
                                 bool /*hidden*/,
                                 std::string& error) {
    std::vector<std::string> storage;
    storage.push_back(executable.string());
    storage.insert(storage.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (std::string& argument : storage) {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        error = "posix_spawn_file_actions_init failed";
        return false;
    }
    const int stdout_result = posix_spawn_file_actions_addopen(
        &actions, STDOUT_FILENO, stdout_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    const int stderr_result = posix_spawn_file_actions_addopen(
        &actions, STDERR_FILENO, stderr_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);

    posix_spawnattr_t attributes;
    int attribute_result = posix_spawnattr_init(&attributes);
    if (attribute_result == 0) {
        // Own process group: SIGINT must reach the CLI and nothing else.
        attribute_result = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    }
    if (attribute_result == 0) {
        attribute_result = posix_spawnattr_setpgroup(&attributes, 0);
    }

    if (stdout_result != 0 || stderr_result != 0 || attribute_result != 0) {
        error = "cannot prepare the child's descriptors or attributes";
        if (attribute_result == 0) {
            static_cast<void>(posix_spawnattr_destroy(&attributes));
        }
        static_cast<void>(posix_spawn_file_actions_destroy(&actions));
        return false;
    }

    const int spawned =
        posix_spawn(&pid_, executable.c_str(), &actions, &attributes, argv.data(), environ);
    static_cast<void>(posix_spawnattr_destroy(&attributes));
    static_cast<void>(posix_spawn_file_actions_destroy(&actions));
    if (spawned != 0) {
        error = "posix_spawn failed (" + std::string{std::strerror(spawned)} + ")";
        pid_ = -1;
        return false;
    }
    reaped_ = false;
    return true;
}

bool ChildProcess::try_wait(int& exit_code) {
    if (pid_ <= 0 || reaped_) {
        return false;
    }
    int status = 0;
    const pid_t result = ::waitpid(pid_, &status, WNOHANG);
    if (result != pid_) {
        return false;
    }
    reaped_ = true;
    pid_ = -1;
    exit_code = decode_wait_status(status);
    return true;
}

bool ChildProcess::wait(std::chrono::milliseconds timeout, int& exit_code) {
    if (pid_ <= 0 || reaped_) {
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        if (try_wait(exit_code)) {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
}

bool ChildProcess::kill(std::string& error) {
    if (pid_ <= 0 || reaped_) {
        error = "no child process";
        return false;
    }
    if (::kill(pid_, SIGKILL) != 0) {
        error = "kill(SIGKILL) failed";
        return false;
    }
    int ignored = 0;
    static_cast<void>(wait(std::chrono::milliseconds{10 * 1000}, ignored));
    return true;
}

bool ChildProcess::send_interrupt(std::string& error) {
    if (pid_ <= 0 || reaped_) {
        error = "no child process";
        return false;
    }
    if (::kill(pid_, SIGINT) != 0) {
        error = "kill(SIGINT) failed";
        return false;
    }
    return true;
}

#endif

bool ensure_console(std::string& reason) {
#ifdef _WIN32
    // GetConsoleCP() is non-zero only for a process attached to a console (a pseudoconsole counts,
    // even though GetConsoleWindow() is null there). Attach one when the runner gave us none.
    if (::GetConsoleCP() != 0) {
        return true;
    }
    if (::AllocConsole() != FALSE) {
        return true;
    }
    reason =
        "no console attached (AllocConsole failed, error " + std::to_string(::GetLastError()) + ")";
    return false;
#else
    static_cast<void>(reason);
    return true;
#endif
}

CompletedRun run_to_completion(const std::vector<std::string>& arguments,
                               const std::filesystem::path& directory,
                               std::string_view name) {
    CompletedRun completed;
    const std::filesystem::path stdout_path = directory / (std::string{name} + ".stdout.txt");
    const std::filesystem::path stderr_path = directory / (std::string{name} + ".stderr.txt");

    ChildProcess process;
    std::string error;
    if (!process.start(arguments, stdout_path, stderr_path, true, error)) {
        ADD_FAILURE() << "cannot start the CLI: " << error;
        return completed;
    }
    completed.exited = process.wait(std::chrono::milliseconds{120 * 1000}, completed.exit_code);
    if (!completed.exited) {
        static_cast<void>(process.kill(error));
        ADD_FAILURE() << "the CLI did not exit within 120 s";
    }
    completed.out = read_text_file(stdout_path);
    completed.err = read_text_file(stderr_path);
    return completed;
}

bool wait_for_output(const std::filesystem::path& output_path,
                     std::string_view marker,
                     ChildProcess& child,
                     std::chrono::milliseconds timeout,
                     std::string& error) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        const std::optional<std::string> text = read_text_file_shared(output_path);
        if (text.has_value() && text->find(marker) != std::string::npos) {
            return true;
        }
        int exit_code = 0;
        if (child.try_wait(exit_code)) {
            error = "the child exited with code " + std::to_string(exit_code) +
                    " before printing '" + std::string{marker} + "'";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    error = "the child did not print '" + std::string{marker} + "' within the timeout";
    return false;
}

std::int64_t wait_for_durable(const std::string& output_path,
                              std::int64_t threshold,
                              ChildProcess& process,
                              std::string& error) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
    while (std::chrono::steady_clock::now() < deadline) {
        const std::optional<flowget::ResumeState> state = read_sidecar_state(output_path);
        if (state.has_value() && state->bytes_done() >= threshold) {
            return state->bytes_done();
        }
        int exit_code = 0;
        if (process.try_wait(exit_code)) {
            error = "the CLI exited with code " + std::to_string(exit_code) +
                    " before the checkpoint threshold";
            return -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
    }
    error = "the sidecar did not reach the checkpoint threshold within 60 s";
    return -1;
}

} // namespace flowget::test
