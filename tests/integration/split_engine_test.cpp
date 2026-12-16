// S7b: scripted-split tests for the segmented engine. These tests do not use DynamicSplitter; they
// drive the engine's SplitPolicy seam with deterministic, position-based scripts so the mechanics
// (truncation limit, task appending, sorted checkpoint, durable_done mapping, budget) can be proven
// without wall-clock decisions.

#include <flowget/download.h>
#include <flowget/dynamic_splitter.h>
#include <flowget/probe.h>
#include <flowget/rate_limiter.h>
#include <flowget/resume_state.h>
#include <flowget/segment_planner.h>
#include <flowget/sha256.h>
#include <flowget/storage.h>

#include "file_replace.h"
#include "segmented_download.h"
#include "support/http_test_server.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadOptions;
using flowget::IStorage;
using flowget::OpenMode;
using flowget::ProbeResult;
using flowget::RangeSupport;
using flowget::ResumeParseResult;
using flowget::Segment;
using flowget::SplitCandidate;
using flowget::SplitDecision;
using flowget::StorageResult;
using flowget::detail::run_segmented;
using flowget::detail::SegmentedOutcome;
using flowget::detail::SegmentedSettings;
using flowget::detail::SegmentTask;
using flowget::detail::SplitPolicy;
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

std::string hash_of(std::string_view bytes) {
    return flowget::Sha256::hex_digest(bytes.data(), bytes.size());
}

std::string file_hash(const std::string& utf8_path) {
    return hash_of(read_file(utf8_path));
}

ProbeResult make_probe(const std::string& url, std::int64_t total, std::string etag) {
    ProbeResult probe;
    probe.status = 206;
    probe.content_length = total;
    probe.range_support = RangeSupport::supported;
    probe.effective_url = url;
    probe.etag = std::move(etag);
    return probe;
}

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
    std::int64_t start = 0;
    const std::string_view number = digits.substr(0, dash);
    const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), start);
    if (error != std::errc{} || end != number.data() + number.size()) {
        return std::nullopt;
    }
    return start;
}

