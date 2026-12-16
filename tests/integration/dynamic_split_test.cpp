// S7c: dynamic-split integration tests on the production path. The engine mechanics were proven
// with scripted decisions in S7b; these tests connect the real DynamicSplitter through the
// production adapter and prove the end-to-end contract: a slow donor is split, the file hash stays
// correct, splitting respects the hard gates (no limiter, connection budget, 64 task cap) and a
// kill/resume from the resulting sidecar still finishes the same file.
//
// Timing: no test here uses an absolute duration threshold. The only timed assertion is the A/B
// median ratio of test #3, which is deliberately generous (0.9) and skipped under sanitizers; the
// pre-registered 30% target belongs to S7d.

#include <flowget/download.h>
#include <flowget/downloader.h>
#include <flowget/dynamic_splitter.h>
#include <flowget/http_client.h>
#include <flowget/probe.h>
#include <flowget/rate_limiter.h>
#include <flowget/resume_state.h>
#include <flowget/segment_planner.h>
#include <flowget/sha256.h>
#include <flowget/storage.h>

#include "dynamic_split_policy.h"
#include "resume_sidecar.h"
#include "segmented_download.h"
#include "support/http_test_server.h"
#include "support/temp_dir.h"
#include "support/timing.h"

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
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::ConnectionBudget;
using flowget::Downloader;
using flowget::DownloadOptions;
using flowget::DownloadProgress;
using flowget::DownloadSummary;
using flowget::HttpClient;
using flowget::HttpError;
using flowget::IStorage;
using flowget::OpenMode;
using flowget::ProbeResult;
using flowget::RangeSupport;
using flowget::RateLimiter;
using flowget::ResumeSegment;
using flowget::ResumeState;
using flowget::Segment;
using flowget::SplitCandidate;
using flowget::SplitDecision;
using flowget::StorageResult;
using flowget::detail::DynamicSplitPolicy;
using flowget::detail::run_segmented;
using flowget::detail::SegmentedOutcome;
using flowget::detail::SegmentedSettings;
using flowget::detail::SegmentTask;
using flowget::detail::SplitPolicy;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;

constexpr std::int64_t kMiB = 1024 * 1024;
constexpr std::int64_t kTotal = 32 * kMiB;
constexpr int kConnections = 4;
// The straggler (the segment whose request starts at offset 0) is ~8x slower than the others. With
// 8 MiB pieces that is 4 s versus 0.5 s, so the warm-up (3 samples at >= 200 ms) finishes well
// before the slow donor does and an idle connection is available at the first idle moment.
constexpr std::int64_t kSlowRate = 2 * kMiB;
constexpr std::int64_t kFastRate = 16 * kMiB;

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

struct ByteRange {
    std::int64_t first = 0;
    std::int64_t last = 0;

    [[nodiscard]] std::int64_t length() const {
        return last - first + 1;
    }
};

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
    const std::string_view specification = value.substr(kPrefix.size());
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

// Data requests are the range requests of the actual download. The probe's `Range: bytes=0-0` is
// excluded; a HEAD carries no Range at all.
std::vector<Request> data_requests(const std::vector<Request>& requests) {
    std::vector<Request> result;
    for (const Request& request : requests) {
        if (requested_range(request).has_value() && !is_probe_request(request)) {
            result.push_back(request);
        }
    }
    return result;
}

std::int64_t requested_bytes(const std::vector<Request>& requests) {
    std::int64_t total = 0;
    for (const Request& request : data_requests(requests)) {
        total += requested_range(request)->length();
    }
    return total;
}

std::set<std::int64_t> initial_offsets(std::int64_t total, int connections) {
    std::set<std::int64_t> offsets;
    for (const Segment& segment : flowget::plan_segments(total, connections)) {
        offsets.insert(segment.offset);
    }
    return offsets;
}

