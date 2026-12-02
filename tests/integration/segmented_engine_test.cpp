#include <flowget/download.h>
#include <flowget/probe.h>
#include <flowget/resume_state.h>
#include <flowget/segment_planner.h>
#include <flowget/storage.h>

#include "file_replace.h"
#include "segmented_download.h"
#include "support/http_test_server.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadOptions;
using flowget::DownloadProgress;
using flowget::FileOffset;
using flowget::HttpError;
using flowget::IStorage;
using flowget::OpenMode;
using flowget::ProbeResult;
using flowget::RangeSupport;
using flowget::ResumeParseResult;
using flowget::Segment;
using flowget::StorageError;
using flowget::StorageResult;
using flowget::detail::run_segmented;
using flowget::detail::SegmentedOutcome;
using flowget::detail::SegmentedSettings;
using flowget::detail::SegmentTask;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;

constexpr std::int64_t kMiB = 1024 * 1024;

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

std::filesystem::path make_temp_dir() {
    static std::atomic<int> counter{0};
    const std::filesystem::path directory =
        std::filesystem::current_path() / "tmp" /
        ("segmented-engine-" + std::to_string(counter.fetch_add(1)));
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

// Sidecar reads use the engine's reader (FILE_SHARE_READ|WRITE|DELETE); an ifstream does not share
// delete on Windows (tasks/lessons.md, 2026-11-29).
std::string read_sidecar_file(const std::string& utf8_path) {
    std::string contents;
    std::string error;
    EXPECT_TRUE(
        flowget::detail::read_file_utf8(utf8_path, flowget::kMaxResumeStateBytes, contents, error))
        << error;
    return contents;
}

void write_prefix(const std::string& utf8_path, const std::string& payload, std::int64_t size) {
    std::ofstream file{from_utf8(utf8_path), std::ios::binary | std::ios::trunc};
    ASSERT_GE(static_cast<std::int64_t>(payload.size()), size);
    file.write(payload.data(), size);
}

bool file_exists(const std::string& utf8_path) {
    return std::filesystem::exists(from_utf8(utf8_path));
}

ProbeResult make_probe(const std::string& url,
                       std::int64_t total,
                       std::string etag,
                       std::string last_modified) {
    ProbeResult probe;
    probe.status = 206;
    probe.content_length = total;
    probe.range_support = RangeSupport::supported;
    probe.effective_url = url;
    probe.etag = std::move(etag);
    probe.last_modified = std::move(last_modified);
    return probe;
}

// Start offset of a `Range: bytes=<start>-<last>` request, when the request carries one.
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
    const std::string_view digits = value.substr(kPrefix.size());
    const std::size_t dash = digits.find('-');
    if (dash == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view number = digits.substr(0, dash);
    std::int64_t start = 0;
    const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), start);
    if (error != std::errc{} || end != number.data() + number.size()) {
        return std::nullopt;
    }
    return start;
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

// Delegates everything to the real storage but fails every flush, which is how a disk that stops
// accepting data looks to the engine.
class FlushFailingStorage final : public IStorage {
public:
    explicit FlushFailingStorage(std::unique_ptr<IStorage> inner) : inner_(std::move(inner)) {}

    StorageResult open(const std::string& utf8_path, OpenMode mode) override {
        return inner_->open(utf8_path, mode);
    }

    StorageResult reopen() override {
        return inner_->reopen();
    }

    StorageResult close() override {
        return inner_->close();
    }

    [[nodiscard]] bool is_open() const noexcept override {
        return inner_->is_open();
    }

    StorageResult preallocate(FileOffset size) override {
        return inner_->preallocate(size);
    }

    StorageResult write_at(FileOffset offset,
                           const std::byte* data,
                           std::size_t size,
                           std::size_t& written) override {
        return inner_->write_at(offset, data, size, written);
    }

    StorageResult
    read_at(FileOffset offset, std::byte* data, std::size_t size, std::size_t& read) override {
        return inner_->read_at(offset, data, size, read);
    }

    StorageResult flush() override {
        return StorageResult{StorageError::flush, 1, "injected flush failure"};
    }

    StorageResult size(FileOffset& out) override {
        return inner_->size(out);
    }

private:
    std::unique_ptr<IStorage> inner_;
};

// Accepts a bounded number of bytes, then fails every write. A failed write can leave a prefix on
// disk; the checkpoint must never count bytes it did not acknowledge.
class FailAfterStorage final : public IStorage {
public:
    FailAfterStorage(std::unique_ptr<IStorage> inner, std::shared_ptr<std::int64_t> accepted)
        : inner_(std::move(inner)), accepted_(std::move(accepted)) {}

    StorageResult open(const std::string& utf8_path, OpenMode mode) override {
        return inner_->open(utf8_path, mode);
    }

    StorageResult reopen() override {
        return inner_->reopen();
    }