std::string range_header(const Request& request) {
    const auto iterator = request.headers.find("range");
    return iterator == request.headers.end() ? std::string{} : iterator->second;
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

// Records every accepted write so the test can prove that the split layout never overlaps and that
// the donor never writes past its truncation limit.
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

    StorageResult preallocate(flowget::FileOffset size) override {
        return inner_->preallocate(size);
    }

    StorageResult write_at(flowget::FileOffset offset,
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

    StorageResult read_at(flowget::FileOffset offset,
                          std::byte* data,
                          std::size_t size,
                          std::size_t& read) override {
        return inner_->read_at(offset, data, size, read);
    }

    StorageResult flush() override {
        return inner_->flush();
    }

    StorageResult size(flowget::FileOffset& out) override {
        return inner_->size(out);
    }

private:
    std::unique_ptr<IStorage> inner_;
    std::shared_ptr<Ranges> ranges_;
    std::mutex mutex_;
};

// One scripted decision: it becomes visible once the donor has reached `trigger_position` (or, for
// the finished-donor case, once on_finished was seen). A normal step is consumed by
// on_split_applied; `return_once` steps are consumed when handed to the engine, which lets the
// tests show that an invalid decision is ignored instead of retried forever.
struct ScriptStep {
    std::size_t donor = 0;
    std::int64_t split_at = 0;
    std::int64_t trigger_position = 0;
    bool wait_for_finished = false;
    bool return_once = false;
};

class ScriptedPolicy final : public SplitPolicy {
public:
    explicit ScriptedPolicy(std::vector<ScriptStep> steps,
                            std::atomic<bool>* cancel = nullptr,
                            int cancel_after_applied = -1)
        : steps_(std::move(steps)), cancel_(cancel), cancel_after_applied_(cancel_after_applied) {}

    void on_started(std::size_t id, std::int64_t position) override {
        positions_[id] = position;
    }

    void on_progress(std::size_t id, std::int64_t position) override {
        positions_[id] = position;
    }

    void on_finished(std::size_t id) override {
        finished_.insert(id);
    }

    [[nodiscard]] std::optional<SplitDecision>
    consider(const std::vector<SplitCandidate>& /*active*/, bool idle_slot) override {
        ++consider_calls_;
        if (!idle_slot || next_ >= steps_.size()) {
            return std::nullopt;
        }
        const ScriptStep& step = steps_[next_];
        if (step.wait_for_finished) {
            if (finished_.count(step.donor) == 0) {
                return std::nullopt;
            }
        } else {
            const auto position = positions_.find(step.donor);
            if (position == positions_.end() || position->second < step.trigger_position) {
                return std::nullopt;
            }
        }
        if (step.return_once) {
            ++next_;
            return SplitDecision{step.donor, step.split_at};
        }
        pending_ = true;
        return SplitDecision{step.donor, step.split_at};
    }

    void on_split_applied() override {
        ++applied_;
        if (pending_) {
            ++next_;
            pending_ = false;
        }
        if (cancel_ != nullptr && cancel_after_applied_ >= 0 && applied_ == cancel_after_applied_) {
            cancel_->store(true, std::memory_order_relaxed);
        }
    }

    [[nodiscard]] int applied() const {
        return applied_;
    }

    [[nodiscard]] int consider_calls() const {
        return consider_calls_;
    }

private:
    std::vector<ScriptStep> steps_;
    std::map<std::size_t, std::int64_t> positions_;
    std::set<std::size_t> finished_;
    std::size_t next_ = 0;
    int applied_ = 0;
    int consider_calls_ = 0;
    bool pending_ = false;
    std::atomic<bool>* cancel_ = nullptr;
    int cancel_after_applied_ = -1;
};

// Keeps splitting the newest active task until the engine's 64-task cap rejects every further
// decision. Split points are computed from the observed position, so the script stays valid as the
// transfer advances.
class RepeatedSplitPolicy final : public SplitPolicy {
public:
    explicit RepeatedSplitPolicy(std::int64_t chunk) : chunk_(chunk) {}

    void on_started(std::size_t /*id*/, std::int64_t /*position*/) override {}

    void on_progress(std::size_t /*id*/, std::int64_t /*position*/) override {}

    void on_finished(std::size_t /*id*/) override {}

    [[nodiscard]] std::optional<SplitDecision> consider(const std::vector<SplitCandidate>& active,
                                                        bool idle_slot) override {
        ++consider_calls_;
        if (!idle_slot) {
            return std::nullopt;
        }
        const SplitCandidate* best = nullptr;
        for (const SplitCandidate& candidate : active) {
            if (candidate.end - candidate.position <= chunk_) {
                continue;
            }
            if (best == nullptr || candidate.id > best->id) {
                best = &candidate;
            }
        }
        if (best == nullptr) {
            return std::nullopt;
        }
        return SplitDecision{best->id, best->position + chunk_};
    }

    void on_split_applied() override {
        ++applied_;
    }

    [[nodiscard]] int applied() const {
        return applied_;
    }

    [[nodiscard]] int consider_calls() const {
        return consider_calls_;
    }

private:
    std::int64_t chunk_ = 0;
    int applied_ = 0;
    int consider_calls_ = 0;
};

// Counts every consider() call with its steady-clock timestamp and records every retry_pending
// interval reported by the engine. Test #7 checks that no consider() call lands inside a reported
// interval; anchoring on the engine's own event removes the race with the server's 503 response.
class CountingPolicy final : public SplitPolicy {
public:
    void on_started(std::size_t /*id*/, std::int64_t /*position*/) override {}

    void on_progress(std::size_t /*id*/, std::int64_t /*position*/) override {}

    void on_finished(std::size_t /*id*/) override {}

    void on_retry_pending(std::size_t /*id*/,
                          std::chrono::steady_clock::time_point retry_at) override {
        pending_windows_.emplace_back(std::chrono::steady_clock::now(), retry_at);
    }

    [[nodiscard]] std::optional<SplitDecision>
    consider(const std::vector<SplitCandidate>& /*active*/, bool /*idle_slot*/) override {
        ++calls_;
        times_.push_back(std::chrono::steady_clock::now());
        return std::nullopt;
    }

    void on_split_applied() override {}

    [[nodiscard]] int calls() const {
        return calls_;
    }

    [[nodiscard]] const std::vector<std::chrono::steady_clock::time_point>& times() const {
        return times_;
    }

    using PendingWindow =
        std::pair<std::chrono::steady_clock::time_point, std::chrono::steady_clock::time_point>;

    [[nodiscard]] const std::vector<PendingWindow>& pending_windows() const {
        return pending_windows_;
    }

private:
    int calls_ = 0;
    std::vector<std::chrono::steady_clock::time_point> times_;
    std::vector<PendingWindow> pending_windows_;
};

// Sets `cancel` from inside the first successful body write. The engine checks the flag at the top
// of the next loop turn (the 50 ms cancellation slice), so the run aborts after a partial write.
// The server paces the body so it cannot finish within that slice; without pacing curl can deliver
// the whole file in one perform and the completed path wins before the flag is observed.
class CancelOnFirstWriteStorage final : public IStorage {
public:
    CancelOnFirstWriteStorage(std::unique_ptr<IStorage> inner, std::atomic<bool>& cancel)
        : inner_(std::move(inner)), cancel_(cancel) {}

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

    StorageResult preallocate(flowget::FileOffset size) override {
        return inner_->preallocate(size);
    }

    StorageResult write_at(flowget::FileOffset offset,
                           const std::byte* data,
                           std::size_t size,
                           std::size_t& written) override {
        const StorageResult result = inner_->write_at(offset, data, size, written);
        if (result.ok() && written > 0) {
            cancel_.store(true, std::memory_order_relaxed);
        }
        return result;
    }

    StorageResult read_at(flowget::FileOffset offset,
                          std::byte* data,
                          std::size_t size,
                          std::size_t& read) override {
        return inner_->read_at(offset, data, size, read);
    }

    StorageResult flush() override {
        return inner_->flush();
    }

    StorageResult size(flowget::FileOffset& out) override {
        return inner_->size(out);
    }

private:
    std::unique_ptr<IStorage> inner_;
    std::atomic<bool>& cancel_;
};

// Tracks the engine's own view of concurrency from the on_started/on_finished lifecycle. Test #11
// cannot use the server's peak_concurrency: a worker whose response was fully sent can still be
// closing its socket when the client (correctly) starts the next range, so the server transiently
// counts one extra connection. The lifecycle pair is the contract the D5 budget actually fixes.
class LifecyclePolicy final : public SplitPolicy {
public:
    void on_started(std::size_t id, std::int64_t /*position*/) override {
        ++starts_;
        if (running_.insert(id).second) {
            max_live_ = std::max(max_live_, static_cast<int>(running_.size()));
        }
    }

    void on_progress(std::size_t /*id*/, std::int64_t /*position*/) override {}

    void on_finished(std::size_t id) override {
        ++finishes_;
        running_.erase(id);
    }

    [[nodiscard]] std::optional<SplitDecision>
    consider(const std::vector<SplitCandidate>& /*active*/, bool /*idle_slot*/) override {
        return std::nullopt;
    }

    void on_split_applied() override {}

    [[nodiscard]] int max_live() const {
        return max_live_;
    }

    [[nodiscard]] int starts() const {
        return starts_;
    }

    [[nodiscard]] int finishes() const {
        return finishes_;
    }

private:
    std::set<std::size_t> running_;
    int max_live_ = 0;
    int starts_ = 0;
    int finishes_ = 0;
};

class SplitEngineTest : public ::testing::Test {
protected:
    DownloadOptions options(const HttpTestServer& server, const std::string& name) {
        DownloadOptions result;
        result.url = server.url("/" + name);
        result.output_path = to_utf8(temp_dir_.path() / name);
        return result;
    }

    flowget::test::TempDir temp_dir_;
};

// Test 1: one donor, one scripted split. The file hash is correct and the recorded writes form the
// complete [0, total) range with no gap or overlap. The donor keeps its original Range request; the
// new task asks for exactly [split_at, end).
TEST_F(SplitEngineTest, ScriptedSplitProducesCorrectFileAndHash) {
    constexpr std::int64_t kTotal = 8 * kMiB;
    constexpr std::int64_t kSplit = 1 * kMiB;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        const auto start = range_start(request);
        if (start.has_value() && *start == 0) {
            response.throttle_bytes_per_second = static_cast<std::size_t>(4 * kMiB);
        }
        return response;
    });

    DownloadOptions download = options(server, "scripted-split.bin");
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
    const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

    ScriptedPolicy policy({ScriptStep{0, kSplit, 256 * 1024, false, false}});
    auto ranges = std::make_shared<RecordingStorage::Ranges>();
    SegmentedSettings settings;
    settings.split_policy = &policy;
    settings.storage_factory = [ranges] {
        return std::make_unique<RecordingStorage>(flowget::make_platform_storage(), ranges);
    };

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    ASSERT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(policy.applied(), 1);
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_EQ(file_hash(download.output_path), hash_of(payload));

    std::sort(ranges->begin(), ranges->end());
    ASSERT_FALSE(ranges->empty());
    EXPECT_EQ(ranges->front().first, 0);
    for (std::size_t index = 1; index < ranges->size(); ++index) {
        EXPECT_EQ((*ranges)[index - 1].second, (*ranges)[index].first)
            << "gap or overlap at write " << index;
    }
    EXPECT_EQ(ranges->back().second, kTotal);

    ASSERT_EQ(server.request_count(), 2U);
    const std::vector<Request> requests = captured.snapshot();
    ASSERT_EQ(requests.size(), 2U);
    bool saw_donor = false;
    bool saw_new_task = false;
    for (const Request& request : requests) {
        const std::string range = range_header(request);
        saw_donor = saw_donor || range == "bytes=0-" + std::to_string(kTotal - 1);
        saw_new_task = saw_new_task || range == "bytes=" + std::to_string(kSplit) + "-" +
                                                    std::to_string(kTotal - 1);
    }
    EXPECT_TRUE(saw_donor);
    EXPECT_TRUE(saw_new_task);
}

