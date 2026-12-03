// S6b1 retry integration tests. They exercise the real engine against the in-process test server:
// single-stream retries (--connections 1) and the probe retry on the 8-connection path that falls
// back to a single stream. The segmented engine itself is S6b2 and is not touched here.

#include <flowget/download.h>
#include <flowget/downloader.h>
#include <flowget/http_client.h>
#include <flowget/resume_state.h>
#include <flowget/retry_policy.h>
#include <flowget/sha256.h>
#include <flowget/single_stream_download.h>

#include "support/http_test_server.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

namespace {

using flowget::DownloadOptions;
using flowget::DownloadSummary;
using flowget::HttpClient;
using flowget::HttpError;
using flowget::SingleStreamDownloader;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;

constexpr std::size_t kKiB = 1024;
constexpr std::size_t kMiB = 1024 * kKiB;

std::string make_payload(std::size_t size) {
    std::string payload(size, '\0');
    std::uint64_t state = 0x9e3779b97f4a7c15ULL;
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

std::string read_file(const std::string& utf8_path) {
    std::ifstream file{from_utf8(utf8_path), std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

bool file_exists(const std::string& utf8_path) {
    return std::filesystem::exists(from_utf8(utf8_path));
}

bool sidecar_exists(const std::string& output_path) {
    return file_exists(flowget::resume_sidecar_path(output_path));
}

std::string hash_of(const std::string& contents) {
    return flowget::Sha256::hex_digest(contents.data(), contents.size());
}

// Test speed knob: the production defaults are seconds, the behaviour under test is the same. The
// budgets (attempts/wall) keep their production values on purpose.
flowget::RetrySettings fast_retry() {
    flowget::RetrySettings settings;
    settings.base_backoff = std::chrono::milliseconds{1};
    settings.backoff_cap = std::chrono::milliseconds{4};
    settings.retry_after_floor = std::chrono::milliseconds{1};
    return settings;
}

DownloadOptions make_options(const HttpTestServer& server,
                             const std::filesystem::path& directory,
                             std::string_view name) {
    DownloadOptions options;
    options.url = server.url("/" + std::string{name});
    options.output_path = to_utf8(directory / std::string{name});
    options.retry = fast_retry();
    return options;
}

class RetrySingleStream : public ::testing::Test {
protected:
    flowget::test::TempDir temp_dir_;
};

class RetryEightConnections : public ::testing::Test {
protected:
    flowget::test::TempDir temp_dir_;
};

// Start of the `Range: bytes=<start>-` request, when present.
std::optional<std::int64_t> range_start(const Request& request) {
    const auto iterator = request.headers.find("range");
    if (iterator == request.headers.end()) {
        return std::nullopt;
    }
    constexpr std::string_view kPrefix = "bytes=";
    const std::string_view value = iterator->second;
    if (value.rfind(kPrefix, 0) != 0) {
        return std::nullopt;
    }
    std::int64_t first = 0;
    const char* const begin = value.data() + kPrefix.size();
    const auto [parsed_end, error] = std::from_chars(begin, value.data() + value.size(), first);
    if (error != std::errc{} || parsed_end == begin) {
        return std::nullopt;
    }
    return first;
}

struct CapturedRequests {
    void add(const Request& request) {
        const std::lock_guard<std::mutex> lock{mutex};
        requests.push_back(request);
    }

    [[nodiscard]] std::vector<Request> snapshot() const {
        const std::lock_guard<std::mutex> lock{mutex};
        return requests;
    }

    mutable std::mutex mutex;
    std::vector<Request> requests;
};

// A dropped body after `drop_after` bytes: the transport reports connect/recv and the engine
// publishes the durable prefix before retrying.
constexpr std::size_t kDropAfterBytes = 256 * kKiB;

TEST_F(RetrySingleStream, DroppedTransferResumesFromDone) {
    const std::string payload = make_payload(2 * kMiB);
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.body = payload;
        response.honor_range = true;
        response.headers["ETag"] = "\"retry-v1\"";
        if (request.index == 0) {
            response.drop_after_bytes = kDropAfterBytes;
        }
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "resume-from-done.bin");

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(summary.bytes_written, static_cast<std::int64_t>(payload.size()));
    EXPECT_TRUE(summary.resumed);
    EXPECT_GT(summary.resumed_from_bytes, 0);
    EXPECT_EQ(read_file(options.output_path), payload);
    EXPECT_EQ(hash_of(read_file(options.output_path)), hash_of(payload));
    EXPECT_FALSE(sidecar_exists(options.output_path));

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_GE(requests.size(), 2U);
    const std::optional<std::int64_t> resumed_at = range_start(requests[1]);
    ASSERT_TRUE(resumed_at.has_value());
    EXPECT_EQ(*resumed_at, summary.resumed_from_bytes);
    EXPECT_NE(requests[1].headers.count("if-range"), 0U);
}

TEST_F(RetrySingleStream, TwentyDisconnectsWithProgressComplete) {
    // 8 MiB and 20 drops of 256 KiB: every attempt advances the durable high-water by at least
    // kProgressResetBytes, so the retry budget is reset each time and the 21st request completes.
    const std::string payload = make_payload(8 * kMiB);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        response.body = payload;
        response.honor_range = true;
        response.headers["ETag"] = "\"retry-v1\"";
        if (request.index < 20) {
            response.drop_after_bytes = kDropAfterBytes;
        }
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "twenty-drops.bin");

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(server.request_count(), 21U);
    EXPECT_EQ(read_file(options.output_path), payload);
    EXPECT_EQ(hash_of(read_file(options.output_path)), hash_of(payload));
    EXPECT_FALSE(sidecar_exists(options.output_path));
}

TEST_F(RetrySingleStream, RetryAfterZeroCompletes) {
    const std::string payload = make_payload(128 * kKiB);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        if (request.index == 0) {
            response.status = 429;
            response.retry_after = "0";
            response.body = "busy";
            return response;
        }
        response.body = payload;
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "retry-after-zero.bin");

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(server.request_count(), 2U);
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(RetrySingleStream, ServiceUnavailableWaitsAtLeastOneSecond) {
    const std::string payload = make_payload(64 * kKiB);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        if (request.index == 0) {
            response.status = 503;
            response.retry_after = "1";
            response.body = "busy";
            return response;
        }
        response.body = payload;
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "retry-after-one.bin");

    const auto started = std::chrono::steady_clock::now();
    const DownloadSummary summary = downloader.download(options);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(server.request_count(), 2U);
    EXPECT_GE(elapsed, std::chrono::milliseconds{900});
    EXPECT_LT(elapsed, std::chrono::seconds{10});
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(RetrySingleStream, ServerErrorIsRetried) {
    const std::string payload = make_payload(64 * kKiB);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        if (request.index == 0) {
            response.status = 500;
            response.body = "boom";
            return response;
        }
        response.body = payload;
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "server-error.bin");

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(server.request_count(), 2U);
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(RetrySingleStream, NotFoundIsNotRetried) {
    HttpTestServer server([](const Request&) {
        Response response;
        response.status = 404;
        response.body = "gone";
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "not-found.bin");

    const DownloadSummary summary = downloader.download(options);

    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(summary.http.error, HttpError::http_status);
    EXPECT_EQ(summary.http.response.status, 404L);
    EXPECT_EQ(server.request_count(), 1U);
    EXPECT_FALSE(file_exists(options.output_path));
}

TEST_F(RetrySingleStream, FirstRequest403IsPermanent) {
    HttpTestServer server([](const Request&) {
        Response response;
        response.status = 403;
        response.body = "denied";
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "forbidden.bin");

    const DownloadSummary summary = downloader.download(options);

    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(summary.http.error, HttpError::http_status);
    EXPECT_EQ(summary.http.response.status, 403L);
    EXPECT_EQ(server.request_count(), 1U);
    EXPECT_FALSE(file_exists(options.output_path));
}

TEST_F(RetrySingleStream, 403AfterProgressIsRetriedAsThrottle) {
    const std::string payload = make_payload(1 * kMiB);
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.body = payload;
        response.headers["ETag"] = "\"retry-v1\"";
        if (request.index == 0) {
            response.honor_range = true;
            response.drop_after_bytes = kDropAfterBytes;
            return response;
        }
        if (request.index == 1) {
            // A 403 must not go through the range slicer: the error body is not the resource, and
            // slicing a leftover sidecar offset against a short body would turn it into a 416.
            response.status = 403;
            response.body = "slow down";
            return response;
        }
        response.honor_range = true;
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "throttle-after-progress.bin");

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message
                              << " error=" << flowget::http_error_name(summary.http.error)
                              << " status=" << summary.http.response.status
                              << " requests=" << server.request_count();
    EXPECT_EQ(server.request_count(), 3U);
    EXPECT_EQ(read_file(options.output_path), payload);

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 3U);
    EXPECT_TRUE(range_start(requests[2]).has_value());
}

TEST_F(RetrySingleStream, RetryAfterOverSixtySecondsIsCappedAndLogged) {
    // The production cap is 60 s (covered by the unit test); this run lowers it to 40 ms so the
    // suite does not wait a minute while still exercising the same clip + warn path.
    const std::string payload = make_payload(64 * kKiB);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        if (request.index == 0) {
            response.status = 503;
            response.retry_after = "120";
            response.body = "busy";
            return response;
        }
        response.body = payload;
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "retry-after-cap.bin");
    options.retry.retry_after_cap = std::chrono::milliseconds{40};

    std::ostringstream captured_log;
    const auto previous_logger = spdlog::default_logger();
    auto logger = std::make_shared<spdlog::logger>(
        "retry-cap-test", std::make_shared<spdlog::sinks::ostream_sink_mt>(captured_log));
    logger->set_level(spdlog::level::trace);
    spdlog::set_default_logger(logger);

    const auto started = std::chrono::steady_clock::now();
    const DownloadSummary summary = downloader.download(options);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    spdlog::set_default_logger(previous_logger);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_LT(elapsed, std::chrono::seconds{2});
    const std::string log = captured_log.str();
    EXPECT_NE(log.find("capped"), std::string::npos) << log;
    std::size_t occurrences = 0;
    for (std::size_t position = 0; (position = log.find("capped", position)) != std::string::npos;
         position += 6) {
        ++occurrences;
    }
    EXPECT_EQ(occurrences, 1U) << log;
}

TEST_F(RetrySingleStream, ServerIgnoringRangeAndDroppingTerminates) {
    // Every answer is 200 and restarts from byte zero; the server is never allowed to reset the
    // retry budget by rewriting the same prefix. The download must fail after the no-progress
    // budget instead of looping forever.
    const std::string payload = make_payload(1 * kMiB);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.body = payload;
        response.headers["ETag"] = "\"no-range-v1\"";
        // honor_range stays false: Range is ignored, the whole body starts at zero.
        response.drop_after_bytes = 128 * kKiB;
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "ignores-range-drops.bin");

