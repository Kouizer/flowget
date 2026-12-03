// Real-process tests for the resume user surface: the CLI is started as a child process, the
// transfer is interrupted at a checkpoint threshold (never after a fixed sleep), and the same
// command is run again to prove that the bytes on disk were kept.
//
// Why a child process instead of calling Downloader directly: the Windows Ctrl+C path only exists
// in the CLI (SetConsoleCtrlHandler), and a killed process cannot be simulated in-process without
// leaving the output file and sidecar in an OS-defined state.

#include <flowget/download.h>
#include <flowget/downloader.h>
#include <flowget/http_client.h>
#include <flowget/resume_state.h>
#include <flowget/sha256.h>

#include "support/child_process.h"
#include "support/http_test_server.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadOptions;
using flowget::DownloadProgress;
using flowget::DownloadSummary;
using flowget::HttpClient;
using flowget::HttpError;
using flowget::test::ChildProcess;
using flowget::test::CompletedRun;
using flowget::test::from_utf8;
using flowget::test::hash_of_file;
using flowget::test::hash_of_payload;
using flowget::test::HttpTestServer;
using flowget::test::make_payload;
using flowget::test::read_sidecar_state;
using flowget::test::read_text_file;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::run_to_completion;
using flowget::test::TempDir;
using flowget::test::to_utf8;
using flowget::test::wait_for_durable;

constexpr std::size_t kMiB = 1024 * 1024;
constexpr std::size_t kPayloadSize = 8 * kMiB;
constexpr int kConnections = 4;
// Per connection, so the whole transfer is ~2 MiB/s: the 2 s checkpoint interval lands at ~50% of
// the file, which leaves a large, unambiguous resumable remainder.
constexpr std::size_t kThrottleBytesPerSecond = 512 * 1024;
constexpr double kInterruptFraction = 0.20;
constexpr const char* kEtag = "\"process-v1\"";
constexpr const char* kLastModified = "Tue, 17 Nov 2026 10:00:00 GMT";

std::vector<std::string> get_args(const std::string& url, const std::string& output_path) {
    return {"get", url, "-o", output_path, "--connections", std::to_string(kConnections)};
}

// The retry wait test must reach the single-stream path, which is also what `--connections 1` does.
std::vector<std::string> single_stream_args(const std::string& url,
                                            const std::string& output_path) {
    return {"get", url, "-o", output_path, "--connections", "1"};
}

// The CLI prints "Resuming from %.1f MiB"; reproduce the same formatting so the assertion compares
// the user-visible number, not a rounded approximation.
std::string resume_line(std::int64_t bytes) {
    char buffer[64] = {};
    const int written = std::snprintf(buffer,
                                      sizeof(buffer),
                                      "Resuming from %.1f MiB",
                                      static_cast<double>(bytes) / (1024.0 * 1024.0));
    return written > 0 ? std::string{buffer, static_cast<std::size_t>(written)} : std::string{};
}

std::int64_t interrupt_threshold() {
    return static_cast<std::int64_t>(static_cast<double>(kPayloadSize) * kInterruptFraction);
}

Response ranged_response(const std::string& payload) {
    Response response;
    response.status = 200;
    response.honor_range = true;
    response.body = payload;
    response.headers["ETag"] = kEtag;
    response.headers["Last-Modified"] = kLastModified;
    response.throttle_bytes_per_second = kThrottleBytesPerSecond;
    return response;
}

// Leaves a valid sidecar and a preallocated partial file behind by cancelling the in-process
// downloader at 40%. Used by the --no-resume test, where the point is the flag, not the kill path.
void create_partial_download(const std::string& url, const std::string& output_path) {
    DownloadOptions options;
    options.url = url;
    options.output_path = output_path;
    options.connections = kConnections;

    std::atomic<bool> cancel{false};
    HttpClient client;
    flowget::Downloader downloader{client};
    const DownloadSummary summary = downloader.download(
        options,
        [&cancel](const DownloadProgress& progress) {
            const auto threshold =
                static_cast<std::int64_t>(static_cast<double>(kPayloadSize) * 0.40);
            if (progress.bytes_written >= threshold) {
                cancel.store(true);
            }
        },
        &cancel);
    EXPECT_EQ(summary.http.error, HttpError::aborted) << summary.message;
}