// Test 2: the donor writes up to the split point and never past it; the whole download completes
// with exactly two requests, so the truncation verdict did not spend a retry.
TEST_F(SplitEngineTest, SplitTruncatesDonorAndNeverWritesPastLimit) {
    constexpr std::int64_t kTotal = 8 * kMiB;
    // Not a 64 KiB server-piece boundary: the donor's first overflow chunk starts before the split
    // and would be visible in the recorded ranges if truncation regressed.
    constexpr std::int64_t kSplit = 1 * kMiB + 12345;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        const auto start = range_start(request);
        if (start.has_value() && *start == 0) {
            response.throttle_bytes_per_second = static_cast<std::size_t>(4 * kMiB);
        }
        return response;
    });

    DownloadOptions download = options(server, "split-limit.bin");
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
    const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

    ScriptedPolicy policy({ScriptStep{0, kSplit, 256 * 1024, false, false}});
    auto ranges = std::make_shared<RecordingStorage::Ranges>();
    SegmentedSettings settings;
    settings.split_policy = &policy;
    settings.storage_factory = [ranges] {
        return std::make_unique<RecordingStorage>(flowget::make_platform_storage(), ranges);
    };

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_EQ(server.request_count(), 2U);
    EXPECT_EQ(policy.applied(), 1);

    for (const auto& [start, end] : *ranges) {
        if (start < kSplit) {
            EXPECT_LE(end, kSplit)
                << "donor wrote past its limit: [" << start << ", " << end << ")";
        }
    }
}