    const auto started = std::chrono::steady_clock::now();
    const DownloadSummary summary = downloader.download(options);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    EXPECT_FALSE(summary.ok());
    EXPECT_LT(elapsed, std::chrono::seconds{20});
    // One progressed attempt plus at most five no-progress attempts; the exact count depends on
    // how many bytes reached the client before the abrupt close.
    EXPECT_GE(server.request_count(), 2U);
    EXPECT_LE(server.request_count(), 7U);
}

TEST_F(RetrySingleStream, ServerAlwaysContradictsTheSidecarTerminates) {
    // A server that answers every ranged request with a 206 for the wrong range and every plain
    // request with a partial body used to reset the budget through the free restart_fresh path:
    // each cycle wrote another 128 KiB, published a checkpoint, and the next resume restarted
    // again. The free restart is now one-shot; the download must terminate with an error.
    const std::string payload = make_payload(4 * kMiB);
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.body = payload;
        response.headers["ETag"] = "\"contradict-v1\"";
        if (request.headers.count("range") != 0U) {
            // 206 whose Content-Range starts at zero: it contradicts every resume offset.
            response.status = 206;
            response.headers["Content-Range"] = "bytes 0-" + std::to_string(kDropAfterBytes - 1) +
                                                "/" + std::to_string(payload.size());
            response.body = payload.substr(0, kDropAfterBytes);
            return response;
        }
        // A plain request makes progress, then drops: enough to publish a fresh checkpoint that the
        // next ranged request contradicts again.
        response.status = 200;
        response.drop_after_bytes = kDropAfterBytes;
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "contradicting-sidecar.bin");

    // A valid sidecar with 1 MiB durable: the first attempt really is a resume.
    const std::int64_t durable = 1 * kMiB;
    {
        std::ofstream file{from_utf8(options.output_path), std::ios::binary | std::ios::trunc};
    }
    std::error_code resized;
    std::filesystem::resize_file(from_utf8(options.output_path), payload.size(), resized);
    ASSERT_FALSE(resized) << resized.message();
    flowget::ResumeState state;
    state.url = options.url;
    state.total_bytes = static_cast<std::int64_t>(payload.size());
    state.etag = "\"contradict-v1\"";
    state.segments = {flowget::ResumeSegment{0, state.total_bytes, durable}};
    {
        std::ofstream sidecar{from_utf8(flowget::resume_sidecar_path(options.output_path)),
                              std::ios::binary | std::ios::trunc};
        sidecar << flowget::serialize_resume_state(state);
    }

    const auto started = std::chrono::steady_clock::now();
    const DownloadSummary summary = downloader.download(options);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    EXPECT_FALSE(summary.ok());
    EXPECT_LT(elapsed, std::chrono::seconds{20});
    EXPECT_LE(server.request_count(), 6U);
    EXPECT_NE(summary.message.find("contradict"), std::string::npos) << summary.message;
}

