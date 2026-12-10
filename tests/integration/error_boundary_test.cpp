// S8b exception boundary: a user callback that throws must not unwind through libcurl's C frames
// (undefined behaviour) and must not escape Downloader::download (ADR-0002). The failure is reported
// as an internal error (or out_of_memory for std::bad_alloc) through the normal DownloadSummary path.
//
// Both engine paths are covered: the single-stream write/header callbacks run inside libcurl's C
// callbacks, while the segmented progress report runs on the event-loop thread.

#include <flowget/download.h>
#include <flowget/downloader.h>
#include <flowget/error.h>
#include <flowget/http_client.h>
#include <flowget/resume_state.h>

#include "resume_sidecar.h"
#include "support/http_test_server.h"
#include "support/temp_dir.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>

#include <gtest/gtest.h>

namespace {

using flowget::Downloader;
using flowget::DownloadOptions;
using flowget::DownloadProgress;
using flowget::DownloadSummary;
using flowget::ErrorCode;
using flowget::HttpClient;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::TempDir;

constexpr std::size_t kMiB = 1024 * 1024;
constexpr const char* kEtag = "\"s8b-boundary-v1\"";
constexpr const char* kLastModified = "Wed, 09 Dec 2026 10:00:00 GMT";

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

Response ranged_response(const std::string& payload, std::size_t throttle = 0) {
    Response response;
    response.status = 200;
    response.honor_range = true;
    response.body = payload;
    response.throttle_bytes_per_second = throttle;
    response.headers["ETag"] = kEtag;
    response.headers["Last-Modified"] = kLastModified;
    return response;
}

// A failure must leave the sidecar either absent or structurally valid; a callback exception may not
// corrupt the resume bookkeeping.
void expect_consistent_sidecar(const std::string& output_path) {
    const std::string sidecar = flowget::resume_sidecar_path(output_path);
    std::error_code error;
    if (!std::filesystem::exists(from_utf8(sidecar), error)) {
        return;
    }
    const flowget::detail::LoadedSidecar loaded = flowget::detail::load_sidecar(sidecar);
    EXPECT_TRUE(loaded.discard_reason.empty()) << loaded.discard_reason;
}

TEST(ErrorBoundary, ThrowingProgressCallbackBecomesAnInternalError) {
    for (const int connections : {1, 4}) {
        SCOPED_TRACE(connections == 1 ? "single stream" : "segmented");

        // A single stream only reports after 100 ms of transfer, so pace it; the segmented engine
        // also reports once at the end, which keeps its case fast.
        const std::size_t payload_size = connections == 1 ? kMiB : 8 * kMiB;
        const std::size_t throttle = connections == 1 ? 4 * kMiB : 0;
        const std::string payload = make_payload(payload_size);
        HttpTestServer server(
            [&payload, throttle](const Request&) { return ranged_response(payload, throttle); });

        const TempDir temp;
        const std::string output_path = to_utf8(temp.path() / "out.bin");
        DownloadOptions options;
        options.url = server.url("/progress.bin");
        options.output_path = output_path;
        options.connections = connections;

        HttpClient client;
        Downloader downloader{client};
        const DownloadSummary summary =
            downloader.download(options, [](const DownloadProgress&) {
                throw std::runtime_error("progress callback exploded");
            });

        EXPECT_FALSE(summary.ok());
        EXPECT_EQ(flowget::classify(summary), ErrorCode::internal);
        EXPECT_NE(flowget::describe_error(summary).find("progress callback exploded"),
                  std::string::npos)
            << flowget::describe_error(summary);
        expect_consistent_sidecar(output_path);
    }
}

TEST(ErrorBoundary, ThrowingOnResumeCallbackBecomesAnInternalError) {
    for (const int connections : {1, 4}) {
        SCOPED_TRACE(connections == 1 ? "single stream" : "segmented");

        const std::string payload = make_payload(connections == 1 ? 64 * 1024 : 8 * kMiB);
        HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

        const TempDir temp;
        const std::string output_path = to_utf8(temp.path() / "out.bin");
        DownloadOptions options;
        options.url = server.url("/resume.bin");
        options.output_path = output_path;
        options.connections = connections;
        options.on_resume = [](std::int64_t) {
            throw std::runtime_error("resume callback exploded");
        };

        HttpClient client;
        Downloader downloader{client};
        const DownloadSummary summary = downloader.download(options, {});

        EXPECT_FALSE(summary.ok());
        EXPECT_EQ(flowget::classify(summary), ErrorCode::internal);
        EXPECT_NE(flowget::describe_error(summary).find("resume callback exploded"),
                  std::string::npos)
            << flowget::describe_error(summary);
        expect_consistent_sidecar(output_path);
    }
}

TEST(ErrorBoundary, BadAllocBecomesOutOfMemory) {
    const std::string payload = make_payload(kMiB);
    HttpTestServer server([&payload](const Request&) {
        return ranged_response(payload, 4 * kMiB);
    });

    const TempDir temp;
    DownloadOptions options;
    options.url = server.url("/oom.bin");
    options.output_path = to_utf8(temp.path() / "out.bin");
    options.connections = 1;

    HttpClient client;
    Downloader downloader{client};
    const DownloadSummary summary =
        downloader.download(options, [](const DownloadProgress&) { throw std::bad_alloc{}; });

    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(flowget::classify(summary), ErrorCode::out_of_memory);
}

} // namespace