std::vector<SegmentTask> fresh_tasks(std::int64_t total, int connections) {
    std::vector<SegmentTask> tasks;
    for (const Segment& segment : flowget::plan_segments(total, connections)) {
        tasks.push_back(SegmentTask{segment, 0});
    }
    return tasks;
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

// Builds the byte prefix a split sidecar promises and preallocates the file to the full size. The
// engine never trusts the file size alone, but a resumed run must find the durable prefixes there
// or the final hash would be wrong.
void write_partial_output(const std::string& utf8_path,
                          const std::string& payload,
                          std::int64_t total,
                          const std::vector<ResumeSegment>& segments) {
    {
        std::ofstream file{from_utf8(utf8_path), std::ios::binary | std::ios::trunc};
        file.seekp(static_cast<std::streamoff>(total - 1));
        file.put('\0');
    }
    std::fstream file{from_utf8(utf8_path), std::ios::binary | std::ios::in | std::ios::out};
    for (const ResumeSegment& segment : segments) {
        if (segment.done <= 0) {
            continue;
        }
        file.seekp(static_cast<std::streamoff>(segment.start));
        file.write(payload.data() + segment.start, static_cast<std::streamsize>(segment.done));
    }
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

// Records every accepted write so the test can prove that the split layout never overlaps and never
// leaves a gap. Only needed on the engine seam: Downloader has no storage factory, so test #1 runs
// the same scenario once through Downloader (production wiring) and once through run_segmented with
// this recorder (write-range proof).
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

// A loopback fixture whose request at offset 0 is slow and every other range is fast. `honor_range`
// stays true (the probe sees 206 and the download is segmented) unless a test simulates a server
// without range support. `drop_once_at()` makes exactly one data request fail after 256 KiB, which
// exercises the no-validator retry path.
class StragglerFixture {
public:
    explicit StragglerFixture(std::size_t total,
                              std::int64_t slow_rate = kSlowRate,
                              std::int64_t fast_rate = kFastRate,
                              std::string etag = "\"v1\"")
        : payload_(make_payload(total)), slow_rate_(slow_rate), fast_rate_(fast_rate),
          etag_(std::move(etag)),
          server_([this](const Request& request) { return handle(request); }) {}

    [[nodiscard]] HttpTestServer& server() {
        return server_;
    }

    [[nodiscard]] const std::string& payload() const {
        return payload_;
    }

    [[nodiscard]] std::vector<Request> requests() const {
        return captured_.snapshot();
    }

    void set_uniform(bool value) {
        uniform_.store(value, std::memory_order_relaxed);
    }

    void set_honor_range(bool value) {
        honor_range_.store(value, std::memory_order_relaxed);
    }

    void drop_once_at(std::int64_t range_start, std::size_t bytes) {
        drop_start_.store(range_start, std::memory_order_relaxed);
        drop_bytes_.store(bytes, std::memory_order_relaxed);
        drop_available_.store(true, std::memory_order_relaxed);
    }

private:
    Response handle(const Request& request) {
        captured_.add(request);
        Response response;
        response.honor_range = honor_range_.load(std::memory_order_relaxed);
        response.body = payload_;
        if (!etag_.empty()) {
            response.headers["ETag"] = etag_;
        }
        const std::optional<ByteRange> range = requested_range(request);
        const bool slow =
            !uniform_.load(std::memory_order_relaxed) && range.has_value() && range->first == 0;
        response.throttle_bytes_per_second =
            static_cast<std::size_t>(slow ? slow_rate_ : fast_rate_);
        if (request.method != "HEAD" && range.has_value() &&
            range->first == drop_start_.load(std::memory_order_relaxed) &&
            drop_available_.exchange(false, std::memory_order_relaxed)) {
            response.drop_after_bytes = drop_bytes_.load(std::memory_order_relaxed);
        }
        return response;
    }

    std::string payload_;
    std::int64_t slow_rate_ = kSlowRate;
    std::int64_t fast_rate_ = kFastRate;
    std::string etag_;
    CapturedRequests captured_;
    std::atomic<bool> uniform_{false};
    std::atomic<bool> honor_range_{true};
    std::atomic<bool> drop_available_{false};
    std::atomic<std::int64_t> drop_start_{-1};
    std::atomic<std::size_t> drop_bytes_{0};
    HttpTestServer server_;
};

// Wraps the production adapter and measures live workers from the engine's own lifecycle, as S7b
// taught: the server's peak_concurrency() also counts a worker whose response is fully sent but
// whose socket is still closing.
class TrackingPolicy final : public SplitPolicy {
public:
    explicit TrackingPolicy(DynamicSplitPolicy& inner) : inner_(inner) {}

    void on_started(std::size_t id, std::int64_t position) override {
        inner_.on_started(id, position);
        if (running_.insert(id).second) {
            max_live_ = std::max(max_live_, static_cast<int>(running_.size()));
        }
    }

    void on_progress(std::size_t id, std::int64_t position) override {
        inner_.on_progress(id, position);
    }

    void on_finished(std::size_t id) override {
        inner_.on_finished(id);
        running_.erase(id);
    }

    [[nodiscard]] std::optional<SplitDecision> consider(const std::vector<SplitCandidate>& active,
                                                        bool idle_slot) override {
        return inner_.consider(active, idle_slot);
    }

    void on_split_applied() override {
        ++applied_;
        inner_.on_split_applied();
    }

    [[nodiscard]] int max_live() const {
        return max_live_;
    }

    [[nodiscard]] int applied() const {
        return applied_;
    }

private:
    DynamicSplitPolicy& inner_;
    std::set<std::size_t> running_;
    int max_live_ = 0;
    int applied_ = 0;
};

class DynamicSplitTest : public ::testing::Test {
protected:
    DownloadOptions options(const HttpTestServer& server, const std::string& name) {
        DownloadOptions result;
        result.url = server.url("/" + name);
        result.output_path = to_utf8(temp_dir_.path() / name);
        result.connections = kConnections;
        return result;
    }

    flowget::test::TempDir temp_dir_;
    HttpClient client_;
};

// Test 1: a slow donor with an idle connection is split. The hash is correct, the server sees more
// requests than the initial plan, and the new request starts strictly inside the donor's range.
// The split request carries If-Range when a strong validator exists (the new task asks for the same
// representation); the resume path for that case is covered by
// SplitTailWithChangedValidatorInvalidates.
TEST_F(DynamicSplitTest, StragglerIsSplitAndFileIsCorrect) {
    StragglerFixture fixture(static_cast<std::size_t>(kTotal));
    DownloadOptions download = options(fixture.server(), "straggler.bin");

    Downloader downloader{client_};
    const DownloadSummary summary = downloader.download(download);
    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));

    const std::set<std::int64_t> planned = initial_offsets(kTotal, kConnections);
    const std::vector<Request> all = fixture.requests();
    const std::vector<Request> data = data_requests(all);
    ASSERT_GT(data.size(), planned.size()) << "the straggler was never split";

    bool split_started_inside_donor = false;
    bool split_request_has_if_range = false;
    for (const Request& request : data) {
        const ByteRange range = *requested_range(request);
        if (planned.count(range.first) != 0) {
            continue;
        }
        // The slow donor is the first planned piece [0, 8 MiB); every extra request must fall
        // inside its remaining range.
        if (range.first > 0 && range.first < 8 * kMiB) {
            split_started_inside_donor = true;
        }
        const auto if_range = request.headers.find("if-range");
        if (if_range != request.headers.end() && if_range->second == "\"v1\"") {
            split_request_has_if_range = true;
        }
    }
    EXPECT_TRUE(split_started_inside_donor);
    // Finding: the shared If-Range header list means a split-created task sends it too. The
    // resume-invalidation consequence is proven by SplitTailWithChangedValidatorInvalidates.
    EXPECT_TRUE(split_request_has_if_range);

    // Companion run on the engine seam, same scenario, to record every write offset: a split must
    // not create a gap or an overlap. Downloader has no storage-injection seam, so this is the only
    // way to assert the range cover without adding a test hook to the public DownloadOptions.
    {
        StragglerFixture recording_fixture(static_cast<std::size_t>(kTotal));
        DownloadOptions recorder = options(recording_fixture.server(), "straggler-recording.bin");
        const ProbeResult probe = make_probe(recorder.url, kTotal, "\"v1\"");
        const std::vector<SegmentTask> tasks = fresh_tasks(kTotal, kConnections);
        DynamicSplitPolicy policy(kTotal, tasks.size());
        auto ranges = std::make_shared<RecordingStorage::Ranges>();
        SegmentedSettings settings;
        settings.split_policy = &policy;
        settings.storage_factory = [ranges] {
            return std::make_unique<RecordingStorage>(flowget::make_platform_storage(), ranges);
        };

        const SegmentedOutcome outcome =
            run_segmented(recorder, probe, tasks, nullptr, nullptr, settings);
        ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
        ASSERT_EQ(file_hash(recorder.output_path), hash_of(recording_fixture.payload()));
        ASSERT_GT(data_requests(recording_fixture.requests()).size(), planned.size());

        std::sort(ranges->begin(), ranges->end());
        ASSERT_FALSE(ranges->empty());
        EXPECT_EQ(ranges->front().first, 0);
        for (std::size_t index = 1; index < ranges->size(); ++index) {
            EXPECT_EQ((*ranges)[index - 1].second, (*ranges)[index].first)
                << "gap or overlap at write " << index;
        }
        EXPECT_EQ(ranges->back().second, kTotal);
    }
}

