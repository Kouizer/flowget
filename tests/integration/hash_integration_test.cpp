// S8c: the post-download SHA-256 gate, exercised through the public Downloader entry point. The
// same gate must cover a fresh single-stream download, a fresh segmented download, a resumed
// download and an already-complete output; a mismatch keeps the file and removes the sidecar, and a
// resumed mismatch earns exactly one restart from zero.

#include <flowget/download.h>
#include <flowget/downloader.h>
#include <flowget/error.h>
#include <flowget/http_client.h>
#include <flowget/resume_state.h>
#include <flowget/sha256.h>

#include "resume_sidecar.h"
#include "support/http_test_server.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::Downloader;
using flowget::DownloadOptions;
using flowget::DownloadProgress;
using flowget::DownloadSummary;
using flowget::ErrorCode;
using flowget::HttpClient;
using flowget::ResumeSegment;
using flowget::ResumeState;
using flowget::Sha256;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::TempDir;

constexpr std::size_t kMiB = 1024 * 1024;
constexpr std::size_t kPayloadSize = 16 * kMiB;
constexpr const char* kEtag = "\"s8c-hash-v1\"";
constexpr const char* kLastModified = "Thu, 10 Dec 2026 10:00:00 GMT";
constexpr const char* kZeroHash =
    "0000000000000000000000000000000000000000000000000000000000000000";
constexpr const char* kRestartedNote = "checksum mismatch after resume; restarted from zero";