    StorageResult close() override {
        return inner_->close();
    }

    [[nodiscard]] bool is_open() const noexcept override {
        return inner_->is_open();
    }

    StorageResult preallocate(FileOffset size) override {
        return inner_->preallocate(size);
    }

    StorageResult write_at(FileOffset offset,
                           const std::byte* data,
                           std::size_t size,
                           std::size_t& written) override {
        const std::lock_guard<std::mutex> lock{mutex_};
        constexpr std::int64_t kLimit = 2 * 1024 * 1024;
        written = 0;
        if (*accepted_ >= kLimit) {
            return StorageResult{StorageError::write, 1, "injected write failure"};
        }
        const std::int64_t remaining = kLimit - *accepted_;
        if (static_cast<std::int64_t>(size) <= remaining) {
            const StorageResult result = inner_->write_at(offset, data, size, written);
            *accepted_ += static_cast<std::int64_t>(written);
            return result;
        }
        // The last write crosses the limit: keep the prefix that reached the file, then report the
        // failure. A caller must not count the unacknowledged tail.
        std::size_t part = 0;
        const StorageResult result =
            inner_->write_at(offset, data, static_cast<std::size_t>(remaining), part);
        *accepted_ += static_cast<std::int64_t>(part);
        written = part;
        if (!result.ok()) {
            return result;
        }
        return StorageResult{StorageError::write, 1, "injected write failure"};
    }

    StorageResult
    read_at(FileOffset offset, std::byte* data, std::size_t size, std::size_t& read) override {
        return inner_->read_at(offset, data, size, read);
    }

    StorageResult flush() override {
        return inner_->flush();
    }

    StorageResult size(FileOffset& out) override {
        return inner_->size(out);
    }

private:
    std::unique_ptr<IStorage> inner_;
    std::shared_ptr<std::int64_t> accepted_;
    std::mutex mutex_;
};

// Records every accepted write so a test can prove that a retry never rewrites a byte range.
class RecordingStorage final : public IStorage {
public:
    using Ranges = std::vector<std::pair<std::int64_t, std::int64_t>>;

    RecordingStorage(std::unique_ptr<IStorage> inner, std::shared_ptr<Ranges> ranges)
        : inner_(std::move(inner)), ranges_(std::move(ranges)) {}

    StorageResult open(const std::string& utf8_path, OpenMode mode) override {
        return inner_->open(utf8_path, mode);
    }

    StorageResult reopen() override {
        return inner_->reopen();
    }

    StorageResult close() override {
        return inner_->close();
    }

    [[nodiscard]] bool is_open() const noexcept override {
        return inner_->is_open();
    }

    StorageResult preallocate(FileOffset size) override {
        return inner_->preallocate(size);
    }

    StorageResult write_at(FileOffset offset,
                           const std::byte* data,
                           std::size_t size,
                           std::size_t& written) override {
        const StorageResult result = inner_->write_at(offset, data, size, written);
        if (result.ok() && written > 0) {
            const std::lock_guard<std::mutex> lock{mutex_};
            ranges_->emplace_back(static_cast<std::int64_t>(offset),
                                  static_cast<std::int64_t>(offset) +
                                      static_cast<std::int64_t>(written));
        }
        return result;
    }

    StorageResult
    read_at(FileOffset offset, std::byte* data, std::size_t size, std::size_t& read) override {
        return inner_->read_at(offset, data, size, read);
    }

    StorageResult flush() override {
        return inner_->flush();
    }

    StorageResult size(FileOffset& out) override {
        return inner_->size(out);
    }

private:
    std::unique_ptr<IStorage> inner_;
    std::shared_ptr<Ranges> ranges_;
    std::mutex mutex_;
};

class SegmentedEngineTest : public ::testing::Test {
protected:
    DownloadOptions options(const HttpTestServer& server, const std::string& name) {
        DownloadOptions result;
        result.url = server.url("/" + name);
        result.output_path = to_utf8(make_temp_dir() / name);
        return result;
    }
};

