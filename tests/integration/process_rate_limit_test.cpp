// Real-process tests for `get --rate-limit`: the CLI is started as a child process so the flag is
// exercised end to end (argument parsing, the shared limiter in the engine, Ctrl+C during a pause).
// The timing assertions follow S6c P6: the lower bound (the rate is never exceeded) is strict, the
// upper bound is generous because process start-up, antivirus and sanitizers all add overhead.

#include <flowget/resume_state.h>

#include "support/child_process.h"
#include "support/http_test_server.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::ResumeState;
using flowget::test::ChildProcess;
using flowget::test::CompletedRun;
using flowget::test::ensure_console;
using flowget::test::from_utf8;
using flowget::test::hash_of_file;
using flowget::test::hash_of_payload;
using flowget::test::HttpTestServer;
using flowget::test::make_payload;
using flowget::test::read_sidecar_state;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::run_to_completion;
using flowget::test::TempDir;
using flowget::test::to_utf8;
using flowget::test::wait_for_durable;

constexpr std::size_t kMiB = 1024 * 1024;
constexpr std::int64_t kPayloadSize = 512 * 1024;
constexpr std::uint64_t kRate = 256 * 1024;
constexpr const char* kEtag = "\"process-rate-v1\"";
constexpr const char* kLastModified = "Tue, 17 Nov 2026 10:00:00 GMT";

// Mirrors RateLimiter::capacity(): clamp(rate / 10, 1 KiB, 1 MiB). The debt rule lets the first
// chunk overshoot the bucket, so the expected duration subtracts one capacity.
std::int64_t expected_ms(std::int64_t size, std::uint64_t rate) {
    const std::int64_t capacity =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(rate / 10), 1024, 1024 * 1024);
    return (size - capacity) * 1000 / static_cast<std::int64_t>(rate);
}

std::vector<std::string> get_args(const std::string& url,
                                  const std::string& output_path,
                                  int connections,
                                  const std::string& rate) {
    return {"get",
            url,
            "-o",
            output_path,
            "--connections",
            std::to_string(connections),
            "--rate-limit",
            rate};
}

Response ranged_response(const std::string& payload, std::size_t throttle = 0) {
    Response response;
    response.status = 200;
    response.honor_range = true;
    response.body = payload;
    response.headers["ETag"] = kEtag;
    response.headers["Last-Modified"] = kLastModified;
    response.throttle_bytes_per_second = throttle;
    return response;
}

std::int64_t elapsed_ms_since(std::chrono::steady_clock::time_point started) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                 started)
        .count();
}

TEST(ProcessRateLimit, LimitedGetTakesAtLeastTheExpectedTime) {
    const std::string payload = make_payload(static_cast<std::size_t>(kPayloadSize));
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "limited.bin");
    const std::string url = server.url("/limited.bin");

    const auto started = std::chrono::steady_clock::now();
    const CompletedRun run =
        run_to_completion(get_args(url, output_path, 4, "256K"), temp.path(), "limited");
    const std::int64_t elapsed = elapsed_ms_since(started);

    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0) << run.err;
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    const std::int64_t expected = expected_ms(kPayloadSize, kRate);
    EXPECT_GE(elapsed, expected * 95 / 100);
    EXPECT_LE(elapsed, expected * 2 + 2000);
}

TEST(ProcessRateLimit, OneAndFourConnectionsFinishInSimilarTime) {
    const std::string payload = make_payload(static_cast<std::size_t>(kPayloadSize));
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string url = server.url("/similar.bin");
    const std::int64_t expected = expected_ms(kPayloadSize, kRate);

    const auto run = [&](int connections, const std::string& name) {
        const std::string output_path = to_utf8(temp.path() / name);
        const auto started = std::chrono::steady_clock::now();
        const CompletedRun completed =
            run_to_completion(get_args(url, output_path, connections, "256K"), temp.path(), name);
        const std::int64_t elapsed = elapsed_ms_since(started);
        EXPECT_TRUE(completed.exited);
        EXPECT_EQ(completed.exit_code, 0) << completed.err;
        EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
        return elapsed;
    };

    const std::int64_t one = run(1, "similar-1.bin");
    const std::int64_t four = run(4, "similar-4.bin");

    EXPECT_GE(one, expected * 95 / 100);
    EXPECT_GE(four, expected * 95 / 100);
    EXPECT_LE(std::max(one, four) * 100, std::min(one, four) * 150);
}

TEST(ProcessRateLimit, ZeroMeansUnlimited) {
    const std::string payload = make_payload(static_cast<std::size_t>(kPayloadSize));
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "unlimited.bin");
    const std::string url = server.url("/unlimited.bin");

    const auto started = std::chrono::steady_clock::now();
    const CompletedRun run =
        run_to_completion(get_args(url, output_path, 4, "0"), temp.path(), "unlimited");
    const std::int64_t elapsed = elapsed_ms_since(started);

    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0) << run.err;
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    EXPECT_LT(elapsed, expected_ms(kPayloadSize, kRate) / 2);
}