TEST(ProcessResume, KillAndResumeMatchesTheSourceHash) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::filesystem::path& directory = temp.path();
    const std::string output_path = to_utf8(directory / "kill.bin");
    const std::string url = server.url("/kill.bin");
    const std::filesystem::path stdout_path = directory / "kill.stdout.txt";
    const std::filesystem::path stderr_path = directory / "kill.stderr.txt";

    ChildProcess process;
    std::string error;
    ASSERT_TRUE(process.start(get_args(url, output_path), stdout_path, stderr_path, true, error))
        << error;

    ASSERT_GE(wait_for_durable(output_path, interrupt_threshold(), process, error), 0) << error;
    ASSERT_TRUE(process.kill(error)) << error;

    // Read after the process is gone: a checkpoint may have landed between the poll and the kill,
    // and the resumed line must match what is actually on disk.
    const std::optional<flowget::ResumeState> state = read_sidecar_state(output_path);
    ASSERT_TRUE(state.has_value()) << "the killed run left no readable sidecar";
    const std::int64_t killed_at = state->bytes_done();
    ASSERT_GT(killed_at, 0);
    ASSERT_LT(killed_at, static_cast<std::int64_t>(payload.size()));

    const CompletedRun resumed = run_to_completion(get_args(url, output_path), directory, "resume");
    ASSERT_TRUE(resumed.exited);
    EXPECT_EQ(resumed.exit_code, 0) << resumed.err;
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    EXPECT_FALSE(std::filesystem::exists(from_utf8(flowget::resume_sidecar_path(output_path))));
    EXPECT_NE(resumed.err.find(resume_line(killed_at)), std::string::npos) << resumed.err;
}

TEST(ProcessResume, InterruptExitsWith130AndResumes) {
#ifdef _WIN32
    // A ConPTY/pseudoconsole has no console window but is still a console, and AllocConsole then
    // fails with ERROR_ACCESS_DENIED. Try only when there is no window, then let the delivery
    // attempt below decide whether the path is testable.
    if (::GetConsoleWindow() == nullptr) {
        static_cast<void>(::AllocConsole());
    }
#endif

    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::filesystem::path& directory = temp.path();
    const std::string output_path = to_utf8(directory / "interrupt.bin");
    const std::string url = server.url("/interrupt.bin");
    const std::filesystem::path stdout_path = directory / "interrupt.stdout.txt";
    const std::filesystem::path stderr_path = directory / "interrupt.stderr.txt";

    ChildProcess process;
    std::string error;
    ASSERT_TRUE(process.start(get_args(url, output_path), stdout_path, stderr_path, false, error))
        << error;

    ASSERT_GE(wait_for_durable(output_path, interrupt_threshold(), process, error), 0) << error;

#ifdef _WIN32
    if (!process.send_interrupt(error)) {
        static_cast<void>(process.kill(error));
        GTEST_SKIP() << "Windows Ctrl+C could not be delivered automatically (" << error
                     << "); the kill test still proves resume, so this path is manually verified";
    }
#else
    ASSERT_TRUE(process.send_interrupt(error)) << error;
#endif

    int exit_code = -1;
    ASSERT_TRUE(process.wait(std::chrono::milliseconds{120 * 1000}, exit_code))
        << "the CLI ignored the interrupt";
    EXPECT_EQ(exit_code, 130);

    const std::optional<flowget::ResumeState> state = read_sidecar_state(output_path);
    ASSERT_TRUE(state.has_value()) << "the interrupted run left no readable sidecar";
    const std::int64_t interrupted_at = state->bytes_done();

    const CompletedRun resumed = run_to_completion(get_args(url, output_path), directory, "resume");
    ASSERT_TRUE(resumed.exited);
    EXPECT_EQ(resumed.exit_code, 0) << resumed.err;
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    EXPECT_FALSE(std::filesystem::exists(from_utf8(flowget::resume_sidecar_path(output_path))));
    EXPECT_NE(resumed.err.find(resume_line(interrupted_at)), std::string::npos) << resumed.err;
}