TEST_F(RetrySingleStream, ValidatorlessDropStartsFromZero) {
    const std::string payload = make_payload(512 * kKiB);
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.body = payload;
        // No ETag and no Last-Modified: S5 writes no sidecar, so the retry must not send Range.
        if (request.index == 0) {
            response.drop_after_bytes = kDropAfterBytes;
        }
        return response;
    });

    HttpClient client;
    SingleStreamDownloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "no-validator.bin");

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_FALSE(summary.resumed);
    EXPECT_EQ(read_file(options.output_path), payload);
    EXPECT_EQ(hash_of(read_file(options.output_path)), hash_of(payload));
    EXPECT_FALSE(sidecar_exists(options.output_path));

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 2U);
    EXPECT_EQ(requests[1].headers.count("range"), 0U);
}

// The 8-connection entry point probes first and, for a file below the minimum segment size, falls
// back to the single stream. Both the authoritative probe request and the fallback stream must
// retry, and the stream must resume from its durable offset (S6b1 spec, test list).
TEST_F(RetryEightConnections, ProbeAndFallbackStreamAreRetried) {
    const std::string payload = make_payload(512 * kKiB);
    CapturedRequests captured;
    std::atomic<int> probe_attempts{0};
    HttpTestServer server([&](const Request& request) {
        captured.add(request);
        Response response;
        if (request.method == "HEAD") {
            response.status = 405;
            return response;
        }
        const std::optional<std::int64_t> range = range_start(request);
        if (range.has_value() && *range != 0) {
            // Fallback stream resume: slice the payload from the durable offset.
            response.body = payload;
            response.honor_range = true;
            response.headers["ETag"] = "\"retry-v1\"";
            return response;
        }
        if (range.has_value()) {
            // Authoritative probe request: fail once, then announce a small ranged resource.
            if (probe_attempts.fetch_add(1) == 0) {
                response.status = 503;
                response.body = "busy";
                return response;
            }
            response.status = 206;
            response.headers["Content-Range"] = "bytes 0-0/" + std::to_string(payload.size());
            response.headers["ETag"] = "\"retry-v1\"";
            response.body = payload.substr(0, 1);
            return response;
        }
        // First fallback stream request: serve a prefix, then drop so a durable offset exists.
        response.body = payload;
        response.headers["ETag"] = "\"retry-v1\"";
        response.drop_after_bytes = kDropAfterBytes;
        return response;
    });

    HttpClient client;
    flowget::Downloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "eight-connections.bin");
    options.connections = 8;

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_EQ(probe_attempts.load(), 2);
    EXPECT_EQ(read_file(options.output_path), payload);
    EXPECT_EQ(hash_of(read_file(options.output_path)), hash_of(payload));
    EXPECT_FALSE(sidecar_exists(options.output_path));

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 5U);
    const std::optional<std::int64_t> resumed_at = range_start(requests.back());
    ASSERT_TRUE(resumed_at.has_value());
    EXPECT_GT(*resumed_at, 0);
    EXPECT_NE(requests.back().headers.count("if-range"), 0U);
}

