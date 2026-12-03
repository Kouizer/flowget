#include <flowget/download.h>
#include <flowget/downloader.h>
#include <flowget/http_client.h>
#include <flowget/rate_limiter.h>
#include <flowget/sha256.h>
#include <flowget/storage.h>

#include "support/http_test_server.h"
#include "support/temp_dir.h"
#include "support/timing.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::Downloader;
using flowget::DownloadOptions;
using flowget::DownloadProgress;
using flowget::DownloadSummary;
using flowget::HttpClient;
using flowget::HttpError;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;

constexpr std::size_t kMiB = 1024 * 1024;
// Four 2 MiB segments: enough to observe parallelism and to make every fallback scenario realistic.
constexpr std::size_t kPayloadSize = 8 * kMiB;
constexpr int kConnections = 4;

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

std::int64_t file_size(const std::string& utf8_path) {
    std::error_code error;
    const auto size = std::filesystem::file_size(from_utf8(utf8_path), error);
    return error ? -1 : static_cast<std::int64_t>(size);
}

struct ByteRange {
    std::int64_t first = 0;
    std::int64_t last = 0;
};

// Parses the single `bytes=a-b` range requests the fixture produces.
std::optional<ByteRange> requested_range(const Request& request) {
    const auto iterator = request.headers.find("range");
    if (iterator == request.headers.end()) {
        return std::nullopt;
    }
    constexpr std::string_view kPrefix = "bytes=";
    const std::string_view value = iterator->second;
    if (value.rfind(kPrefix, 0) != 0) {
        return std::nullopt;
    }
    std::string_view specification = value.substr(kPrefix.size());
    const std::size_t dash = specification.find('-');
    if (dash == std::string_view::npos) {
        return std::nullopt;
    }
    std::int64_t first = 0;
    std::int64_t last = 0;
    const std::string_view first_text = specification.substr(0, dash);
    const std::string_view last_text = specification.substr(dash + 1);
    const auto parsed_first =
        std::from_chars(first_text.data(), first_text.data() + first_text.size(), first);
    const auto parsed_last =
        std::from_chars(last_text.data(), last_text.data() + last_text.size(), last);
    if (parsed_first.ec != std::errc{} || parsed_last.ec != std::errc{}) {
        return std::nullopt;
    }
    return ByteRange{first, last};
}

bool is_probe_request(const Request& request) {
    const std::optional<ByteRange> range = requested_range(request);
    return range.has_value() && range->first == 0 && range->last == 0;
}

std::int64_t range_length(const ByteRange& range) {
    return range.last - range.first + 1;
}

std::string content_range_for(const ByteRange& range, std::size_t total) {
    return "bytes " + std::to_string(range.first) + "-" + std::to_string(range.last) + "/" +
           std::to_string(total);
}

DownloadOptions make_options(const HttpTestServer& server,
                             const std::filesystem::path& directory,
                             const std::string& file_name) {
    DownloadOptions options;
    options.url = server.url("/" + file_name);
    options.output_path = to_utf8(directory / file_name);
    options.connections = kConnections;
    return options;
}

class SegmentedDownload : public ::testing::Test {
protected:
    flowget::test::TempDir temp_dir_;
};

TEST_F(SegmentedDownload, DownloadsRangesInParallel) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        // Slow enough that the four segment requests overlap instead of finishing one by one.
        response.throttle_bytes_per_second = 8 * kMiB;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "parallel.bin");
    std::vector<DownloadProgress> progress;
    const DownloadSummary summary = downloader.download(
        options, [&progress](const DownloadProgress& update) { progress.push_back(update); });

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_FALSE(summary.fallback);
    EXPECT_EQ(summary.connections, kConnections);
    EXPECT_EQ(summary.http.response.status, 206L);
    EXPECT_EQ(summary.http.response.content_length, static_cast<std::int64_t>(payload.size()));
    EXPECT_EQ(summary.bytes_written, static_cast<std::int64_t>(payload.size()));
    EXPECT_EQ(read_file(options.output_path), payload);

    // Proof that the ranges really ran at the same time, not one after another.
    EXPECT_GE(server.peak_concurrency(), 2);
    // HEAD + ranged probe + one request per segment.
    EXPECT_GE(server.request_count(), 2U + static_cast<std::size_t>(kConnections));
    ASSERT_FALSE(progress.empty());
    EXPECT_EQ(progress.back().bytes_written, static_cast<std::int64_t>(payload.size()));
    EXPECT_EQ(progress.back().total_bytes, static_cast<std::int64_t>(payload.size()));
}