// Test 2: the off switch really disables splitting. The fixture is the same real straggler as
// test #1 (slow enough that an enabled policy *would* split it), so the request count staying at
// the plan can only come from `dynamic_split = false`. This is the mutation proof for the option.
TEST_F(DynamicSplitTest, SplitOffMatchesPlannedRequests) {
    StragglerFixture fixture(static_cast<std::size_t>(kTotal));
    DownloadOptions download = options(fixture.server(), "split-off.bin");
    download.dynamic_split = false;

    Downloader downloader{client_};
    const DownloadSummary summary = downloader.download(download);
    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));

    const std::size_t planned = initial_offsets(kTotal, kConnections).size();
    EXPECT_EQ(data_requests(fixture.requests()).size(), planned);
}

// Test 3: the split run finishes the straggler scenario materially faster. Five alternating pairs,
// median ratio < 0.9; a single run is not trusted. Absolute-speed threshold and the 30% target are
// S7d's job; under sanitizers the wall clock is too distorted for this comparison.
TEST_F(DynamicSplitTest, SplitIsFasterThanNoSplitInStragglerScenario) {
    if (flowget::test::kSanitizerBuild) {
        GTEST_SKIP() << "wall-clock A/B is only meaningful at release-like speed; S7d measures it";
    }
    StragglerFixture fixture(static_cast<std::size_t>(kTotal));
    Downloader downloader{client_};

    const auto run = [&](bool dynamic_split, const std::string& name) {
        DownloadOptions download = options(fixture.server(), name);
        download.dynamic_split = dynamic_split;
        const auto start = std::chrono::steady_clock::now();
        const DownloadSummary summary = downloader.download(download);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start);
        EXPECT_TRUE(summary.ok()) << summary.message;
        EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));
        return elapsed.count();
    };

    std::vector<double> ratios;
    ratios.reserve(5);
    for (int pair = 0; pair < 5; ++pair) {
        std::int64_t split_ms = 0;
        std::int64_t plain_ms = 0;
        if (pair % 2 == 0) {
            split_ms = run(true, "timed-on-" + std::to_string(pair) + ".bin");
            plain_ms = run(false, "timed-off-" + std::to_string(pair) + ".bin");
        } else {
            plain_ms = run(false, "timed-off-" + std::to_string(pair) + ".bin");
            split_ms = run(true, "timed-on-" + std::to_string(pair) + ".bin");
        }
        ASSERT_GT(plain_ms, 0);
        ratios.push_back(static_cast<double>(split_ms) / static_cast<double>(plain_ms));
    }

    std::sort(ratios.begin(), ratios.end());
    const double median = ratios[ratios.size() / 2];
    EXPECT_LT(median, 0.9) << "median split/plain ratio " << median;
}