TEST_F(SegmentedEngineTest, ResumesFromTaskProgressAndSkipsFinishedRanges) {
    const std::string payload = make_payload(static_cast<std::size_t>(4 * kMiB));
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "resume.bin");
    const ProbeResult probe = make_probe(download.url, 4 * kMiB, "\"strong\"", "");

    // Bytes [0, 512 KiB) and the whole second range are already durable. The file is sparse: the
    // zeros elsewhere are what the engine is expected to overwrite.
    {
        std::ofstream file{from_utf8(download.output_path), std::ios::binary | std::ios::trunc};
    }
    std::error_code resized;
    std::filesystem::resize_file(from_utf8(download.output_path), 2 * kMiB, resized);
    ASSERT_FALSE(resized) << resized.message();
    {
        std::fstream file{from_utf8(download.output_path),
                          std::ios::binary | std::ios::in | std::ios::out};
        file.seekp(0);
        file.write(payload.data(), 512 * 1024);
        file.seekp(kMiB);
        file.write(payload.data() + kMiB, kMiB);
    }

    const std::vector<SegmentTask> tasks = {
        {Segment{0, kMiB}, 512 * 1024},
        {Segment{kMiB, kMiB}, kMiB},
        {Segment{2 * kMiB, kMiB}, 0},
        {Segment{3 * kMiB, kMiB}, 0},
    };

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    ASSERT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(outcome.summary.connections, 3);
    EXPECT_EQ(outcome.summary.bytes_written, 4 * kMiB);
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_FALSE(file_exists(flowget::resume_sidecar_path(download.output_path)));

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 3U);
    bool saw_resumed_range = false;
    for (const Request& request : requests) {
        const auto range = request.headers.find("range");
        ASSERT_NE(range, request.headers.end());
        // The finished second range must not be requested again.
        EXPECT_EQ(range->second.find("bytes=1048576-"), std::string::npos) << range->second;
        saw_resumed_range =
            saw_resumed_range || range->second.find("bytes=524288-1048575") != std::string::npos;
        const auto if_range = request.headers.find("if-range");
        ASSERT_NE(if_range, request.headers.end());
        EXPECT_EQ(if_range->second, "\"strong\"");
    }
    EXPECT_TRUE(saw_resumed_range);
}

TEST_F(SegmentedEngineTest, WeakEtagFallsBackToLastModifiedForIfRange) {
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "weak.bin");
    constexpr std::string_view kLastModified = "Tue, 17 Nov 2026 10:00:00 GMT";
    const ProbeResult probe =
        make_probe(download.url, 2 * kMiB, "W/\"weak\"", std::string{kLastModified});
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0}, {Segment{kMiB, kMiB}, 0}};

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(read_file(download.output_path), payload);

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 2U);
    for (const Request& request : requests) {
        const auto if_range = request.headers.find("if-range");
        ASSERT_NE(if_range, request.headers.end());
        EXPECT_EQ(if_range->second, kLastModified);
    }
}

TEST_F(SegmentedEngineTest, WithoutAValidatorNoIfRangeAndNoCheckpointIsWritten) {
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "novalidator.bin");
    const ProbeResult probe = make_probe(download.url, 2 * kMiB, "", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0}, {Segment{kMiB, kMiB}, 0}};

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_FALSE(file_exists(flowget::resume_sidecar_path(download.output_path)));

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 2U);
    for (const Request& request : requests) {
        EXPECT_EQ(request.headers.find("if-range"), request.headers.end());
    }
}

TEST_F(SegmentedEngineTest, CancellationPublishesACheckpoint) {
    const std::string payload = make_payload(static_cast<std::size_t>(4 * kMiB));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        response.throttle_bytes_per_second = 512 * 1024;
        return response;
    });

    DownloadOptions download = options(server, "checkpoint.bin");
    const ProbeResult probe = make_probe(download.url, 4 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0},
                                            {Segment{kMiB, kMiB}, 0},
                                            {Segment{2 * kMiB, kMiB}, 0},
                                            {Segment{3 * kMiB, kMiB}, 0}};

    std::atomic<bool> cancel{false};
    SegmentedSettings settings;
    settings.checkpoint_interval = std::chrono::milliseconds{20};
    const SegmentedOutcome outcome = run_segmented(
        download,
        probe,
        tasks,
        [&cancel](const DownloadProgress& update) {
            if (update.bytes_written >= 512 * 1024) {
                cancel.store(true);
            }
        },
        &cancel,
        settings);
    EXPECT_EQ(outcome.summary.http.error, HttpError::aborted);

    const std::string sidecar = flowget::resume_sidecar_path(download.output_path);
    ASSERT_TRUE(file_exists(sidecar));
    std::string contents;
    std::string error;
    ASSERT_TRUE(
        flowget::detail::read_file_utf8(sidecar, flowget::kMaxResumeStateBytes, contents, error))
        << error;
    const ResumeParseResult parsed = flowget::parse_resume_state(contents);
    ASSERT_TRUE(parsed.ok()) << parsed.error;
    EXPECT_EQ(parsed.state.url, download.url);
    EXPECT_EQ(parsed.state.total_bytes, 4 * kMiB);
    EXPECT_GT(parsed.state.bytes_done(), 0);
    EXPECT_TRUE(file_exists(download.output_path));
}

