#include <flowget/download.h>
#include <flowget/http_client.h>
#include <flowget/probe.h>
#include <flowget/segment_planner.h>
#include <flowget/single_stream_download.h>

#include "segmented_download.h"
#include "support/http_test_server.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::DownloadOptions;
using flowget::HttpClient;
using flowget::HttpError;
using flowget::ProbeResult;
using flowget::RangeSupport;
using flowget::Segment;
using flowget::SingleStreamDownloader;
using flowget::detail::run_segmented;
using flowget::detail::SegmentedSettings;
using flowget::detail::SegmentTask;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;

std::string make_payload(std::size_t size) {
    std::string payload(size, '\0');
    std::uint64_t state = 0x2545f4914f6cdd1dULL;
    for (char& byte : payload) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        byte = static_cast<char>(state & 0xFFU);
    }
    return payload;
}

std::filesystem::path make_temp_dir() {
    static std::atomic<int> counter{0};
    const std::filesystem::path directory =
        std::filesystem::current_path() / "tmp" / ("stall-" + std::to_string(counter.fetch_add(1)));
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    return directory;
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

ProbeResult make_probe(const std::string& url, std::int64_t total) {
    ProbeResult probe;
    probe.status = 206;
    probe.content_length = total;
    probe.range_support = RangeSupport::supported;
    probe.effective_url = url;
    probe.etag = "\"stall-v1\"";
    return probe;
}

// A server that sends the status line and headers and then goes silent. Before S6c the only bound
// was libcurl's 60 s LOW_SPEED abort, so this test could not finish within three seconds.
TEST(StallTest, StalledAfterHeadersTimesOut) {
    const std::string payload = make_payload(256 * 1024);
    HttpTestServer server{[&payload](const Request&) {
        Response response;
        response.status = 200;
        response.body = payload;
        response.stall_after_headers = true;
        return response;
    }};

    const std::filesystem::path directory = make_temp_dir();
    DownloadOptions options;
    options.url = server.url("/stalled.bin");
    options.output_path = to_utf8(directory / "stalled.bin");
    options.connections = 1;
    options.retry.stall_timeout = 1s;
    // One attempt: this test measures the stall bound, not the retry budget.
    options.retry.max_consecutive_no_progress_attempts = 1;

    HttpClient client;
    const auto started = std::chrono::steady_clock::now();
    const flowget::DownloadSummary summary = SingleStreamDownloader{client}.download(options);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    EXPECT_EQ(summary.http.error, HttpError::timeout);
    EXPECT_LT(elapsed, 3s);
}

// A single stalled range must retry even while the other ranges are streaming: the watchdog is per
// transfer, not per download.
TEST(StallTest, OneStalledSegmentIsRetriedWhileOthersStream) {
    constexpr std::int64_t kSegmentSize = 64 * 1024;
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kSegmentSize));
    std::atomic<bool> stalled_once{false};
    HttpTestServer server{[&payload, &stalled_once](const Request& request) {
        Response response;
        response.status = 200;
        response.body = payload;
        response.honor_range = true;
        response.headers["ETag"] = "\"stall-v1\"";
        const auto range = request.headers.find("range");
        const bool first_range =
            range != request.headers.end() && range->second.starts_with("bytes=0-");
        if (first_range && !stalled_once.exchange(true)) {
            response.stall_after_headers = true;
        }
        return response;
    }};

    const std::filesystem::path directory = make_temp_dir();
    const std::string output = to_utf8(directory / "segmented.bin");
    DownloadOptions options;
    options.url = server.url("/segmented.bin");
    options.output_path = output;
    options.retry.stall_timeout = 300ms;
    options.retry.base_backoff = 10ms;

    const ProbeResult probe = make_probe(server.url("/segmented.bin"), 2 * kSegmentSize);
    const std::vector<SegmentTask> tasks = {
        SegmentTask{Segment{0, kSegmentSize}, 0},
        SegmentTask{Segment{kSegmentSize, kSegmentSize}, 0},
    };

    const auto started = std::chrono::steady_clock::now();
    const flowget::detail::SegmentedOutcome outcome =
        run_segmented(options, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    const auto elapsed = std::chrono::steady_clock::now() - started;

    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(read_file(output), payload);
    EXPECT_LT(elapsed, 3s);
    // At least the stalled range was requested twice.
    EXPECT_GE(server.request_count(), 3U);
}

} // namespace