// Test 4: homogeneous speeds never thrash. The warm-up plus min_eta plus the budget keep the
// request count at the plan (at most the plan + 2 to absorb connection jitter).
TEST_F(DynamicSplitTest, HomogeneousServerDoesNotThrash) {
    StragglerFixture fixture(static_cast<std::size_t>(kTotal));
    fixture.set_uniform(true);
    DownloadOptions download = options(fixture.server(), "uniform.bin");

    Downloader downloader{client_};
    const DownloadSummary summary = downloader.download(download);
    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));

    const auto planned = static_cast<std::int64_t>(initial_offsets(kTotal, kConnections).size());
    const auto requests = static_cast<std::int64_t>(data_requests(fixture.requests()).size());
    EXPECT_LE(requests, planned + 2);
}

// Test 5: a rate limiter keeps splitting off: the total rate is fixed, so another worker can only
// spend connections. This is the straggler scenario on purpose: without the limiter gate the slow
// donor has an ETA above min_eta and a free slot appears, so the splitter *would* split. The gate
// is therefore the only reason the request count stays at the plan; removing it fails this test.
TEST_F(DynamicSplitTest, NoSplitWithRateLimiter) {
    StragglerFixture fixture(static_cast<std::size_t>(kTotal));
    DownloadOptions download = options(fixture.server(), "limited.bin");
    download.rate_limiter = std::make_shared<RateLimiter>(64U * 1024U * 1024U);

    Downloader downloader{client_};
    const DownloadSummary summary = downloader.download(download);
    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));

    const std::size_t planned = initial_offsets(kTotal, kConnections).size();
    EXPECT_EQ(data_requests(fixture.requests()).size(), planned);
}