// Test 3: the split point falls inside a 64 KiB server piece, so on_body has to keep only the
// prefix of the chunk that crosses the limit and discard the tail. The file stays exact.
TEST_F(SplitEngineTest, SplitDuringChunkDiscardsTheTail) {
    constexpr std::int64_t kTotal = 4 * kMiB;
    constexpr std::int64_t kSplit = kMiB + 12345;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    HttpTestServer server([&payload](const Request& request) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        const auto start = range_start(request);
        if (start.has_value() && *start == 0) {
            response.throttle_bytes_per_second = static_cast<std::size_t>(4 * kMiB);
        }
        return response;
    });

    DownloadOptions download = options(server, "split-mid-chunk.bin");
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
    const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

    ScriptedPolicy policy({ScriptStep{0, kSplit, 128 * 1024, false, false}});
    auto ranges = std::make_shared<RecordingStorage::Ranges>();
    SegmentedSettings settings;
    settings.split_policy = &policy;
    settings.storage_factory = [ranges] {
        return std::make_unique<RecordingStorage>(flowget::make_platform_storage(), ranges);
    };

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(read_file(download.output_path), payload);

    bool truncated_exactly_at_split = false;
    for (const auto& [start, end] : *ranges) {
        truncated_exactly_at_split = truncated_exactly_at_split || end == kSplit;
        if (start < kSplit) {
            EXPECT_LE(end, kSplit);
        }
    }
    EXPECT_TRUE(truncated_exactly_at_split);

    std::sort(ranges->begin(), ranges->end());
    ASSERT_FALSE(ranges->empty());
    EXPECT_EQ(ranges->front().first, 0);
    for (std::size_t index = 1; index < ranges->size(); ++index) {
        EXPECT_EQ((*ranges)[index - 1].second, (*ranges)[index].first);
    }
    EXPECT_EQ(ranges->back().second, kTotal);
}

// Test 4: the engine's task cap stops the splitter at kMaxConnections tasks. The policy keeps
// asking for more; only 63 decisions can be applied to the initial task.
TEST_F(SplitEngineTest, RepeatedSplitsAndTheTaskCap) {
    // 16 MiB keeps the un-split tail large enough that a scheduling hiccup cannot finish the
    // download before the 63rd split; the cap assertion below must be deterministic.
    constexpr std::int64_t kTotal = 16 * kMiB;
    constexpr std::int64_t kChunk = 64 * 1024;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        response.throttle_bytes_per_second = static_cast<std::size_t>(8 * kMiB);
        return response;
    });

    DownloadOptions download = options(server, "split-cap.bin");
    download.connections = flowget::kMaxConnections;
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
    const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

    RepeatedSplitPolicy policy(kChunk);
    SegmentedSettings settings;
    settings.split_policy = &policy;

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    ASSERT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(policy.applied(), flowget::kMaxConnections - 1);
    EXPECT_EQ(server.request_count(), static_cast<std::size_t>(flowget::kMaxConnections));
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_EQ(file_hash(download.output_path), hash_of(payload));
}