TEST_F(SegmentedEngineTest, FlushFailureEndsWithIoAndKeepsTheOldSidecar) {
    const std::string payload = make_payload(static_cast<std::size_t>(4 * kMiB));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "flushfail.bin");
    const ProbeResult probe = make_probe(download.url, 4 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 512 * 1024},
                                            {Segment{kMiB, kMiB}, 0},
                                            {Segment{2 * kMiB, kMiB}, 0},
                                            {Segment{3 * kMiB, kMiB}, 0}};

    write_prefix(download.output_path, payload, 512 * 1024);
    const std::string sidecar = flowget::resume_sidecar_path(download.output_path);
    const std::string previous = "previous sidecar\n";
    {
        std::ofstream file{from_utf8(sidecar), std::ios::binary | std::ios::trunc};
        file << previous;
    }

    SegmentedSettings settings;
    settings.storage_factory = [] {
        return std::make_unique<FlushFailingStorage>(flowget::make_platform_storage());
    };
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);

    EXPECT_EQ(outcome.summary.http.error, HttpError::io);
    EXPECT_NE(outcome.summary.message.find("flush"), std::string::npos) << outcome.summary.message;
    EXPECT_EQ(read_sidecar_file(sidecar), previous);
    EXPECT_FALSE(file_exists(sidecar + ".tmp"));
    EXPECT_TRUE(file_exists(download.output_path));
}

TEST_F(SegmentedEngineTest, CheckpointNeverClaimsBytesThatFailedToWrite) {
    const std::string payload = make_payload(static_cast<std::size_t>(4 * kMiB));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "failed-writes.bin");
    const ProbeResult probe = make_probe(download.url, 4 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0},
                                            {Segment{kMiB, kMiB}, 0},
                                            {Segment{2 * kMiB, kMiB}, 0},
                                            {Segment{3 * kMiB, kMiB}, 0}};

    auto accepted = std::make_shared<std::int64_t>(0);
    SegmentedSettings settings;
    settings.storage_factory = [accepted] {
        return std::make_unique<FailAfterStorage>(flowget::make_platform_storage(), accepted);
    };
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);

    EXPECT_EQ(outcome.summary.http.error, HttpError::io);
    EXPECT_NE(outcome.summary.message.find("injected write failure"), std::string::npos);

    const std::string sidecar = flowget::resume_sidecar_path(download.output_path);
    ASSERT_TRUE(file_exists(sidecar));
    std::string contents;
    std::string error;
    ASSERT_TRUE(
        flowget::detail::read_file_utf8(sidecar, flowget::kMaxResumeStateBytes, contents, error))
        << error;
    const ResumeParseResult parsed = flowget::parse_resume_state(contents);
    ASSERT_TRUE(parsed.ok()) << parsed.error;
    EXPECT_GT(parsed.state.bytes_done(), 0);
    EXPECT_LE(parsed.state.bytes_done(), *accepted);
    EXPECT_LT(*accepted, 4 * kMiB);
}

TEST_F(SegmentedEngineTest, IoErrorIsNotRetried) {
    // A storage failure is permanent: the next attempt would hit the same disk. Every planned range
    // gets exactly one request and the engine reports io instead of falling back or retrying.
    const std::string payload = make_payload(static_cast<std::size_t>(4 * kMiB));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "io-no-retry.bin");
    const ProbeResult probe = make_probe(download.url, 4 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0},
                                            {Segment{kMiB, kMiB}, 0},
                                            {Segment{2 * kMiB, kMiB}, 0},
                                            {Segment{3 * kMiB, kMiB}, 0}};

    auto accepted = std::make_shared<std::int64_t>(0);
    SegmentedSettings settings;
    settings.storage_factory = [accepted] {
        return std::make_unique<FailAfterStorage>(flowget::make_platform_storage(), accepted);
    };
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);

    EXPECT_EQ(outcome.summary.http.error, HttpError::io);
    EXPECT_TRUE(outcome.fallback_reason.empty());
    EXPECT_EQ(server.request_count(), 4U);
}

TEST_F(SegmentedEngineTest, SegmentRetriesFromDurableDone) {
    // A mid-segment transport failure publishes a checkpoint and the retry resumes at that durable
    // offset, so the bytes already on disk are never requested (and never written) twice.
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    constexpr std::size_t kDrop = 128 * 1024;
    CapturedRequests captured;
    std::atomic<bool> dropped{false};
    HttpTestServer server([&payload, &captured, &dropped](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        if (!dropped.exchange(true)) {
            response.drop_after_bytes = kDrop;
        }
        return response;
    });

    DownloadOptions download = options(server, "retry-durable.bin");
    const ProbeResult probe = make_probe(download.url, 2 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, 2 * kMiB}, 0}};

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    ASSERT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(outcome.summary.bytes_written, 2 * kMiB);
    EXPECT_EQ(read_file(download.output_path), payload);

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 2U);
    const auto first = requests[0].headers.find("range");
    const auto second = requests[1].headers.find("range");
    ASSERT_NE(first, requests[0].headers.end());
    ASSERT_NE(second, requests[1].headers.end());
    EXPECT_EQ(first->second, "bytes=0-2097151");
    EXPECT_EQ(second->second, "bytes=131072-2097151");
    // The retry proves byte identity and resumes from the published checkpoint.
    const auto if_range = requests[1].headers.find("if-range");
    ASSERT_NE(if_range, requests[1].headers.end());
    EXPECT_EQ(if_range->second, "\"strong\"");
}