TEST(ProcessResume, InterruptDuringTheRetryAfterWaitExitsWithinTwoSeconds) {
#ifdef _WIN32
    if (::GetConsoleWindow() == nullptr) {
        static_cast<void>(::AllocConsole());
    }
#endif

    const std::string payload = make_payload(kPayloadSize);
    std::atomic<bool> retry_seen{false};
    HttpTestServer server([&payload, &retry_seen](const Request& request) {
        Response response;
        if (request.index == 0) {
            // Serve a prefix, then drop: the engine publishes a durable checkpoint and retries.
            response.status = 200;
            response.body = payload;
            response.headers["ETag"] = kEtag;
            response.headers["Last-Modified"] = kLastModified;
            response.throttle_bytes_per_second = kThrottleBytesPerSecond;
            response.drop_after_bytes = 512 * 1024;
            return response;
        }
        // The retry gets a throttle answer with a 30 s Retry-After: the engine waits.
        response.status = 503;
        response.retry_after = "30";
        response.body = "busy";
        retry_seen.store(true);
        return response;
    });

    const TempDir temp;
    const std::filesystem::path& directory = temp.path();
    const std::string output_path = to_utf8(directory / "retry-wait.bin");
    const std::string url = server.url("/retry-wait.bin");
    const std::filesystem::path stdout_path = directory / "retry-wait.stdout.txt";
    const std::filesystem::path stderr_path = directory / "retry-wait.stderr.txt";

    ChildProcess process;
    std::string error;
    ASSERT_TRUE(
        process.start(single_stream_args(url, output_path), stdout_path, stderr_path, false, error))
        << error;

    // Wait for the 503 request (the engine is entering the Retry-After wait) and a durable prefix.
    std::int64_t durable = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
    while (std::chrono::steady_clock::now() < deadline) {
        if (retry_seen.load(std::memory_order_relaxed)) {
            const std::optional<flowget::ResumeState> state = read_sidecar_state(output_path);
            if (state.has_value()) {
                durable = state->bytes_done();
            }
            if (durable > 0) {
                break;
            }
        }
        int exit_code = 0;
        if (process.try_wait(exit_code)) {
            FAIL() << "the CLI exited with code " << exit_code
                   << " before the retry wait (stderr: " << read_text_file(stderr_path) << ")";
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    ASSERT_GT(durable, 0) << "no durable checkpoint before the Retry-After wait";

#ifdef _WIN32
    if (!process.send_interrupt(error)) {
        static_cast<void>(process.kill(error));
        GTEST_SKIP() << "Windows Ctrl+C could not be delivered automatically (" << error
                     << "); the single-stream retry wait is covered by the integration tests";
    }
#else
    ASSERT_TRUE(process.send_interrupt(error)) << error;
#endif

    const auto interrupted_at = std::chrono::steady_clock::now();
    int exit_code = -1;
    ASSERT_TRUE(process.wait(std::chrono::milliseconds{2000}, exit_code))
        << "Ctrl+C during the Retry-After wait took longer than 2 s";
    EXPECT_LT(std::chrono::steady_clock::now() - interrupted_at, std::chrono::milliseconds{2000});
    EXPECT_EQ(exit_code, 130);

    const std::optional<flowget::ResumeState> state = read_sidecar_state(output_path);
    ASSERT_TRUE(state.has_value()) << "the interrupted run must keep its sidecar";
    EXPECT_EQ(state->bytes_done(), durable);
    EXPECT_TRUE(std::filesystem::exists(from_utf8(output_path)));
}

TEST(ProcessResume, SegmentedInterruptDuringTheRetryAfterWaitExitsWithinTwoSeconds) {
#ifdef _WIN32
    if (::GetConsoleWindow() == nullptr) {
        static_cast<void>(::AllocConsole());
    }
#endif

    // Same promise as the single-stream test above, but through the segmented engine: one segment
    // writes a durable prefix and drops, the rest answer 503 with a 30 s Retry-After. Ctrl+C must
    // still land within 2 s while every task is waiting.
    const std::string payload = make_payload(kPayloadSize);
    std::atomic<bool> retry_seen{false};
    std::atomic<int> segment_requests{0};
    HttpTestServer server([&payload, &retry_seen, &segment_requests](const Request& request) {
        Response response;
        if (request.index <= 1) {
            // HEAD and the ranged 0-0 probe describe the representation.
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            response.headers["ETag"] = kEtag;
            response.headers["Last-Modified"] = kLastModified;
            return response;
        }
        if (segment_requests.fetch_add(1) == 0) {
            // The first segment writes a prefix, then drops: a durable checkpoint exists before the
            // retry wait starts.
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            response.headers["ETag"] = kEtag;
            response.throttle_bytes_per_second = kThrottleBytesPerSecond;
            response.drop_after_bytes = 512 * 1024;
            return response;
        }
        response.status = 503;
        response.retry_after = "30";
        response.body = "busy";
        retry_seen.store(true);
        return response;
    });

    const TempDir temp;
    const std::filesystem::path& directory = temp.path();
    const std::string output_path = to_utf8(directory / "segmented-retry-wait.bin");
    const std::string url = server.url("/segmented-retry-wait.bin");
    const std::filesystem::path stdout_path = directory / "segmented-retry-wait.stdout.txt";
    const std::filesystem::path stderr_path = directory / "segmented-retry-wait.stderr.txt";

    ChildProcess process;
    std::string error;
    ASSERT_TRUE(process.start(get_args(url, output_path), stdout_path, stderr_path, false, error))
        << error;

    std::int64_t durable = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
    while (std::chrono::steady_clock::now() < deadline) {
        if (retry_seen.load(std::memory_order_relaxed)) {
            const std::optional<flowget::ResumeState> state = read_sidecar_state(output_path);
            if (state.has_value()) {
                durable = state->bytes_done();
            }
            if (durable > 0) {
                break;
            }
        }
        int exit_code = 0;
        if (process.try_wait(exit_code)) {
            FAIL() << "the CLI exited with code " << exit_code
                   << " before the retry wait (stderr: " << read_text_file(stderr_path) << ")";
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    ASSERT_GT(durable, 0) << "no durable checkpoint before the segmented Retry-After wait";

#ifdef _WIN32
    if (!process.send_interrupt(error)) {
        static_cast<void>(process.kill(error));
        GTEST_SKIP() << "Windows Ctrl+C could not be delivered automatically (" << error
                     << "); the segmented retry wait is covered by the integration tests";
    }
#else
    ASSERT_TRUE(process.send_interrupt(error)) << error;
#endif

    const auto interrupted_at = std::chrono::steady_clock::now();
    int exit_code = -1;
    ASSERT_TRUE(process.wait(std::chrono::milliseconds{2000}, exit_code))
        << "Ctrl+C during the segmented Retry-After wait took longer than 2 s";
    EXPECT_LT(std::chrono::steady_clock::now() - interrupted_at, std::chrono::milliseconds{2000});
    EXPECT_EQ(exit_code, 130);

    const std::optional<flowget::ResumeState> state = read_sidecar_state(output_path);
    ASSERT_TRUE(state.has_value()) << "the interrupted run must keep its sidecar";
    EXPECT_EQ(state->bytes_done(), durable);
    EXPECT_TRUE(std::filesystem::exists(from_utf8(output_path)));
}

TEST(ProcessResume, NoResumeDeletesTheSidecarAndStartsOver) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::filesystem::path& directory = temp.path();
    const std::string output_path = to_utf8(directory / "fresh.bin");
    const std::string url = server.url("/fresh.bin");

    create_partial_download(url, output_path);
    const std::optional<flowget::ResumeState> partial = read_sidecar_state(output_path);
    ASSERT_TRUE(partial.has_value()) << "the in-process run left no usable sidecar";
    ASSERT_GT(partial->bytes_done(), 0);

    std::vector<std::string> arguments = get_args(url, output_path);
    arguments.emplace_back("--no-resume");
    const CompletedRun completed = run_to_completion(arguments, directory, "fresh");
    ASSERT_TRUE(completed.exited);
    EXPECT_EQ(completed.exit_code, 0) << completed.err;
    EXPECT_EQ(completed.err.find("Resuming from"), std::string::npos)
        << "--no-resume must not announce a resume: " << completed.err;
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    EXPECT_FALSE(std::filesystem::exists(from_utf8(flowget::resume_sidecar_path(output_path))));
}

} // namespace