// Test 5: every structurally invalid decision is ignored and the download still completes with no
// extra task. The last case hands the policy a decision before the donor's headers are complete.
TEST_F(SplitEngineTest, InvalidDecisionsAreIgnored) {
    constexpr std::int64_t kTotal = 2 * kMiB;

    // Invalid donor index, split_at at the current position, split_at at/past the range end.
    const std::vector<ScriptStep> invalid_steps = {
        ScriptStep{9, 512 * 1024, 0, false, false},
        ScriptStep{0, 0, 0, false, false},
        ScriptStep{0, kTotal, 0, false, false},
    };
    for (std::size_t index = 0; index < invalid_steps.size(); ++index) {
        const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
        HttpTestServer server([&payload](const Request&) {
            Response response;
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            response.throttle_bytes_per_second = static_cast<std::size_t>(8 * kMiB);
            return response;
        });
        DownloadOptions download = options(server, "invalid-" + std::to_string(index) + ".bin");
        const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
        const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

        ScriptedPolicy policy({invalid_steps[index]});
        SegmentedSettings settings;
        settings.split_policy = &policy;
        const SegmentedOutcome outcome =
            run_segmented(download, probe, tasks, nullptr, nullptr, settings);

        ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
        EXPECT_EQ(policy.applied(), 0) << "step " << index;
        EXPECT_GE(policy.consider_calls(), 1) << "step " << index;
        EXPECT_EQ(server.request_count(), 1U) << "step " << index;
        EXPECT_EQ(read_file(download.output_path), payload) << "step " << index;
    }

    // A finished donor is not a candidate even if the policy offers it.
    {
        constexpr std::int64_t kFinishedTotal = 4 * kMiB;
        constexpr std::int64_t kFirstLength = 256 * 1024;
        const std::string payload = make_payload(static_cast<std::size_t>(kFinishedTotal));
        HttpTestServer server([&payload](const Request& request) {
            Response response;
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            const auto start = range_start(request);
            if (start.has_value() && *start >= kFirstLength) {
                response.throttle_bytes_per_second = static_cast<std::size_t>(8 * kMiB);
            }
            return response;
        });
        DownloadOptions download = options(server, "invalid-finished.bin");
        const ProbeResult probe = make_probe(download.url, kFinishedTotal, "\"strong\"");
        const std::vector<SegmentTask> tasks = {
            {Segment{0, kFirstLength}, 0},
            {Segment{kFirstLength, kFinishedTotal - kFirstLength}, 0}};

        ScriptedPolicy policy({ScriptStep{0, kFirstLength / 2, 0, true, false}});
        SegmentedSettings settings;
        settings.split_policy = &policy;
        const SegmentedOutcome outcome =
            run_segmented(download, probe, tasks, nullptr, nullptr, settings);

        ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
        EXPECT_EQ(policy.applied(), 0);
        EXPECT_EQ(server.request_count(), 2U);
        EXPECT_EQ(read_file(download.output_path), payload);
    }

    // A decision returned before the donor's headers arrive is rejected once and not retried.
    {
        const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
        HttpTestServer server([&payload](const Request&) {
            std::this_thread::sleep_for(std::chrono::milliseconds{300});
            Response response;
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            return response;
        });
        DownloadOptions download = options(server, "invalid-before-headers.bin");
        const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
        const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

        ScriptedPolicy policy({ScriptStep{0, kMiB, 0, false, true}});
        SegmentedSettings settings;
        settings.split_policy = &policy;
        const SegmentedOutcome outcome =
            run_segmented(download, probe, tasks, nullptr, nullptr, settings);

        ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
        EXPECT_EQ(policy.applied(), 0);
        EXPECT_GE(policy.consider_calls(), 1);
        EXPECT_EQ(server.request_count(), 1U);
        EXPECT_EQ(read_file(download.output_path), payload);
    }
}

// Test 6: with a rate limiter the engine never asks the policy. Splitting would spend connections
// while the total rate is already fixed.
TEST_F(SplitEngineTest, NoSplitWithRateLimiter) {
    constexpr std::int64_t kTotal = 2 * kMiB;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        return response;
    });

    DownloadOptions download = options(server, "no-split-limiter.bin");
    download.rate_limiter = std::make_shared<flowget::RateLimiter>(8 * 1024 * 1024);
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
    const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

    CountingPolicy policy;
    SegmentedSettings settings;
    settings.split_policy = &policy;
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);

    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(policy.calls(), 0);
    EXPECT_EQ(server.request_count(), 1U);
    EXPECT_EQ(read_file(download.output_path), payload);
}

// Test 7: a retry_pending task, and a task that is still waiting to start, both block the decision.
// The retry case uses a 2 s Retry-After window and proves that no consider() call lands inside the
// interval the engine reported as retry_pending.
TEST_F(SplitEngineTest, NoSplitWhileRetryPendingOrTaskWaiting) {
    {
        constexpr std::int64_t kTotal = 2 * kMiB;
        constexpr std::size_t kDrop = 512 * 1024;
        const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
        std::atomic<int> attempts{0};
        HttpTestServer server([&payload, &attempts](const Request&) {
            Response response;
            response.body = payload;
            const int attempt = attempts.fetch_add(1);
            if (attempt == 0) {
                response.status = 200;
                response.honor_range = true;
                response.drop_after_bytes = kDrop;
                return response;
            }
            if (attempt == 1) {
                response.status = 503;
                response.headers["Retry-After"] = "2";
                response.body = "busy";
                return response;
            }
            response.status = 200;
            response.honor_range = true;
            return response;
        });

        DownloadOptions download = options(server, "retry-blocks-split.bin");
        download.retry.base_backoff = std::chrono::milliseconds{1};
        download.retry.backoff_cap = std::chrono::milliseconds{1};
        const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
        const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

        CountingPolicy policy;
        SegmentedSettings settings;
        settings.split_policy = &policy;
        const SegmentedOutcome outcome =
            run_segmented(download, probe, tasks, nullptr, nullptr, settings);

        ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
        EXPECT_EQ(read_file(download.output_path), payload);
        EXPECT_GT(policy.calls(), 0);

        const auto& windows = policy.pending_windows();
        ASSERT_FALSE(windows.empty());
        bool saw_retry_after_window = false;
        for (const auto& window : windows) {
            const auto duration = window.second - window.first;
            if (duration >= std::chrono::seconds{1}) {
                saw_retry_after_window = true;
            }
            for (const auto& observed : policy.times()) {
                EXPECT_FALSE(observed >= window.first && observed < window.second)
                    << "consider() was called while the task was retry_pending";
            }
        }
        // The 503 Retry-After: 2 response must produce a real multi-second pending interval; the
        // dropped first attempt alone (1 ms backoff) would not.
        EXPECT_TRUE(saw_retry_after_window);
    }

    // connections = 1 means two tasks are waiting while the first one runs. The policy offers a
    // valid split of the first donor; the engine must not even ask while the queue is non-empty.
    {
        constexpr std::int64_t kTaskLength = 2 * kMiB;
        constexpr std::int64_t kTotal = 3 * kTaskLength;
        const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
        HttpTestServer server([&payload](const Request&) {
            Response response;
            response.status = 200;
            response.honor_range = true;
            response.body = payload;
            return response;
        });
        DownloadOptions download = options(server, "waiting-blocks-split.bin");
        download.connections = 1;
        const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
        const std::vector<SegmentTask> tasks = {{Segment{0, kTaskLength}, 0},
                                                {Segment{kTaskLength, kTaskLength}, 0},
                                                {Segment{2 * kTaskLength, kTaskLength}, 0}};

        ScriptedPolicy policy({ScriptStep{0, kTaskLength / 2, 0, false, false}});
        SegmentedSettings settings;
        settings.split_policy = &policy;
        const SegmentedOutcome outcome =
            run_segmented(download, probe, tasks, nullptr, nullptr, settings);

        ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
        EXPECT_EQ(policy.applied(), 0);
        EXPECT_EQ(server.request_count(), 3U);
        EXPECT_EQ(server.peak_concurrency(), 1);
        EXPECT_EQ(read_file(download.output_path), payload);
    }
}