TEST_F(SegmentedEngineTest, RetryNeverWritesSameRangeTwice) {
    // Instrumented storage: every accepted write is recorded. With a validator the retry resumes at
    // the exact end of the durable prefix, so the sorted write ranges never overlap.
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    constexpr std::size_t kDrop = 128 * 1024;
    std::atomic<bool> dropped{false};
    HttpTestServer server([&payload, &dropped](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        if (!dropped.exchange(true)) {
            response.drop_after_bytes = kDrop;
        }
        return response;
    });

    DownloadOptions download = options(server, "no-double-write.bin");
    const ProbeResult probe = make_probe(download.url, 2 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, 2 * kMiB}, 0}};

    auto ranges = std::make_shared<RecordingStorage::Ranges>();
    SegmentedSettings settings;
    settings.storage_factory = [ranges] {
        return std::make_unique<RecordingStorage>(flowget::make_platform_storage(), ranges);
    };
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    ASSERT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(read_file(download.output_path), payload);

    std::sort(ranges->begin(), ranges->end());
    ASSERT_FALSE(ranges->empty());
    for (std::size_t index = 1; index < ranges->size(); ++index) {
        EXPECT_LE((*ranges)[index - 1].second, (*ranges)[index].first)
            << "write [" << (*ranges)[index - 1].first << ", " << (*ranges)[index - 1].second
            << ") overlaps [" << (*ranges)[index].first << ", " << (*ranges)[index].second << ")";
    }
}

TEST_F(SegmentedEngineTest, NoValidatorRetryRestartsSegmentFromItsStart) {
    // Without a validator there is no checkpoint to trust, so the retry restarts at the beginning
    // of its own range. Positional writes make that safe; the high-water still bounds the budget.
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    constexpr std::size_t kDrop = 128 * 1024;
    CapturedRequests captured;
    std::atomic<bool> dropped{false};
    HttpTestServer server([&payload, &captured, &dropped](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        if (!dropped.exchange(true)) {
            response.drop_after_bytes = kDrop;
        }
        return response;
    });

    DownloadOptions download = options(server, "retry-no-validator.bin");
    const ProbeResult probe = make_probe(download.url, 2 * kMiB, "", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, 2 * kMiB}, 0}};

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(read_file(download.output_path), payload);

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 2U);
    const auto second = requests[1].headers.find("range");
    ASSERT_NE(second, requests[1].headers.end());
    EXPECT_EQ(second->second, "bytes=0-2097151");
    EXPECT_EQ(requests[1].headers.find("if-range"), requests[1].headers.end());
}

TEST_F(SegmentedEngineTest, ThrottleStormLowersBudgetAndCompletes) {
    // Eight segments answering 429 are one server condition: the budget halves once, the storm does
    // not collapse it to one, and every range still completes.
    const std::string payload = make_payload(static_cast<std::size_t>(4 * kMiB));
    std::atomic<int> throttled{0};
    HttpTestServer server([&payload, &throttled](const Request&) {
        Response response;
        if (throttled.fetch_add(1) < 4) {
            response.status = 429;
            response.headers["Retry-After"] = "0";
            response.body = "slow down";
            return response;
        }
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "throttle-storm.bin");
    const ProbeResult probe = make_probe(download.url, 4 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0},
                                            {Segment{kMiB, kMiB}, 0},
                                            {Segment{2 * kMiB, kMiB}, 0},
                                            {Segment{3 * kMiB, kMiB}, 0}};

    flowget::ConnectionBudget budget{4};
    SegmentedSettings settings;
    settings.connection_budget = &budget;
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);

    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    ASSERT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_EQ(budget.limit(), 2);
    EXPECT_GE(server.request_count(), 8U);
}

TEST_F(SegmentedEngineTest, TwentyDisconnectsWithProgressComplete) {
    // Every request drops after 128 KiB but each attempt still advances its high-water, so the
    // retry budget is refreshed and the download completes after more than twenty requests.
    const std::string payload = make_payload(static_cast<std::size_t>(4 * kMiB));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        response.drop_after_bytes = 128 * 1024;
        return response;
    });

    DownloadOptions download = options(server, "twenty-drops.bin");
    const ProbeResult probe = make_probe(download.url, 4 * kMiB, "\"strong\"", "");
    std::vector<SegmentTask> tasks;
    for (int index = 0; index < 8; ++index) {
        tasks.push_back(SegmentTask{Segment{index * 512 * 1024, 512 * 1024}, 0});
    }

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    ASSERT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_GE(server.request_count(), 20U);
}