TEST_F(SegmentedDownload, SingleConnectionSkipsProbe) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "single.bin");
    options.connections = 1;
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_FALSE(summary.fallback);
    EXPECT_EQ(summary.connections, 1);
    EXPECT_EQ(server.request_count(), 1U) << "connections=1 must not probe";
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(SegmentedDownload, FallsBackWhenProbeIgnoresRange) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = false;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "no-range.bin");
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_EQ(summary.fallback_reason, "server ignored Range");
    EXPECT_EQ(summary.connections, 1);
    EXPECT_EQ(summary.http.response.status, 200L);
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(SegmentedDownload, FallsBackWhenSegmentAnswersWith200) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        if (is_probe_request(request)) {
            response.status = 206;
            response.headers["Content-Range"] = "bytes 0-0/" + std::to_string(payload.size());
            response.body = payload.substr(0, 1);
            return response;
        }
        // A range-capable probe, but every real range request is ignored.
        response.status = 200;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "segment-200.bin");
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_NE(summary.fallback_reason.find("instead of 206"), std::string::npos)
        << summary.fallback_reason;
    EXPECT_EQ(summary.connections, 1);
    EXPECT_EQ(read_file(options.output_path), payload);
}

// S6b2 (§2 D): a segment that answers a retryable status is retried in place; only a semantic
// mismatch or a permanent status still falls back to the single stream. These tests replace the
// pins from commit 78e56a7, which recorded the pre-S6b2 "any non-206 is a mismatch" behaviour.
void expect_segment_status_is_retried(const std::filesystem::path& directory,
                                      int status,
                                      std::string retry_after = {}) {
    const std::string payload = make_payload(kPayloadSize);
    std::atomic<int> failed{0};
    HttpTestServer server(
        [&payload, &failed, status, retry_after = std::move(retry_after)](const Request& request) {
            const std::optional<ByteRange> range = requested_range(request);
            if (!range.has_value()) {
                Response response;
                response.status = 200;
                response.body = payload;
                return response;
            }
            if (is_probe_request(request)) {
                Response response;
                response.status = 206;
                response.headers["Content-Range"] = "bytes 0-0/" + std::to_string(payload.size());
                response.body = payload.substr(0, 1);
                return response;
            }
            // Exactly one segment request fails; the retry (and every other range) is served.
            if (failed.fetch_add(1) == 0) {
                Response response;
                response.status = status;
                if (!retry_after.empty()) {
                    response.headers["Retry-After"] = retry_after;
                }
                response.body = "retry me";
                return response;
            }
            Response response;
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            return response;
        });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options =
        make_options(server, directory, "segment-" + std::to_string(status) + ".bin");
    const auto started = std::chrono::steady_clock::now();
    const DownloadSummary summary = downloader.download(options);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_FALSE(summary.fallback);
    EXPECT_EQ(summary.connections, kConnections);
    EXPECT_EQ(read_file(options.output_path), payload);
    // HEAD + ranged probe + one request per segment + the retried segment.
    EXPECT_GE(server.request_count(), 2U + static_cast<std::size_t>(kConnections) + 1U);
    if (!retry_after.empty()) {
        EXPECT_GE(elapsed, std::chrono::milliseconds{1000});
    }
}

TEST_F(SegmentedDownload, RetriesWhenSegmentAnswers503) {
    // Retry-After is honoured by the segmented engine too, not only by the single stream.
    expect_segment_status_is_retried(temp_dir_.path(), 503, "1");
}

TEST_F(SegmentedDownload, RetriesWhenSegmentAnswers429) {
    expect_segment_status_is_retried(temp_dir_.path(), 429);
}

TEST_F(SegmentedDownload, RetriesWhenSegmentAnswers408) {
    expect_segment_status_is_retried(temp_dir_.path(), 408);
}

TEST_F(SegmentedDownload, RetriesWhenSegmentAnswers500) {
    expect_segment_status_is_retried(temp_dir_.path(), 500);
}

TEST_F(SegmentedDownload, RetriesWhenSegmentAnswers502) {
    expect_segment_status_is_retried(temp_dir_.path(), 502);
}

TEST_F(SegmentedDownload, RetriesWhenSegmentAnswers504) {
    expect_segment_status_is_retried(temp_dir_.path(), 504);
}