TEST(ProcessRateLimit, InvalidValuesExitWithTwoAndTouchNothing) {
    const std::string payload = make_payload(64 * 1024);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "invalid.bin");
    const std::string url = server.url("/invalid.bin");

    const std::vector<std::string> invalid = {
        "", "abc", "-5", "1.5M", "10T", "1KB", "99999999999999999999"};

    for (std::size_t index = 0; index < invalid.size(); ++index) {
        const CompletedRun run = run_to_completion(get_args(url, output_path, 4, invalid[index]),
                                                   temp.path(),
                                                   "invalid-" + std::to_string(index));
        ASSERT_TRUE(run.exited);
        EXPECT_EQ(run.exit_code, 2) << "value: '" << invalid[index] << "'";
        EXPECT_NE(run.err.find("--rate-limit"), std::string::npos)
            << "value: '" << invalid[index] << "': " << run.err;
        EXPECT_FALSE(std::filesystem::exists(from_utf8(output_path)))
            << "value: '" << invalid[index] << "' created an output file";
    }

    // A missing value is the same user error, with the existing "missing value" message.
    std::vector<std::string> missing = get_args(url, output_path, 4, "256K");
    missing.pop_back();
    const CompletedRun run = run_to_completion(missing, temp.path(), "missing");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 2);
    EXPECT_NE(run.err.find("--rate-limit"), std::string::npos) << run.err;
    EXPECT_FALSE(std::filesystem::exists(from_utf8(output_path)));

    // Parsing happens before any network request: the server saw nothing at all.
    EXPECT_EQ(server.request_count(), 0U);
}

TEST(ProcessRateLimit, ProbeRejectsRateLimit) {
    HttpTestServer server([](const Request&) {
        Response response;
        response.body = "probe";
        return response;
    });

    const TempDir temp;
    const CompletedRun run = run_to_completion(
        {"probe", server.url("/probe.bin"), "--rate-limit", "1M"}, temp.path(), "probe");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 2);
    EXPECT_NE(run.err.find("unknown option"), std::string::npos) << run.err;
}

TEST(ProcessRateLimit, HelpDocumentsRateLimit) {
    const TempDir temp;
    const CompletedRun run = run_to_completion({"get", "--help"}, temp.path(), "help");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0);
    EXPECT_NE(run.out.find("--rate-limit"), std::string::npos) << run.out;
    EXPECT_NE(run.out.find("0 means unlimited"), std::string::npos) << run.out;
    EXPECT_EQ(run.out.find("arrive later"), std::string::npos) << run.out;
}

TEST(ProcessRateLimit, LimitedKillAndResumeMatchesTheSourceHash) {
    constexpr std::int64_t kResumeSize = 4 * 1024 * 1024;
    constexpr double kInterruptFraction = 0.20;
    const std::string payload = make_payload(static_cast<std::size_t>(kResumeSize));
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "limited-resume.bin");
    const std::string url = server.url("/limited-resume.bin");
    const std::filesystem::path stdout_path = temp.path() / "limited-resume.stdout.txt";
    const std::filesystem::path stderr_path = temp.path() / "limited-resume.stderr.txt";
    const std::vector<std::string> args = get_args(url, output_path, 4, "512K");

    ChildProcess process;
    std::string error;
    ASSERT_TRUE(process.start(args, stdout_path, stderr_path, true, error)) << error;
    const auto threshold =
        static_cast<std::int64_t>(static_cast<double>(kResumeSize) * kInterruptFraction);
    ASSERT_GE(wait_for_durable(output_path, threshold, process, error), 0) << error;
    ASSERT_TRUE(process.kill(error)) << error;

    const std::optional<ResumeState> state = read_sidecar_state(output_path);
    ASSERT_TRUE(state.has_value()) << "the killed run left no readable sidecar";
    ASSERT_GT(state->bytes_done(), 0);
    ASSERT_LT(state->bytes_done(), kResumeSize);

    const CompletedRun resumed = run_to_completion(args, temp.path(), "limited-resume-resume");
    ASSERT_TRUE(resumed.exited);
    EXPECT_EQ(resumed.exit_code, 0) << resumed.err;
    EXPECT_EQ(hash_of_file(output_path), hash_of_payload(payload));
    EXPECT_FALSE(std::filesystem::exists(from_utf8(flowget::resume_sidecar_path(output_path))));
}

TEST(ProcessRateLimit, InterruptDuringARateLimitPauseExitsWithin2s) {
    std::string error;
    if (!ensure_console(error)) {
        GTEST_SKIP() << "SKIPPED: " << error;
    }

    const std::string payload = make_payload(kMiB);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "pause-cancel.bin");
    const std::string url = server.url("/pause-cancel.bin");
    const std::filesystem::path stdout_path = temp.path() / "pause-cancel.stdout.txt";
    const std::filesystem::path stderr_path = temp.path() / "pause-cancel.stderr.txt";

    ChildProcess process;
    ASSERT_TRUE(
        process.start(get_args(url, output_path, 1, "4K"), stdout_path, stderr_path, false, error))
        << error;

    // 1 MiB at 4 KiB/s would take minutes; the first checkpoint (about 2 s) is enough.
    ASSERT_GE(wait_for_durable(output_path, 1, process, error), 0) << error;

#ifdef _WIN32
    if (!process.send_interrupt(error)) {
        static_cast<void>(process.kill(error));
        GTEST_SKIP() << "SKIPPED: Ctrl+C could not be delivered automatically (" << error
                     << "); the single-stream pause cancel is covered by the integration tests";
    }
#else
    ASSERT_TRUE(process.send_interrupt(error)) << error;
#endif

    const auto interrupted_at = std::chrono::steady_clock::now();
    int exit_code = -1;
    ASSERT_TRUE(process.wait(std::chrono::milliseconds{2000}, exit_code))
        << "Ctrl+C during a rate-limit pause took longer than 2 s";
    EXPECT_LT(elapsed_ms_since(interrupted_at), 2000);
    EXPECT_EQ(exit_code, 130);

    const std::optional<ResumeState> state = read_sidecar_state(output_path);
    ASSERT_TRUE(state.has_value()) << "the interrupted run must keep its sidecar";
    EXPECT_GT(state->bytes_done(), 0);
    EXPECT_TRUE(std::filesystem::exists(from_utf8(output_path)));
}

} // namespace