TEST_F(SegmentedEngineTest, CancellationDuringBackoffIsPrompt) {
    // A long Retry-After must not delay Ctrl+C: the engine wakes from the backoff poll, keeps the
    // durable prefix and reports aborted within the 2 s cancellation budget.
    const std::string payload = make_payload(static_cast<std::size_t>(kMiB));
    constexpr std::int64_t kPrefix = 256 * 1024;
    std::atomic<bool> failed{false};
    std::atomic<bool> cancel{false};
    HttpTestServer server([&failed](const Request&) {
        Response response;
        response.status = 503;
        response.headers["Retry-After"] = "30";
        response.body = "busy";
        failed.store(true);
        return response;
    });

    DownloadOptions download = options(server, "cancel-backoff.bin");
    const ProbeResult probe = make_probe(download.url, kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, kPrefix}};

    // Pre-seed the durable prefix so the resumed attempt does not truncate it.
    {
        std::ofstream file{from_utf8(download.output_path), std::ios::binary | std::ios::trunc};
    }
    std::error_code resized;
    std::filesystem::resize_file(from_utf8(download.output_path), kMiB, resized);
    ASSERT_FALSE(resized) << resized.message();
    {
        std::fstream file{from_utf8(download.output_path),
                          std::ios::binary | std::ios::in | std::ios::out};
        file.seekp(0);
        file.write(payload.data(), kPrefix);
    }

    const auto started = std::chrono::steady_clock::now();
    const SegmentedOutcome outcome = run_segmented(
        download,
        probe,
        tasks,
        [&failed, &cancel](const DownloadProgress&) {
            if (failed.load()) {
                cancel.store(true);
            }
        },
        &cancel,
        SegmentedSettings{});
    const auto elapsed = std::chrono::steady_clock::now() - started;

    EXPECT_EQ(outcome.summary.http.error, HttpError::aborted);
    EXPECT_LT(elapsed, std::chrono::seconds{2});
    EXPECT_EQ(outcome.summary.bytes_written, kPrefix);
    // The prefix survived: cancel never truncates a resumed file.
    const std::string on_disk = read_file(download.output_path);
    ASSERT_GE(static_cast<std::int64_t>(on_disk.size()), kPrefix);
    EXPECT_EQ(on_disk.substr(0, static_cast<std::size_t>(kPrefix)),
              payload.substr(0, static_cast<std::size_t>(kPrefix)));
}

TEST_F(SegmentedEngineTest, Retries403AfterProgressAsThrottle) {
    // A 403 that arrives after the segment already has durable bytes is a throttle signal, not a
    // permanent failure: the engine retries it, halves the budget and still completes. The retry
    // range starts after the 128 KiB that the dropped attempt made durable, which proves the 403
    // was not the first request for that segment.
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    constexpr std::size_t kDrop = 128 * 1024;
    std::atomic<int> second_half_attempts{0};
    HttpTestServer server([&payload, &second_half_attempts](const Request& request) {
        Response response;
        const std::optional<std::int64_t> start = range_start(request);
        if (!start.has_value() || *start < kMiB) {
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            return response;
        }
        const int attempt = second_half_attempts.fetch_add(1);
        if (attempt == 0) {
            // Make progress, then lose the connection: the retry resumes from a durable prefix.
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            response.drop_after_bytes = kDrop;
            return response;
        }
        if (attempt == 1) {
            // 403 with a body that must never be written into the output.
            response.status = 403;
            response.body = "slow down";
            return response;
        }
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "403-after-progress.bin");
    const ProbeResult probe = make_probe(download.url, 2 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0}, {Segment{kMiB, kMiB}, 0}};

    flowget::ConnectionBudget budget{2};
    SegmentedSettings settings;
    settings.connection_budget = &budget;
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);

    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(read_file(download.output_path), payload);
    // One throttle signal halves the target; a retry is not a second signal.
    EXPECT_EQ(budget.limit(), 1);
}

TEST_F(SegmentedEngineTest, LongFlakyDownloadDoesNotHitTheStormCap) {
    // A long download where every attempt makes progress is not a storm. The storm cap counts
    // consecutive no-progress retries, so this must finish even though it needs far more than
    // max(16, 4 * segments) requests.
    const std::string payload = make_payload(static_cast<std::size_t>(8 * kMiB));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        response.drop_after_bytes = 128 * 1024;
        return response;
    });

    DownloadOptions download = options(server, "long-flaky.bin");
    download.retry.base_backoff = std::chrono::milliseconds{1};
    download.retry.backoff_cap = std::chrono::milliseconds{1};
    download.retry.retry_after_floor = std::chrono::milliseconds{1};
    const ProbeResult probe = make_probe(download.url, 8 * kMiB, "\"strong\"", "");
    std::vector<SegmentTask> tasks;
    for (int index = 0; index < 4; ++index) {
        tasks.push_back(SegmentTask{Segment{index * 2 * kMiB, 2 * kMiB}, 0});
    }

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_GE(server.request_count(), 40U);
}