// Test 8: the first checkpoint after a split is sorted by offset and covers the whole file. The
// split target is the FIRST of two tasks, so the appended tail (index 2) sits before the second
// task in offset order: append order would not parse. The checkpoint interval is zero so the last
// pre-split checkpoint already recorded the same byte count; only `layout_dirty` can force this
// publication. (Mutations (b) and (d) in step 3 must break this.)
TEST_F(SplitEngineTest, CheckpointAfterSplitIsSortedAndCovers) {
    constexpr std::int64_t kFirstLength = 2 * kMiB;
    constexpr std::int64_t kTotal = 4 * kMiB;
    constexpr std::int64_t kSplit = 1 * kMiB;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        response.throttle_bytes_per_second = static_cast<std::size_t>(4 * kMiB);
        return response;
    });

    DownloadOptions download = options(server, "checkpoint-after-split.bin");
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
    const std::vector<SegmentTask> tasks = {{Segment{0, kFirstLength}, 0},
                                            {Segment{kFirstLength, kTotal - kFirstLength}, 0}};

    std::atomic<bool> cancel{false};
    ScriptedPolicy policy({ScriptStep{0, kSplit, 128 * 1024, false, false}}, &cancel, 1);
    SegmentedSettings settings;
    settings.split_policy = &policy;
    settings.checkpoint_interval = std::chrono::milliseconds{0};
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, &cancel, settings);

    EXPECT_EQ(outcome.summary.http.error, flowget::HttpError::aborted);
    const std::string sidecar = flowget::resume_sidecar_path(download.output_path);
    ASSERT_TRUE(file_exists(sidecar));

    std::string contents;
    std::string error;
    ASSERT_TRUE(
        flowget::detail::read_file_utf8(sidecar, flowget::kMaxResumeStateBytes, contents, error))
        << error;
    const ResumeParseResult parsed = flowget::parse_resume_state(contents);
    ASSERT_TRUE(parsed.ok()) << parsed.error;
    ASSERT_EQ(parsed.state.segments.size(), 3U);
    EXPECT_EQ(parsed.state.segments[0].start, 0);
    EXPECT_EQ(parsed.state.segments[0].end, kSplit);
    EXPECT_EQ(parsed.state.segments[1].start, kSplit);
    EXPECT_EQ(parsed.state.segments[1].end, kFirstLength);
    EXPECT_EQ(parsed.state.segments[2].start, kFirstLength);
    EXPECT_EQ(parsed.state.segments[2].end, kTotal);
    for (const flowget::ResumeSegment& segment : parsed.state.segments) {
        EXPECT_GE(segment.done, 0);
        EXPECT_LE(segment.done, segment.length());
    }
    EXPECT_GT(parsed.state.bytes_done(), 0);
}