TEST_F(SegmentedDownload, RetriesWhenSegmentAnswers403) {
    // The probe already succeeded, so a 403 on a segment is a throttle signal, not a permanent one.
    expect_segment_status_is_retried(temp_dir_.path(), 403);
}

TEST_F(SegmentedDownload, FirstRequest403IsNotRetried) {
    // The probe is the authoritative first request. A 403 there is permanent, so the ranged GET is
    // never retried; the best-effort HEAD is also sent once, which is why the pin counts the
    // ranged requests instead of every request.
    std::atomic<int> ranged_requests{0};
    HttpTestServer server([&ranged_requests](const Request& request) {
        if (request.headers.find("range") != request.headers.end()) {
            ranged_requests.fetch_add(1);
        }
        Response response;
        response.status = 403;
        response.body = "denied";
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "segment-forbidden.bin");
    const DownloadSummary summary = downloader.download(options);

    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(summary.http.error, HttpError::http_status);
    // The probe failure path reports the error without copying the probe status (unchanged since
    // S6b1), so the request count is what pins "no retry".
    EXPECT_FALSE(summary.fallback);
    EXPECT_EQ(ranged_requests.load(), 1);
    EXPECT_EQ(server.request_count(), 2U);
    EXPECT_FALSE(file_exists(options.output_path));
}

// A permanent status is not retried: the caller deletes the partial file and fetches the whole
// resource over one connection, exactly as before S6b2.
void expect_segment_status_falls_back(const std::filesystem::path& directory, int status) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload, status](const Request& request) {
        const std::optional<ByteRange> range = requested_range(request);
        if (!range.has_value()) {
            Response response;
            response.status = 200;
            response.body = payload;
            return response;
        }
        if (is_probe_request(request)) {
            Response response;
            response.status = 206;
            response.headers["Content-Range"] = "bytes 0-0/" + std::to_string(payload.size());
            response.body = payload.substr(0, 1);
            return response;
        }
        Response response;
        response.status = status;
        response.body = "error";
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options =
        make_options(server, directory, "segment-" + std::to_string(status) + ".bin");
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_NE(summary.fallback_reason.find("instead of 206"), std::string::npos)
        << summary.fallback_reason;
    EXPECT_EQ(summary.connections, 1);
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(SegmentedDownload, FallsBackWhenSegmentAnswers404) {
    expect_segment_status_falls_back(temp_dir_.path(), 404);
}

TEST_F(SegmentedDownload, FallsBackWhenSegmentAnswers416) {
    expect_segment_status_falls_back(temp_dir_.path(), 416);
}

TEST_F(SegmentedDownload, FallsBackOnContentRangeMismatch) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        const std::optional<ByteRange> range = requested_range(request);
        if (range.has_value() && !is_probe_request(request)) {
            ByteRange shifted = *range;
            shifted.first += 1;
            shifted.last += 1;
            response.content_range_override = content_range_for(shifted, payload.size());
        }
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "bad-range.bin");
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_EQ(summary.fallback_reason, "Content-Range mismatch");
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(SegmentedDownload, FallsBackOnContentLengthMismatch) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        const std::optional<ByteRange> range = requested_range(request);
        if (range.has_value() && !is_probe_request(request)) {
            response.content_length_override = std::to_string(range_length(*range) + 1);
        }
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "bad-length.bin");
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_EQ(summary.fallback_reason, "Content-Length mismatch");
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(SegmentedDownload, FallsBackOnEtagMismatch) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        // The probe sees a stable ETag; the representation changes between probe and segments.
        response.headers["ETag"] =
            is_probe_request(request) || !requested_range(request).has_value() ? "\"v1\""
                                                                               : "\"v2\"";
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "etag.bin");
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_EQ(summary.fallback_reason, "ETag mismatch");
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(SegmentedDownload, FallsBackOnShortSegmentBody) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        const std::optional<ByteRange> range = requested_range(request);
        if (range.has_value() && !is_probe_request(request)) {
            // Correct Content-Range, no Content-Length, and only 16 bytes on the wire: the
            // connection closes cleanly, so libcurl reports success despite the short body.
            response.status = 206;
            response.headers["Content-Range"] = content_range_for(*range, payload.size());
            response.omit_content_length = true;
            response.body = payload.substr(static_cast<std::size_t>(range->first), 16);
            return response;
        }
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "short.bin");
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_EQ(summary.fallback_reason, "segment byte count mismatch");
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(SegmentedDownload, TransportErrorKeepsThePartialFile) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        response.drop_after_bytes = 256 * 1024;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "dropped.bin");
    const DownloadSummary summary = downloader.download(options);

    EXPECT_FALSE(summary.ok());
    EXPECT_FALSE(summary.fallback);
    EXPECT_EQ(summary.http.error, HttpError::connect);
    // S6 retries from what is durable; a transport error must not throw the bytes away.
    EXPECT_TRUE(file_exists(options.output_path));
}