TEST_F(SegmentedEngineTest, NoProgressStormStillHitsTheCap) {
    // The progress reset must not remove the cap: a server that never lets an attempt make progress
    // still ends the download after the storm budget instead of retrying forever.
    const std::string payload = make_payload(static_cast<std::size_t>(4 * kMiB));
    HttpTestServer server([](const Request&) {
        Response response;
        response.status = 503;
        response.retry_after = "0";
        response.body = "busy";
        return response;
    });

    DownloadOptions download = options(server, "no-progress-storm.bin");
    download.retry.base_backoff = std::chrono::milliseconds{1};
    download.retry.backoff_cap = std::chrono::milliseconds{1};
    download.retry.retry_after_floor = std::chrono::milliseconds{1};
    download.retry.max_consecutive_no_progress_attempts = 1000;
    download.retry.max_retry_wait_without_progress = std::chrono::seconds{60};
    download.retry.max_no_progress_wall = std::chrono::seconds{60};
    const ProbeResult probe = make_probe(download.url, 4 * kMiB, "\"strong\"", "");
    std::vector<SegmentTask> tasks;
    for (int index = 0; index < 4; ++index) {
        tasks.push_back(SegmentTask{Segment{index * kMiB, kMiB}, 0});
    }

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    EXPECT_EQ(outcome.summary.http.error, HttpError::http_status);
    EXPECT_NE(outcome.summary.message.find("storm cap"), std::string::npos)
        << outcome.summary.message;
    EXPECT_GE(server.request_count(), 16U);
}

TEST_F(SegmentedEngineTest, ActiveProgressKeepsTheStormBudgetAlive) {
    // One segment keeps answering 503 while the other three are still streaming. Their in-flight
    // bytes are download-wide progress, so the storm budget must reset without waiting for an
    // attempt to finish. Before the loop-level progress mark this download died at the storm cap.
    const std::string payload = make_payload(static_cast<std::size_t>(8 * kMiB));
    std::atomic<int> throttled_attempts{0};
    HttpTestServer server([&payload, &throttled_attempts](const Request& request) {
        Response response;
        const std::optional<std::int64_t> start = range_start(request);
        if (start.has_value() && *start == 0) {
            if (throttled_attempts.fetch_add(1) < 20) {
                response.status = 503;
                response.body = "busy";
                return response;
            }
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            return response;
        }
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        // Slow enough to keep the other three segments streaming for the whole 503 chain.
        response.throttle_bytes_per_second = 1024 * 1024;
        return response;
    });

    DownloadOptions download = options(server, "active-progress-storm.bin");
    download.retry.base_backoff = std::chrono::milliseconds{100};
    download.retry.backoff_cap = std::chrono::milliseconds{100};
    download.retry.max_consecutive_no_progress_attempts = 1000;
    download.retry.max_retry_wait_without_progress = std::chrono::seconds{60};
    download.retry.max_no_progress_wall = std::chrono::seconds{60};
    const ProbeResult probe = make_probe(download.url, 8 * kMiB, "\"strong\"", "");
    std::vector<SegmentTask> tasks;
    for (int index = 0; index < 4; ++index) {
        tasks.push_back(SegmentTask{Segment{index * 2 * kMiB, 2 * kMiB}, 0});
    }

    // The first 503 halves the target; a budget wider than the four planned tasks keeps the retry
    // running while the other three stream, which is the situation under test.
    flowget::ConnectionBudget budget{8};
    SegmentedSettings settings;
    settings.connection_budget = &budget;
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_GE(throttled_attempts.load(), 20);
}

TEST_F(SegmentedEngineTest, WallDoesNotFireWhileOtherSegmentsStream) {
    // The failing segment made progress, then its retry answered 503 with a deliberately slow body.
    // That attempt outlives the wall, while the other segment is still streaming. The in-flight
    // bytes of the other segment must move both the download-wide wall and the per-task wall;
    // before the loop-level progress mark this download died at the wall even though it kept
    // moving.
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    const std::string slow_error_body(static_cast<std::size_t>(kMiB), 'x');
    std::atomic<int> first_attempts{0};
    HttpTestServer server([&payload, &slow_error_body, &first_attempts](const Request& request) {
        Response response;
        const std::optional<std::int64_t> start = range_start(request);
        if (start.has_value() && *start < kMiB) {
            const int attempt = first_attempts.fetch_add(1);
            if (attempt == 0) {
                response.status = 200;
                response.honor_range = true;
                response.body = payload;
                response.drop_after_bytes = 128 * 1024;
                return response;
            }
            if (attempt == 1) {
                // One second of error body: longer than the 400 ms wall below.
                response.status = 503;
                response.body = slow_error_body;
                response.throttle_bytes_per_second = kMiB;
                return response;
            }
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            return response;
        }
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        // Slow enough to keep the other segment streaming while the 503 body drains.
        response.throttle_bytes_per_second = 512 * 1024;
        return response;
    });

    DownloadOptions download = options(server, "wall-other-streams.bin");
    download.retry.max_no_progress_wall = std::chrono::milliseconds{400};
    download.retry.base_backoff = std::chrono::milliseconds{10};
    download.retry.backoff_cap = std::chrono::milliseconds{10};
    download.retry.max_consecutive_no_progress_attempts = 1000;
    download.retry.max_retry_wait_without_progress = std::chrono::seconds{60};
    const ProbeResult probe = make_probe(download.url, 2 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0}, {Segment{kMiB, kMiB}, 0}};

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_GE(first_attempts.load(), 2);
}