// Test 9: the new task keeps index 2 while its offset sits in the middle of the sorted sidecar.
// Its retry must resume from ITS durable offset, not the offset that a wrong (append-order) mapping
// would pick.
TEST_F(SplitEngineTest, DurableDoneMappingSurvivesReorder) {
    constexpr std::int64_t kFirstLength = 2 * kMiB;
    constexpr std::int64_t kSecondLength = 2 * kMiB;
    constexpr std::int64_t kTotal = kFirstLength + kSecondLength;
    constexpr std::int64_t kSplit = 1 * kMiB;
    constexpr std::int64_t kDrop = 64 * 1024;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    CapturedRequests captured;
    std::atomic<bool> dropped{false};
    HttpTestServer server([&payload, &captured, &dropped](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        const auto start = range_start(request);
        if (start.has_value() && *start == 0) {
            // Keep the donor alive long enough for the scripted split to apply.
            response.throttle_bytes_per_second = static_cast<std::size_t>(4 * kMiB);
        }
        if (start.has_value() && *start == kSplit && !dropped.exchange(true)) {
            response.drop_after_bytes = static_cast<std::size_t>(kDrop);
        }
        return response;
    });

    DownloadOptions download = options(server, "durable-reorder.bin");
    download.retry.base_backoff = std::chrono::milliseconds{1};
    download.retry.backoff_cap = std::chrono::milliseconds{1};
    download.retry.retry_after_floor = std::chrono::milliseconds{1};
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
    const std::vector<SegmentTask> tasks = {{Segment{0, kFirstLength}, 0},
                                            {Segment{kFirstLength, kSecondLength}, 0}};

    ScriptedPolicy policy({ScriptStep{0, kSplit, 128 * 1024, false, false}});
    SegmentedSettings settings;
    settings.split_policy = &policy;
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);

    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    ASSERT_TRUE(outcome.fallback_reason.empty()) << outcome.fallback_reason;
    EXPECT_EQ(policy.applied(), 1);
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_EQ(file_hash(download.output_path), hash_of(payload));

    const std::int64_t expected_resume_start = kSplit + kDrop;
    bool saw_correct_resume = false;
    for (const Request& request : captured.snapshot()) {
        if (range_header(request) == "bytes=" + std::to_string(expected_resume_start) + "-" +
                                         std::to_string(kFirstLength - 1)) {
            saw_correct_resume = true;
        }
    }
    EXPECT_TRUE(saw_correct_resume)
        << "retry did not start at the task's own durable offset " << expected_resume_start;
}

// Test 10: cancelling right after a split publishes the new layout; a second run built from that
// sidecar (the kill/resume simulation) finishes the file.
TEST_F(SplitEngineTest, CancelDuringSplitIsSafe) {
    constexpr std::int64_t kTotal = 8 * kMiB;
    constexpr std::int64_t kSplit = 1 * kMiB;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    std::atomic<bool> slow{true};
    HttpTestServer server([&payload, &slow](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        if (slow.load()) {
            response.throttle_bytes_per_second = static_cast<std::size_t>(4 * kMiB);
        }
        return response;
    });

    DownloadOptions download = options(server, "cancel-during-split.bin");
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");
    const std::vector<SegmentTask> tasks = {{Segment{0, kTotal}, 0}};

    std::atomic<bool> cancel{false};
    ScriptedPolicy policy({ScriptStep{0, kSplit, 128 * 1024, false, false}}, &cancel, 1);
    SegmentedSettings settings;
    settings.split_policy = &policy;
    settings.checkpoint_interval = std::chrono::milliseconds{20};
    const SegmentedOutcome cancelled =
        run_segmented(download, probe, tasks, nullptr, &cancel, settings);
    EXPECT_EQ(cancelled.summary.http.error, flowget::HttpError::aborted);

    const std::string sidecar = flowget::resume_sidecar_path(download.output_path);
    ASSERT_TRUE(file_exists(sidecar));
    std::string contents;
    std::string error;
    ASSERT_TRUE(
        flowget::detail::read_file_utf8(sidecar, flowget::kMaxResumeStateBytes, contents, error))
        << error;
    const ResumeParseResult parsed = flowget::parse_resume_state(contents);
    ASSERT_TRUE(parsed.ok()) << parsed.error;
    ASSERT_EQ(parsed.state.segments.size(), 2U);

    std::vector<SegmentTask> resumed_tasks;
    for (const flowget::ResumeSegment& segment : parsed.state.segments) {
        resumed_tasks.push_back(
            SegmentTask{Segment{segment.start, segment.length()}, segment.done});
    }
    slow.store(false);
    const SegmentedOutcome resumed =
        run_segmented(download, probe, resumed_tasks, nullptr, nullptr, SegmentedSettings{});
    ASSERT_TRUE(resumed.summary.ok()) << resumed.summary.message;
    EXPECT_EQ(read_file(download.output_path), payload);
    EXPECT_EQ(file_hash(download.output_path), hash_of(payload));
}

// Test 11: a three-task layout with connections = 2 starts at most two workers. The old
// tasks.size() budget would have started all three at once.
TEST_F(SplitEngineTest, ResumeFromSplitLayoutRespectsConnectionBudget) {
    constexpr std::int64_t kTaskLength = 2 * kMiB;
    constexpr std::int64_t kTotal = 3 * kTaskLength;
    constexpr std::int64_t kPrefix = 256 * 1024;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    HttpTestServer server([&payload](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        response.throttle_bytes_per_second = static_cast<std::size_t>(8 * kMiB);
        return response;
    });

    DownloadOptions download = options(server, "budget-resume.bin");
    download.connections = 2;
    const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");

    {
        std::ofstream file{from_utf8(download.output_path), std::ios::binary | std::ios::trunc};
    }
    std::error_code resized;
    std::filesystem::resize_file(
        from_utf8(download.output_path), static_cast<std::uintmax_t>(kTotal), resized);
    ASSERT_FALSE(resized) << resized.message();
    {
        std::fstream file{from_utf8(download.output_path),
                          std::ios::binary | std::ios::in | std::ios::out};
        file.seekp(0);
        file.write(payload.data(), kPrefix);
    }

    const std::vector<SegmentTask> tasks = {{Segment{0, kTaskLength}, kPrefix},
                                            {Segment{kTaskLength, kTaskLength}, 0},
                                            {Segment{2 * kTaskLength, kTaskLength}, 0}};

    LifecyclePolicy policy;
    SegmentedSettings settings;
    settings.split_policy = &policy;
    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(outcome.summary.connections, 2);
    // The old tasks.size() budget started all three workers before any finished (max_live 3).
    EXPECT_EQ(policy.starts(), 3);
    EXPECT_EQ(policy.finishes(), 3);
    EXPECT_LE(policy.max_live(), 2);
    EXPECT_EQ(server.request_count(), 3U);
    EXPECT_EQ(read_file(download.output_path), payload);
}