std::string make_payload(std::size_t size, std::uint64_t seed = 0x9e3779b97f4a7c15ULL) {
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

std::string hash_of(const std::string& payload) {
    return Sha256::hex_digest(payload.data(), payload.size());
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

void write_file(const std::string& utf8_path, std::string_view contents) {
    std::ofstream file{from_utf8(utf8_path), std::ios::binary | std::ios::trunc};
    file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}

void write_at(const std::string& utf8_path, std::int64_t offset, std::string_view bytes) {
    std::fstream file{from_utf8(utf8_path), std::ios::binary | std::ios::in | std::ios::out};
    ASSERT_TRUE(file) << "cannot open " << utf8_path;
    file.seekp(static_cast<std::streamoff>(offset));
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(file.good());
}

std::string byte_at(const std::string& utf8_path, std::int64_t offset) {
    std::ifstream file{from_utf8(utf8_path), std::ios::binary};
    file.seekg(static_cast<std::streamoff>(offset));
    std::string byte(1, '\0');
    file.read(byte.data(), 1);
    return byte;
}

void corrupt_byte(const std::string& utf8_path, std::int64_t offset) {
    const std::string original = byte_at(utf8_path, offset);
    std::string changed = original;
    changed[0] = static_cast<char>(static_cast<unsigned char>(changed[0]) ^ 0x5AU);
    write_at(utf8_path, offset, changed);
}

bool file_exists(const std::string& utf8_path) {
    std::error_code error;
    return std::filesystem::exists(from_utf8(utf8_path), error) && !error;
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

ResumeState complete_state(const std::string& url, std::int64_t total) {
    ResumeState state;
    state.url = url;
    state.total_bytes = total;
    state.etag = kEtag;
    state.last_modified = kLastModified;
    const std::int64_t half = total / 2;
    state.segments = {ResumeSegment{0, half, half}, ResumeSegment{half, total, total - half}};
    return state;
}

ResumeState partial_state(const std::string& url, std::int64_t total, std::int64_t first_done) {
    ResumeState state;
    state.url = url;
    state.total_bytes = total;
    state.etag = kEtag;
    state.last_modified = kLastModified;
    const std::int64_t half = total / 2;
    state.segments = {ResumeSegment{0, half, first_done}, ResumeSegment{half, total, 0}};
    return state;
}

void write_sidecar(const std::string& output_path, const ResumeState& state) {
    write_file(flowget::resume_sidecar_path(output_path), flowget::serialize_resume_state(state));
}

bool sidecar_exists(const std::string& output_path) {
    return file_exists(flowget::resume_sidecar_path(output_path));
}

TEST(HashIntegration, CorrectHashPassesOnSingleStreamAndSegmented) {
    const std::string payload = make_payload(kPayloadSize);
    const std::string expected = hash_of(payload);

    for (const int connections : {1, 8}) {
        SCOPED_TRACE(connections == 1 ? "single stream" : "segmented");
        HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

        const TempDir temp;
        DownloadOptions options;
        options.url = server.url("/correct.bin");
        options.output_path = to_utf8(temp.path() / "out.bin");
        options.connections = connections;
        options.expected_sha256 = expected;

        HttpClient client;
        Downloader downloader{client};
        const DownloadSummary summary = downloader.download(options);

        EXPECT_TRUE(summary.ok()) << flowget::describe_error(summary);
        EXPECT_TRUE(summary.checksum_verified);
        EXPECT_FALSE(summary.checksum_mismatch);
        EXPECT_EQ(summary.actual_sha256, expected);
        EXPECT_EQ(read_file(options.output_path), payload);
        EXPECT_FALSE(sidecar_exists(options.output_path));
    }
}

TEST(HashIntegration, WrongHashFailsAndKeepsTheFile) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    DownloadOptions options;
    options.url = server.url("/wrong.bin");
    options.output_path = to_utf8(temp.path() / "out.bin");
    options.connections = 3;
    options.dynamic_split = false;
    options.expected_sha256 = kZeroHash;

    HttpClient client;
    Downloader downloader{client};
    const DownloadSummary summary = downloader.download(options);

    EXPECT_FALSE(summary.ok());
    EXPECT_TRUE(summary.checksum_mismatch);
    EXPECT_FALSE(summary.checksum_verified);
    EXPECT_EQ(flowget::classify(summary), ErrorCode::checksum_mismatch);
    EXPECT_EQ(summary.actual_sha256, hash_of(payload));

    const std::string message = flowget::describe_error(summary);
    EXPECT_NE(message.find(kZeroHash), std::string::npos) << message;
    EXPECT_NE(message.find(summary.actual_sha256), std::string::npos) << message;
    EXPECT_NE(message.find("kept for inspection"), std::string::npos) << message;

    // The file is kept intact; only the bookkeeping is removed.
    EXPECT_TRUE(file_exists(options.output_path));
    EXPECT_EQ(read_file(options.output_path), payload);
    EXPECT_FALSE(sidecar_exists(options.output_path));

    // A fresh mismatch is final: no automatic second attempt (HEAD + probe + three segments).
    EXPECT_EQ(server.request_count(), 2U + 3U);
}

TEST(HashIntegration, InvalidExpectedHashIsRejectedBeforeAnyRequest) {
    const std::string payload = make_payload(kMiB);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    DownloadOptions options;
    options.url = server.url("/invalid.bin");
    options.output_path = to_utf8(temp.path() / "out.bin");
    options.connections = 4;
    options.expected_sha256 = "zz";

    HttpClient client;
    Downloader downloader{client};
    const DownloadSummary summary = downloader.download(options);

    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(flowget::classify(summary), ErrorCode::invalid_argument);
    EXPECT_EQ(server.request_count(), 0U);
    EXPECT_FALSE(file_exists(options.output_path));
}

TEST(HashIntegration, AlreadyCompleteOutputIsVerifiedToo) {
    const std::string payload = make_payload(kPayloadSize);
    const std::string expected = hash_of(payload);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "complete.bin");
    write_file(output_path, payload);

    DownloadOptions options;
    options.url = server.url("/complete.bin");
    options.output_path = output_path;
    options.connections = 4;
    options.expected_sha256 = expected;

    HttpClient client;
    Downloader downloader{client};

    // A complete sidecar is verified without any network request.
    write_sidecar(output_path,
                  complete_state(options.url, static_cast<std::int64_t>(payload.size())));
    DownloadSummary summary = downloader.download(options);
    EXPECT_TRUE(summary.ok()) << flowget::describe_error(summary);
    EXPECT_TRUE(summary.checksum_verified);
    EXPECT_TRUE(summary.resumed);
    EXPECT_EQ(server.request_count(), 0U);

    // Corrupt one byte but keep the size and the completed sidecar: the first verification fails,
    // and because the output counts as resumed, the gate deletes both and restarts from zero once.
    corrupt_byte(output_path, static_cast<std::int64_t>(payload.size() / 2));
    write_sidecar(output_path,
                  complete_state(options.url, static_cast<std::int64_t>(payload.size())));
    summary = downloader.download(options);
    EXPECT_TRUE(summary.ok()) << flowget::describe_error(summary);
    EXPECT_TRUE(summary.checksum_verified);
    EXPECT_EQ(summary.resume_note, kRestartedNote);
    EXPECT_GT(server.request_count(), 0U);
    EXPECT_EQ(read_file(output_path), payload);
}

TEST(HashIntegration, ResumeWithCorruptedPrefixRecoversFromZero) {
    const std::string payload = make_payload(kPayloadSize);
    const std::string expected = hash_of(payload);
    HttpTestServer server(
        [&payload](const Request&) { return ranged_response(payload, 8 * kMiB); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "resume.bin");

    DownloadOptions options;
    options.url = server.url("/resume.bin");
    options.output_path = output_path;
    options.connections = 4;

    HttpClient client;
    Downloader downloader{client};

    // Cancel the first run after it has written something: a partial file plus its sidecar remain.
    std::atomic<bool> cancel{false};
    const DownloadSummary partial = downloader.download(
        options,
        [&cancel](const DownloadProgress& progress) {
            if (progress.bytes_written > 0) {
                cancel.store(true, std::memory_order_relaxed);
            }
        },
        &cancel);
    EXPECT_FALSE(partial.ok());
    EXPECT_EQ(flowget::classify(partial), ErrorCode::cancelled);
    ASSERT_TRUE(file_exists(output_path));
    ASSERT_TRUE(sidecar_exists(output_path));

    const flowget::detail::LoadedSidecar loaded =
        flowget::detail::load_sidecar(flowget::resume_sidecar_path(output_path));
    ASSERT_TRUE(loaded.discard_reason.empty()) << loaded.discard_reason;
    ASSERT_GT(loaded.state.bytes_done(), 0);

    // Corrupt a byte inside the region the sidecar trusts. The resume therefore preserves a wrong
    // prefix and the first verification must fail; only then may the gate restart from zero.
    // The cancel can land before the first segment has written anything, so pick any segment with
    // durable progress instead of assuming the front one (TSan exposed this; S8d).
    const auto durable_it =
        std::find_if(loaded.state.segments.begin(),
                     loaded.state.segments.end(),
                     [](const ResumeSegment& segment) { return segment.done > 0; });
    ASSERT_NE(durable_it, loaded.state.segments.end());
    const ResumeSegment& durable = *durable_it;
    corrupt_byte(output_path, durable.start + durable.done / 2);

    const std::size_t requests_before = server.request_count();
    std::atomic<bool> never{false};
    DownloadOptions retry_options = options;
    retry_options.expected_sha256 = expected;
    const DownloadSummary summary = downloader.download(retry_options, {}, &never);

    EXPECT_TRUE(summary.ok()) << flowget::describe_error(summary);
    EXPECT_TRUE(summary.checksum_verified);
    EXPECT_EQ(summary.resume_note, kRestartedNote);
    EXPECT_EQ(read_file(output_path), payload);
    EXPECT_FALSE(sidecar_exists(output_path));
    EXPECT_GT(server.request_count(), requests_before);
}

TEST(HashIntegration, TamperedSidecarWithGrownDoneIsCaught) {
    const std::string payload = make_payload(kPayloadSize);
    const std::string expected = hash_of(payload);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "tampered.bin");
    write_file(output_path, payload);

    // The sidecar claims the whole first half is done while the file has a corrupt byte there, so
    // the engine skips that range and keeps the damage. Structural validation passes; only the
    // hash gate can see it.
    ResumeState state = partial_state("",
                                      static_cast<std::int64_t>(payload.size()),
                                      static_cast<std::int64_t>(payload.size() / 2));
    state.url = server.url("/tampered.bin");
    write_sidecar(output_path, state);
    corrupt_byte(output_path, static_cast<std::int64_t>(payload.size() / 4));

    DownloadOptions options;
    options.url = state.url;
    options.output_path = output_path;
    options.connections = 4;
    options.dynamic_split = false;
    options.expected_sha256 = expected;

    HttpClient client;
    Downloader downloader{client};
    const DownloadSummary summary = downloader.download(options);

    EXPECT_TRUE(summary.ok()) << flowget::describe_error(summary);
    EXPECT_TRUE(summary.checksum_verified);
    EXPECT_EQ(summary.resume_note, kRestartedNote);
    EXPECT_EQ(read_file(output_path), payload);
    EXPECT_FALSE(sidecar_exists(output_path));
}

TEST(HashIntegration, SecondMismatchIsFinal) {
    const std::string good = make_payload(kPayloadSize);
    const std::string corrupt = make_payload(kPayloadSize, 0x1234567890abcdefULL);
    const std::string expected = hash_of(good);
    HttpTestServer server([&corrupt](const Request&) { return ranged_response(corrupt); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "final.bin");
    write_file(output_path, good);

    DownloadOptions options;
    options.url = server.url("/final.bin");
    options.output_path = output_path;
    options.connections = 4;
    options.dynamic_split = false;
    options.expected_sha256 = expected;

    // A resumable sidecar (first half done, second half missing) makes the first attempt a resume.
    write_sidecar(output_path,
                  partial_state(options.url,
                                static_cast<std::int64_t>(good.size()),
                                static_cast<std::int64_t>(good.size() / 2)));

    HttpClient client;
    Downloader downloader{client};
    const DownloadSummary summary = downloader.download(options);

    EXPECT_FALSE(summary.ok());
    EXPECT_TRUE(summary.checksum_mismatch);
    EXPECT_EQ(flowget::classify(summary), ErrorCode::checksum_mismatch);
    EXPECT_TRUE(file_exists(output_path));
    EXPECT_EQ(static_cast<std::int64_t>(std::filesystem::file_size(from_utf8(output_path))),
              static_cast<std::int64_t>(good.size()));
    EXPECT_FALSE(sidecar_exists(output_path));

    // Exactly one restart from zero happened: attempt 1 = HEAD + probe + 1 outstanding resumed
    // range (the first half is complete and skipped), attempt 2 = HEAD + probe + 4 fresh ranges.
    EXPECT_EQ(server.request_count(), 2U + 1U + 2U + 4U);

    // A fresh download from the same broken server makes one attempt only (no auto-retry).
    const TempDir fresh_temp;
    const std::string fresh_path = to_utf8(fresh_temp.path() / "fresh.bin");
    DownloadOptions fresh_options = options;
    fresh_options.output_path = fresh_path;
    const std::size_t requests_before = server.request_count();
    const DownloadSummary fresh = downloader.download(fresh_options);
    EXPECT_FALSE(fresh.ok());
    EXPECT_TRUE(fresh.checksum_mismatch);
    EXPECT_TRUE(file_exists(fresh_path));
    EXPECT_FALSE(sidecar_exists(fresh_path));
    EXPECT_EQ(server.request_count() - requests_before, 2U + 4U);
}

TEST(HashIntegration, CancelDuringVerificationReportsCancelled) {
    const std::string payload = make_payload(4 * kMiB);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    DownloadOptions options;
    options.url = server.url("/cancel.bin");
    options.output_path = to_utf8(temp.path() / "out.bin");
    options.connections = 1;
    options.expected_sha256 = hash_of(payload);

    std::atomic<bool> cancel{false};
    options.on_verifying = [&cancel] { cancel.store(true, std::memory_order_relaxed); };

    HttpClient client;
    Downloader downloader{client};
    const DownloadSummary summary = downloader.download(options, {}, &cancel);

    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(flowget::classify(summary), ErrorCode::cancelled);
    EXPECT_FALSE(summary.checksum_verified);
    EXPECT_TRUE(file_exists(options.output_path));
    EXPECT_EQ(read_file(options.output_path), payload);
}

TEST(HashIntegration, ThrowingProgressCallbackStillBecomesInternalWithHash) {
    const std::string payload = make_payload(kPayloadSize);
    const std::string expected = hash_of(payload);

    for (const int connections : {1, 4}) {
        SCOPED_TRACE(connections == 1 ? "single stream" : "segmented");
        const std::size_t throttle = connections == 1 ? 4 * kMiB : 0;
        HttpTestServer server(
            [&payload, throttle](const Request&) { return ranged_response(payload, throttle); });

        const TempDir temp;
        DownloadOptions options;
        options.url = server.url("/throwing.bin");
        options.output_path = to_utf8(temp.path() / "out.bin");
        options.connections = connections;
        options.expected_sha256 = expected;

        HttpClient client;
        Downloader downloader{client};
        const DownloadSummary summary = downloader.download(options, [](const DownloadProgress&) {
            throw std::runtime_error("progress callback exploded");
        });

        EXPECT_FALSE(summary.ok());
        EXPECT_EQ(flowget::classify(summary), ErrorCode::internal);
        EXPECT_NE(flowget::describe_error(summary).find("progress callback exploded"),
                  std::string::npos)
            << flowget::describe_error(summary);
        EXPECT_FALSE(summary.checksum_verified);
    }
}

} // namespace