// Test 6: splitting survives a kill/resume cycle. The download is cancelled once a split request is
// on the wire; the sidecar must parse and cover the split layout. Resuming with dynamic splitting
// off (so the request arithmetic stays deterministic) completes the exact file and never
// re-requests a durable prefix: the summed request lengths equal total - resumed_from_bytes.
TEST_F(DynamicSplitTest, SplitThenKillThenResume) {
    StragglerFixture fixture(static_cast<std::size_t>(kTotal));
    DownloadOptions download = options(fixture.server(), "split-resume.bin");
    const std::set<std::int64_t> planned = initial_offsets(kTotal, kConnections);

    std::atomic<bool> cancel{false};
    const auto progress = [&fixture, &planned, &cancel](const DownloadProgress&) {
        if (cancel.load(std::memory_order_relaxed)) {
            return;
        }
        for (const Request& request : data_requests(fixture.requests())) {
            if (planned.count(requested_range(request)->first) == 0) {
                cancel.store(true, std::memory_order_relaxed);
                return;
            }
        }
    };

    Downloader downloader{client_};
    const DownloadSummary cancelled = downloader.download(download, progress, &cancel);
    EXPECT_EQ(cancelled.http.error, HttpError::aborted);
    ASSERT_TRUE(cancel.load());

    const std::string sidecar = flowget::resume_sidecar_path(download.output_path);
    ASSERT_TRUE(file_exists(sidecar));
    const flowget::detail::LoadedSidecar loaded = flowget::detail::load_sidecar(sidecar);
    ASSERT_TRUE(loaded.exists);
    ASSERT_TRUE(loaded.discard_reason.empty()) << loaded.discard_reason;
    EXPECT_GT(loaded.state.segments.size(), planned.size()) << "no split before the cancel";
    EXPECT_GT(loaded.state.bytes_done(), 0);

    // Resume with a homogeneous server so no further split changes the request layout.
    fixture.set_uniform(true);
    download.dynamic_split = false;
    const std::size_t before = fixture.requests().size();
    const DownloadSummary resumed = downloader.download(download);
    ASSERT_TRUE(resumed.ok()) << resumed.message;
    ASSERT_TRUE(resumed.resumed);
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));

    const std::vector<Request> after = fixture.requests();
    const std::vector<Request> resumed_requests(after.begin() + static_cast<std::ptrdiff_t>(before),
                                                after.end());
    EXPECT_EQ(requested_bytes(resumed_requests), kTotal - resumed.resumed_from_bytes)
        << "a durable prefix was requested again";
}