TEST_F(SegmentedEngineTest, TerminalFailurePublishesTheFinalCheckpoint) {
    // The pre-S6b2 engine checkpointed every finished segment, including a failed one. A terminal
    // retry verdict must keep that guarantee: the bytes the last attempt accepted are on disk and
    // the next run may resume from them.
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    constexpr std::int64_t kFirstDrop = 128 * 1024;
    constexpr std::int64_t kSmallDrop = 1024;
    std::atomic<bool> failing{true};
    CapturedRequests captured;
    HttpTestServer server([&payload, &failing, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        if (failing.load()) {
            response.drop_after_bytes = request.index == 0 ? static_cast<std::size_t>(kFirstDrop)
                                                           : static_cast<std::size_t>(kSmallDrop);
        }
        return response;
    });

    DownloadOptions download = options(server, "terminal-checkpoint.bin");
    download.retry.max_consecutive_no_progress_attempts = 2;
    download.retry.base_backoff = std::chrono::milliseconds{1};
    download.retry.backoff_cap = std::chrono::milliseconds{1};
    download.retry.max_retry_wait_without_progress = std::chrono::seconds{60};
    download.retry.max_no_progress_wall = std::chrono::seconds{60};
    const ProbeResult probe = make_probe(download.url, 2 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, 2 * kMiB}, 0}};

    const SegmentedOutcome failed =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    EXPECT_EQ(failed.summary.http.error, HttpError::connect);
    EXPECT_FALSE(failed.summary.ok());

    const std::string sidecar = flowget::resume_sidecar_path(download.output_path);
    ASSERT_TRUE(file_exists(sidecar));
    const ResumeParseResult parsed = flowget::parse_resume_state(read_sidecar_file(sidecar));
    ASSERT_TRUE(parsed.ok()) << parsed.error;
    const std::int64_t durable = kFirstDrop + (2 * kSmallDrop);
    EXPECT_EQ(parsed.state.bytes_done(), durable);

    // The next run continues from the checkpoint instead of re-downloading the durable prefix.
    failing.store(false);
    const std::vector<SegmentTask> retry_tasks = {
        {Segment{parsed.state.segments.front().start, parsed.state.segments.front().length()},
         parsed.state.segments.front().done}};
    const SegmentedOutcome resumed =
        run_segmented(download, probe, retry_tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(resumed.summary.ok()) << resumed.summary.message;
    EXPECT_EQ(read_file(download.output_path), payload);

    const std::vector<Request> requests = captured.snapshot();
    ASSERT_FALSE(requests.empty());
    const auto last_range = requests.back().headers.find("range");
    ASSERT_NE(last_range, requests.back().headers.end());
    EXPECT_EQ(last_range->second,
              "bytes=" + std::to_string(durable) + "-" + std::to_string(2 * kMiB - 1));
}

TEST_F(SegmentedEngineTest, ServerIgnoringRangeAndDroppingTerminates) {
    // A server that ignores Range and streams the whole representation is a semantic mismatch, not
    // progress: the engine must fall back once instead of retrying the same range forever.
    const std::string payload = make_payload(static_cast<std::size_t>(2 * kMiB));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.body = payload;
        response.drop_after_bytes = 128 * 1024;
        return response;
    });

    DownloadOptions download = options(server, "ignore-range-drop.bin");
    const ProbeResult probe = make_probe(download.url, 2 * kMiB, "\"strong\"", "");
    const std::vector<SegmentTask> tasks = {{Segment{0, kMiB}, 0}, {Segment{kMiB, kMiB}, 0}};

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    // A fallback is not an engine error: the caller retries the file as one stream.
    EXPECT_NE(outcome.fallback_reason.find("instead of 206"), std::string::npos)
        << outcome.fallback_reason;
    EXPECT_FALSE(outcome.resume_invalidated);
    EXPECT_GE(server.request_count(), 1U);
    EXPECT_LE(server.request_count(), 2U);
}

} // namespace