TEST_F(RetryEightConnections, ProbePermanentStatusIsNotRetried) {
    std::atomic<int> ranged_attempts{0};
    HttpTestServer server([&ranged_attempts](const Request& request) {
        Response response;
        if (request.method == "HEAD") {
            response.status = 405;
            return response;
        }
        ranged_attempts.fetch_add(1);
        response.status = 404;
        response.body = "gone";
        return response;
    });

    HttpClient client;
    flowget::Downloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "eight-connections-404.bin");
    options.connections = 8;

    const DownloadSummary summary = downloader.download(options);

    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(summary.http.error, HttpError::http_status);
    EXPECT_EQ(ranged_attempts.load(), 1);
    EXPECT_EQ(server.request_count(), 2U);
    EXPECT_FALSE(file_exists(options.output_path));
}

TEST_F(RetryEightConnections, ProbeExhaustionReportsTheFinalFailure) {
    std::atomic<int> ranged_attempts{0};
    HttpTestServer server([&ranged_attempts](const Request& request) {
        Response response;
        if (request.method == "HEAD") {
            response.status = 405;
            return response;
        }
        ranged_attempts.fetch_add(1);
        response.status = 503;
        response.retry_after = "0";
        response.body = "busy";
        return response;
    });

    HttpClient client;
    flowget::Downloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "eight-connections-busy.bin");
    options.connections = 8;

    const DownloadSummary summary = downloader.download(options);

    // After the no-progress budget the reported result is exactly the pre-S6 probe failure: the
    // downloader reports the probe's HttpError and does not start a data request.
    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(summary.http.error, HttpError::http_status);
    EXPECT_EQ(ranged_attempts.load(), flowget::kMaxConsecutiveNoProgressAttempts);
    EXPECT_EQ(server.request_count(), 6U);
    EXPECT_FALSE(file_exists(options.output_path));
}

} // namespace