// Test 12 (property): 200 random split layouts, handed to the engine in append order, are cancelled
// after the first observed progress. The body is paced so a single event-loop turn cannot complete
// it; every resulting sidecar must parse, be 0-based/contiguous/covering, keep done <= length, and
// a resume built from it must produce the exact file.
TEST_F(SplitEngineTest, RandomSplitsKeepTheSidecarParsable) {
    constexpr std::int64_t kTotal = 1 * kMiB;
    constexpr int kRounds = 200;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotal));
    std::atomic<bool> slow{true};
    HttpTestServer server([&payload, &slow](const Request&) {
        Response response;
        response.status = 200;
        response.honor_range = true;
        response.body = payload;
        if (slow.load()) {
            // The body needs ~1 s; the cancel thread fires long before the second piece.
            response.throttle_bytes_per_second = static_cast<std::size_t>(128 * 1024);
        }
        return response;
    });

    std::mt19937 rng{20261205U};
    const std::string output_name = "random-split.bin";
    for (int round = 0; round < kRounds; ++round) {
        DownloadOptions download = options(server, output_name);
        const ProbeResult probe = make_probe(download.url, kTotal, "\"strong\"");

        // Build a random contiguous partition (the shape a split script produces) and shuffle the
        // vector so the engine sees append order, not offset order.
        std::vector<Segment> segments = {Segment{0, kTotal}};
        const int splits = static_cast<int>(rng() % 8U);
        for (int split = 0; split < splits; ++split) {
            const std::size_t index = static_cast<std::size_t>(rng() % segments.size());
            Segment& candidate = segments[index];
            if (candidate.length < 2) {
                continue;
            }
            const auto span = static_cast<std::uint64_t>(candidate.length - 1);
            const auto offset = static_cast<std::int64_t>(1U + (rng() % span));
            const Segment tail{candidate.offset + offset, candidate.length - offset};
            candidate.length = offset;
            segments.push_back(tail);
        }
        std::shuffle(segments.begin(), segments.end(), rng);

        std::vector<SegmentTask> tasks;
        tasks.reserve(segments.size());
        for (const Segment& segment : segments) {
            tasks.push_back(SegmentTask{segment, 0});
        }

        std::atomic<bool> cancel{false};
        SegmentedSettings settings;
        settings.storage_factory = [&cancel] {
            return std::make_unique<CancelOnFirstWriteStorage>(flowget::make_platform_storage(),
                                                               cancel);
        };
        const SegmentedOutcome cancelled =
            run_segmented(download, probe, tasks, nullptr, &cancel, settings);
        EXPECT_EQ(cancelled.summary.http.error, flowget::HttpError::aborted) << "round " << round;

        const std::string sidecar = flowget::resume_sidecar_path(download.output_path);
        ASSERT_TRUE(file_exists(sidecar)) << "round " << round;
        std::string contents;
        std::string error;
        ASSERT_TRUE(flowget::detail::read_file_utf8(
            sidecar, flowget::kMaxResumeStateBytes, contents, error))
            << error << " round " << round;
        const ResumeParseResult parsed = flowget::parse_resume_state(contents);
        ASSERT_TRUE(parsed.ok()) << parsed.error << " round " << round;
        ASSERT_EQ(parsed.state.segments.size(), segments.size()) << "round " << round;

        std::int64_t expected_start = 0;
        for (const flowget::ResumeSegment& segment : parsed.state.segments) {
            EXPECT_EQ(segment.start, expected_start) << "round " << round;
            EXPECT_GE(segment.done, 0) << "round " << round;
            EXPECT_LE(segment.done, segment.length()) << "round " << round;
            expected_start = segment.end;
        }
        EXPECT_EQ(expected_start, kTotal) << "round " << round;
        EXPECT_GT(parsed.state.bytes_done(), 0) << "round " << round;

        std::vector<SegmentTask> resumed_tasks;
        resumed_tasks.reserve(parsed.state.segments.size());
        for (const flowget::ResumeSegment& segment : parsed.state.segments) {
            resumed_tasks.push_back(
                SegmentTask{Segment{segment.start, segment.length()}, segment.done});
        }
        slow.store(false);
        const SegmentedOutcome resumed =
            run_segmented(download, probe, resumed_tasks, nullptr, nullptr, SegmentedSettings{});
        slow.store(true);
        ASSERT_TRUE(resumed.summary.ok()) << resumed.summary.message << " round " << round;
        ASSERT_EQ(read_file(download.output_path), payload) << "round " << round;
    }
}

} // namespace
