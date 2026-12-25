#ifndef FLOWGET_TEST_FAKE_RUNNER_H
#define FLOWGET_TEST_FAKE_RUNNER_H

#include <flowget/download.h>
#include <flowget/download_job.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "support/temp_dir.h"

namespace flowget::test {

// Seeded fake runner used by the manager simulation and crash-recovery property tests. Every job
// key deterministically maps to content bytes and a digest; the seed alone selects the chunk
// count and outcome. No wall-clock sleep is involved: progress is event/counter driven.
enum class FakeOutcome {
    success,
    transient_error,
    permanent_error,
};

enum class InjectionPoint {
    before_start,
    mid_download,
    after_complete_before_db_update,
    during_db_update,
};

const char* injection_point_name(InjectionPoint point) noexcept;

struct FakeInjectionContext {
    InjectionPoint point = InjectionPoint::before_start;
    std::uint64_t seed = 0;
    std::uint64_t job_key = 0;
    int chunk_index = -1;
    int chunk_count = 0;
    std::int64_t bytes_written = 0;
    std::int64_t total_bytes = 0;
    // Setting this to true makes the fake runner stop at the injection point (mid_download tests).
    std::atomic<bool>* abort = nullptr;
};

enum class FakeRunnerEventKind {
    started,
    chunk,
    completed,
    cancelled,
    failed,
};

struct FakeRunnerEvent {
    FakeRunnerEventKind kind = FakeRunnerEventKind::started;
    std::uint64_t seed = 0;
    std::uint64_t job_key = 0;
    int chunk_index = -1;
    int chunk_count = 0;
    std::int64_t bytes_written = 0;
    std::int64_t total_bytes = 0;
    std::string detail;
};

class FakeRunnerLog {
public:
    void record(FakeRunnerEvent event);
    [[nodiscard]] std::vector<FakeRunnerEvent> events() const;
    [[nodiscard]] std::size_t count(FakeRunnerEventKind kind) const;
    [[nodiscard]] bool wait_for(
        const std::function<bool(const std::vector<FakeRunnerEvent>&)>& predicate,
        std::chrono::milliseconds timeout = std::chrono::milliseconds{10'000}) const;

private:
    mutable std::mutex mutex_;
    mutable std::condition_variable cv_;
    std::vector<FakeRunnerEvent> events_;
};

struct FakeRunnerOptions {
    std::uint64_t seed = 0;
    int min_chunks = 1;
    int max_chunks = 8;
    // Unset derives success/transient/permanent from the seed; set forces the outcome.
    std::optional<FakeOutcome> force_outcome;
    std::function<void(const FakeInjectionContext&)> on_injection;
    // Event/counter-based pacing hook, called before each written chunk on the worker thread.
    // Returning false (or raising the cancel flag) stops the run as cancelled.
    std::function<bool(std::uint64_t job_key, int chunk_index, const std::atomic<bool>* cancel)>
        before_chunk;
};

struct FakeRunnerPlan {
    FakeOutcome outcome = FakeOutcome::success;
    int chunk_count = 1;
    std::int64_t total_bytes = 0;
};

// Deterministic bytes for a job key, and their lowercase SHA-256 hex digest.
[[nodiscard]] std::string fake_content(std::uint64_t job_key);
[[nodiscard]] std::string fake_content_digest(std::uint64_t job_key);

[[nodiscard]] FakeRunnerPlan fake_job_plan(std::uint64_t seed,
                                            std::uint64_t job_key,
                                            const FakeRunnerOptions& options);

// Strips the fake URL marker. Returns nullopt for a non-fake URL.
[[nodiscard]] std::optional<std::uint64_t> fake_job_key_from_url(std::string_view url);

// URL "https://flowget.test/fake/job/<key>", output "<directory>/job-<key>.bin".
[[nodiscard]] NewJob make_fake_job(std::uint64_t job_key,
                                   const std::filesystem::path& directory,
                                   int priority = 0,
                                   std::uint64_t rate_limit_bps = 0);

// Fires an injection callback outside the runner loop (used for manager-level seams such as
// during_db_update). Does nothing when the options carry no callback.
void fire_fake_injection(const FakeRunnerOptions& options, FakeInjectionContext context);

class FakeRunner {
public:
    explicit FakeRunner(FakeRunnerOptions options,
                        std::shared_ptr<FakeRunnerLog> log = nullptr);

    DownloadSummary operator()(const DownloadOptions& options,
                               const ProgressCallback& progress,
                               const std::atomic<bool>* cancel) const;

private:
    FakeRunnerOptions options_;
    std::shared_ptr<FakeRunnerLog> log_;
};

} // namespace flowget::test

#endif /* FLOWGET_TEST_FAKE_RUNNER_H */