// Test 7: resuming a split layout with connections = 2 never runs more than two workers at once.
// The layout is the exact sidecar shape (five contiguous tasks, some with durable progress), parsed
// back from the serializer before it is handed to the engine. Concurrency is measured from the
// engine lifecycle, not from the server's socket lifetime.
TEST_F(DynamicSplitTest, ResumeFromSplitSidecarKeepsBudget) {
    ResumeState state;
    state.url = "http://example.invalid/split-sidecar.bin";
    state.total_bytes = kTotal;
    state.etag = "\"v1\"";
    state.segments = {ResumeSegment{0, 8 * kMiB, 4 * kMiB},
                      ResumeSegment{8 * kMiB, 16 * kMiB, 2 * kMiB},
                      ResumeSegment{16 * kMiB, 24 * kMiB, 0},
                      ResumeSegment{24 * kMiB, 28 * kMiB, 0},
                      ResumeSegment{28 * kMiB, kTotal, 0}};
    const auto parsed = flowget::parse_resume_state(flowget::serialize_resume_state(state));
    ASSERT_TRUE(parsed.ok()) << parsed.error;
    ASSERT_GT(parsed.state.segments.size(), static_cast<std::size_t>(2));

    StragglerFixture fixture(static_cast<std::size_t>(kTotal));
    fixture.set_uniform(true);
    DownloadOptions download = options(fixture.server(), "split-sidecar-resume.bin");
    download.connections = 2;
    write_partial_output(download.output_path, fixture.payload(), kTotal, parsed.state.segments);

    std::vector<SegmentTask> tasks;
    tasks.reserve(parsed.state.segments.size());
    for (const ResumeSegment& segment : parsed.state.segments) {
        tasks.push_back(SegmentTask{Segment{segment.start, segment.length()}, segment.done});
    }

    const ProbeResult probe = make_probe(download.url, kTotal, "\"v1\"");
    DynamicSplitPolicy adapter(kTotal, tasks.size());
    TrackingPolicy policy(adapter);
    SegmentedSettings settings;
    settings.split_policy = &policy;

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));
    EXPECT_LE(policy.max_live(), 2);
}

// Test 8: a server that ignores Range is never segmented and therefore never split. The probe
// falls back to one stream; no request carries a data range.
TEST_F(DynamicSplitTest, ServerWithoutRangeNeverSplits) {
    StragglerFixture fixture(static_cast<std::size_t>(8 * kMiB), kSlowRate, kFastRate, "");
    fixture.set_honor_range(false);
    fixture.set_uniform(true);
    DownloadOptions download = options(fixture.server(), "no-range.bin");

    Downloader downloader{client_};
    const DownloadSummary summary = downloader.download(download);
    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_TRUE(summary.fallback);
    EXPECT_EQ(summary.fallback_reason, "server ignored Range");
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));
    EXPECT_TRUE(data_requests(fixture.requests()).empty());
}

// Test 9: without a validator there is no safe checkpoint, so a failed attempt restarts its task
// from the range start. Splitting is still allowed and the final file is correct.
TEST_F(DynamicSplitTest, NoValidatorSplitStillCorrect) {
    StragglerFixture fixture(static_cast<std::size_t>(kTotal), kSlowRate, kFastRate, "");
    fixture.drop_once_at(8 * kMiB, 256 * 1024);
    DownloadOptions download = options(fixture.server(), "no-validator.bin");

    Downloader downloader{client_};
    const DownloadSummary summary = downloader.download(download);
    ASSERT_TRUE(summary.ok()) << summary.message;
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));

    const std::size_t planned = initial_offsets(kTotal, kConnections).size();
    EXPECT_GT(data_requests(fixture.requests()).size(), planned);
    EXPECT_FALSE(file_exists(flowget::resume_sidecar_path(download.output_path)));
}