TEST_F(SegmentedDownload, CancelKeepsThePartialFile) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        response.throttle_bytes_per_second = 512 * 1024;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "cancel.bin");
    std::atomic<bool> cancel{false};
    const DownloadSummary summary = downloader.download(
        options,
        [&cancel](const DownloadProgress& update) {
            if (update.bytes_written > 64 * 1024) {
                cancel.store(true);
            }
        },
        &cancel);

    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(summary.http.error, HttpError::aborted);
    EXPECT_FALSE(summary.fallback);
    // Cancellation is a pause, not a failure: the next run continues from these bytes.
    EXPECT_TRUE(file_exists(options.output_path));
}

TEST_F(SegmentedDownload, EmptyResourceCreatesEmptyFileWithoutSegments) {
    HttpTestServer server([](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body.clear();
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "empty.bin");
    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_FALSE(summary.fallback);
    EXPECT_EQ(summary.connections, 0);
    EXPECT_EQ(summary.bytes_written, 0);
    EXPECT_EQ(summary.http.response.content_length, 0);
    ASSERT_TRUE(file_exists(options.output_path));
    EXPECT_EQ(file_size(options.output_path), 0);
}

TEST_F(SegmentedDownload, OverwritesExistingFile) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "overwrite.bin");
    {
        std::ofstream stale{from_utf8(options.output_path), std::ios::binary};
        stale << std::string(10 * kMiB, 'x');
    }
    ASSERT_EQ(file_size(options.output_path), static_cast<std::int64_t>(10 * kMiB));

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(summary.bytes_written, static_cast<std::int64_t>(payload.size()));
    EXPECT_EQ(file_size(options.output_path), static_cast<std::int64_t>(payload.size()));
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST_F(SegmentedDownload, WritesToNonAsciiPath) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};

    DownloadOptions options = make_options(server, temp_dir_.path(), "non-ascii.bin");
    const std::filesystem::path directory =
        temp_dir_.path() / std::filesystem::path{u8"İndirilenler"};
    const std::filesystem::path file = directory / std::filesystem::path{u8"İndirilen_çğış.bin"};
    options.output_path = to_utf8(file);

    const DownloadSummary summary = downloader.download(options);

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(summary.bytes_written, static_cast<std::int64_t>(payload.size()));
    ASSERT_TRUE(std::filesystem::exists(file));
    EXPECT_EQ(read_file(options.output_path), payload);
}

std::string sha256_hex(std::string_view bytes) {
    return flowget::Sha256::hex_digest(bytes.data(), bytes.size());
}

// S6c P6: the shared limiter caps the whole download, however many connections carry it.
TEST_F(SegmentedDownload, EightConnectionsShareOneRateLimit) {
    constexpr std::int64_t kSize = 8 * kMiB;
    constexpr std::int64_t kRate = 4 * kMiB;
    const std::string payload = make_payload(static_cast<std::size_t>(kSize));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "rate-8.bin");
    options.connections = 8;
    auto limiter = std::make_shared<flowget::RateLimiter>(kRate);
    options.rate_limiter = limiter;

    const auto started = std::chrono::steady_clock::now();
    const DownloadSummary summary = downloader.download(options);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - started)
                                .count();

    ASSERT_TRUE(summary.ok()) << summary.message;
    ASSERT_FALSE(summary.fallback) << summary.fallback_reason;
    EXPECT_EQ(summary.connections, 8);
    const std::string written = read_file(options.output_path);
    EXPECT_EQ(sha256_hex(written), sha256_hex(payload));
    const std::int64_t expected_ms =
        (kSize - limiter->capacity()) * 1000 / static_cast<std::int64_t>(kRate);
    EXPECT_GE(elapsed_ms, expected_ms * 95 / 100);
    EXPECT_LE(elapsed_ms, flowget::test::expected_upper_bound(expected_ms));
}