// Test 10: after the server throttled the budget down to two, a split may use a free slot but can
// never raise the target. The budget cannot increase during the run (its cooldown is 30 s), so
// limit() == 2 at the end proves the split path did not call on_throttle. The split must actually
// happen, otherwise the test would prove nothing.
TEST_F(DynamicSplitTest, SplitAfterThrottleDoesNotRaiseBudget) {
    // A 1 MiB/s donor keeps the ETA well above min_eta (2 s) when the first free slot appears.
    // With the default 2 MiB/s rate the ETA margin is only 25%: under ASan or host load the test
    // server's cumulative-deadline pacing can catch up in a burst, the EWMA speed sample spikes and
    // the splitter correctly rejects the split (observed once in the Linux ASan gate).
    StragglerFixture fixture(static_cast<std::size_t>(kTotal), kMiB, kFastRate);
    DownloadOptions download = options(fixture.server(), "throttled-budget.bin");
    const std::vector<SegmentTask> tasks = fresh_tasks(kTotal, kConnections);
    const ProbeResult probe = make_probe(download.url, kTotal, "\"v1\"");

    ConnectionBudget budget{kConnections};
    budget.on_throttle(std::chrono::milliseconds{0}); // the 429/503 signal already landed
    ASSERT_EQ(budget.limit(), 2);

    DynamicSplitPolicy adapter(kTotal, tasks.size());
    TrackingPolicy policy(adapter);
    SegmentedSettings settings;
    settings.split_policy = &policy;
    settings.connection_budget = &budget;

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, settings);
    ASSERT_TRUE(outcome.summary.ok()) << outcome.summary.message;
    EXPECT_EQ(file_hash(download.output_path), hash_of(fixture.payload()));
    EXPECT_EQ(budget.limit(), 2);
    EXPECT_LE(policy.max_live(), 2);
    EXPECT_GE(policy.applied(), 1) << "no split, so the budget gate was not exercised";
}

// Test 11: a split-created tail that has durable progress asks with If-Range. When the server then
// answers 200 (representation changed), the existing resume_invalidated path fires for that task.
TEST_F(DynamicSplitTest, SplitTailWithChangedValidatorInvalidates) {
    constexpr std::int64_t kTotalSmall = 8 * kMiB;
    const std::string payload = make_payload(static_cast<std::size_t>(kTotalSmall));
    CapturedRequests captured;
    HttpTestServer server([&payload, &captured](const Request& request) {
        captured.add(request);
        Response response;
        response.status = 200;
        response.body = payload;
        response.headers["ETag"] = "\"v1\"";
        const std::optional<ByteRange> range = requested_range(request);
        if (range.has_value() && range->first > 4 * kMiB) {
            // The tail task (created by the split) asks If-Range; the representation changed, so a
            // real server answers 200 with the whole new body instead of 206.
            response.honor_range = false;
        } else {
            response.honor_range = true;
            response.throttle_bytes_per_second = static_cast<std::size_t>(kFastRate);
        }
        return response;
    });

    DownloadOptions download = options(server, "split-tail-invalidated.bin");
    download.connections = 2;
    // Layout two tasks: the second one only exists because the first was split. Both have durable
    // progress, so the resume request carries If-Range and expects a 206.
    const std::vector<ResumeSegment> layout = {ResumeSegment{0, 4 * kMiB, 1 * kMiB},
                                               ResumeSegment{4 * kMiB, kTotalSmall, 256 * 1024}};
    write_partial_output(download.output_path, payload, kTotalSmall, layout);

    const std::vector<SegmentTask> tasks = {SegmentTask{Segment{0, 4 * kMiB}, 1 * kMiB},
                                            SegmentTask{Segment{4 * kMiB, 4 * kMiB}, 256 * 1024}};
    const ProbeResult probe = make_probe(download.url, kTotalSmall, "\"v1\"");

    const SegmentedOutcome outcome =
        run_segmented(download, probe, tasks, nullptr, nullptr, SegmentedSettings{});
    EXPECT_TRUE(outcome.resume_invalidated);
    // A 200 on a resumed range is a representation change: the engine aborts the segmented run so
    // the caller can restart it as one stream. The reason is therefore not empty.
    EXPECT_FALSE(outcome.fallback_reason.empty());

    bool tail_had_if_range = false;
    for (const Request& request : captured.snapshot()) {
        const std::optional<ByteRange> range = requested_range(request);
        if (!range.has_value() || range->first <= 4 * kMiB) {
            continue;
        }
        const auto if_range = request.headers.find("if-range");
        tail_had_if_range = if_range != request.headers.end() && if_range->second == "\"v1\"";
    }
    EXPECT_TRUE(tail_had_if_range);
}

} // namespace