// The limiter is global to the download, so the connection count must not change the total speed:
// one stream and four segments both have to land inside the same P6 band.
TEST_F(SegmentedDownload, OneAndFourConnectionsFinishInSimilarTime) {
    constexpr std::int64_t kSize = 8 * kMiB;
    constexpr std::int64_t kRate = 4 * kMiB;
    const std::string payload = make_payload(static_cast<std::size_t>(kSize));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};
    auto limiter = std::make_shared<flowget::RateLimiter>(kRate);
    const auto run = [&](int connections, const std::string& name) {
        DownloadOptions options = make_options(server, temp_dir_.path(), name);
        options.connections = connections;
        options.rate_limiter = limiter;
        const auto started = std::chrono::steady_clock::now();
        const DownloadSummary summary = downloader.download(options);
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - started)
                                    .count();
        EXPECT_TRUE(summary.ok()) << summary.message;
        EXPECT_EQ(read_file(options.output_path), payload);
        return elapsed_ms;
    };

    const std::int64_t one = run(1, "rate-1.bin");
    const std::int64_t four = run(4, "rate-4.bin");
    const std::int64_t expected_ms =
        (kSize - limiter->capacity()) * 1000 / static_cast<std::int64_t>(kRate);
    const std::int64_t upper_ms = flowget::test::expected_upper_bound(expected_ms);
    EXPECT_GE(one, expected_ms * 95 / 100);
    EXPECT_LE(one, upper_ms);
    EXPECT_GE(four, expected_ms * 95 / 100);
    EXPECT_LE(four, upper_ms);
    EXPECT_LE(std::max(one, four) * 100, std::min(one, four) * 130);
}

// A paused transfer must notice Ctrl+C just like a streaming one (S6c P5).
TEST_F(SegmentedDownload, CancelsDuringASegmentPauseWithinTwoSeconds) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "rate-cancel.bin");
    options.connections = 8;
    options.rate_limiter = std::make_shared<flowget::RateLimiter>(32 * 1024);

    std::atomic<bool> cancel{false};
    const auto started = std::chrono::steady_clock::now();
    const DownloadSummary summary = downloader.download(
        options,
        [&cancel](const DownloadProgress& progress) {
            if (progress.bytes_written > 16 * 1024) {
                cancel.store(true);
            }
        },
        &cancel);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    EXPECT_EQ(summary.http.error, HttpError::aborted);
    EXPECT_LT(elapsed, std::chrono::seconds{2});
}

// A 429 retry wait must not buy a token refill: the transfer resumes at the same rate, so the total
// time is (size - capacity) / rate plus roughly the Retry-After delay, never less.
TEST_F(SegmentedDownload, RetryAfter429StillRespectsTheRate) {
    constexpr std::int64_t kSize = 8 * kMiB;
    constexpr std::int64_t kRate = 4 * kMiB;
    const std::string payload = make_payload(static_cast<std::size_t>(kSize));
    std::atomic<int> failed{0};
    HttpTestServer server([&payload, &failed](const Request& request) {
        const std::optional<ByteRange> range = requested_range(request);
        if (!range.has_value()) {
            Response response;
            response.status = 200;
            response.body = payload;
            return response;
        }
        if (is_probe_request(request)) {
            Response response;
            response.status = 206;
            response.headers["Content-Range"] = "bytes 0-0/" + std::to_string(payload.size());
            response.body = payload.substr(0, 1);
            return response;
        }
        if (failed.fetch_add(1) == 0) {
            Response response;
            response.status = 429;
            response.headers["Retry-After"] = "1";
            response.body = "retry me";
            return response;
        }
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    HttpClient client;
    Downloader downloader{client};
    DownloadOptions options = make_options(server, temp_dir_.path(), "rate-429.bin");
    options.connections = 4;
    auto limiter = std::make_shared<flowget::RateLimiter>(kRate);
    options.rate_limiter = limiter;

    const auto started = std::chrono::steady_clock::now();
    const DownloadSummary summary = downloader.download(options);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - started)
                                .count();

    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_FALSE(summary.fallback) << summary.fallback_reason;
    EXPECT_EQ(read_file(options.output_path), payload);
    // HEAD + ranged probe + four ranges + the retried range.
    EXPECT_GE(server.request_count(), 2U + 4U + 1U);
    const std::int64_t expected_ms =
        (kSize - limiter->capacity()) * 1000 / static_cast<std::int64_t>(kRate);
    // The other segments keep downloading during the 1 s Retry-After wait, so the total is bounded
    // below by the rate alone; if the wait serialised, it may add up to the delay.
    EXPECT_GE(elapsed_ms, expected_ms * 95 / 100);
    EXPECT_LE(elapsed_ms, expected_ms + 1600);
}

} // namespace
