#ifndef FLOWGET_SEGMENTED_DOWNLOAD_H
#define FLOWGET_SEGMENTED_DOWNLOAD_H

#include <flowget/connection_budget.h>
#include <flowget/download.h>
#include <flowget/dynamic_splitter.h>
#include <flowget/probe.h>
#include <flowget/segment_planner.h>
#include <flowget/storage.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace flowget::detail {

// Seam for the S7 dynamic splitting (S7 plan §2.9, S7b deviation D1). The engine owns every
// transfer and calls this only from its own thread (ADR-0001); the policy is a non-owning pointer
// that must outlive run_segmented. Production (S7c) passes a DynamicSplitPolicy adapter around the
// real DynamicSplitter when `DownloadOptions::dynamic_split` is true; the tests script the
// decisions directly on this seam.
//
// A returned decision is advisory: the engine re-validates it (the donor is active, its headers are
// complete, the split point is strictly inside the donor's remaining range) and silently ignores an
// invalid one, so a policy bug can never corrupt the output.
class SplitPolicy {
public:
    SplitPolicy() = default;
    virtual ~SplitPolicy() = default;
    SplitPolicy(const SplitPolicy&) = delete;
    SplitPolicy& operator=(const SplitPolicy&) = delete;
    SplitPolicy(SplitPolicy&&) = delete;
    SplitPolicy& operator=(SplitPolicy&&) = delete;

    // A task started (or restarted after a retry) at the absolute next-write position.
    virtual void on_started(std::size_t id, std::int64_t position) = 0;
    // The absolute next-write position of a running task, once per loop turn.
    virtual void on_progress(std::size_t id, std::int64_t position) = 0;
    // The task's range is complete; it is no longer a donor candidate.
    virtual void on_finished(std::size_t id) = 0;

    // A failed attempt was scheduled for a retry: the task stays retry_pending until `retry_at` and
    // the engine will not call consider() during that interval (S7b D2). Reported after the engine
    // state changes so tests can anchor their assertions on engine state instead of server timing.
    virtual void on_retry_pending(std::size_t /*id*/,
                                  std::chrono::steady_clock::time_point /*retry_at*/) {}

    // `idle_slot` is true when the connection budget allows another worker and nothing is waiting.
    [[nodiscard]] virtual std::optional<SplitDecision>
    consider(const std::vector<SplitCandidate>& active, bool idle_slot) = 0;
    // Called once after the engine applied a decision: the policy may spend its quota/cooldown now.
    virtual void on_split_applied() = 0;
};

// One planned range plus the bytes that are already durable on disk. `done == range.length` means
// the range needs no request at all; otherwise the engine asks for [start + done, end).
struct SegmentTask {
    Segment range;
    std::int64_t done = 0;
};

// Outcome of one multi-handle attempt over a planned set of ranges.
struct SegmentedOutcome {
    DownloadSummary summary;
    // Non-empty means the server cannot be trusted with ranges (it ignored Range, lied about the
    // served range, changed the ETag, or delivered the wrong number of bytes). The caller deletes
    // the partial file and retries once as a single stream. Transport and disk failures leave this
    // empty: they are hard errors and S6 retries them instead of silently restarting.
    std::string fallback_reason;
    // The server answered 200 to an If-Range request: the representation changed and the partial
    // file belongs to the old one. The caller deletes file + sidecar and replans once.
    bool resume_invalidated = false;
};

// Test seam: production always uses make_platform_storage(). Tests wrap the real storage to inject
// flush/write failures without touching a second code path.
using StorageFactory = std::function<std::unique_ptr<IStorage>()>;

struct SegmentedSettings {
    StorageFactory storage_factory;
    // How often a resumed/fresh segmented download publishes a checkpoint. The default is part of
    // the S5 contract (tasks/todo.md decision 9); tests shorten it.
    std::chrono::milliseconds checkpoint_interval{2000};
    // Optional budget shared with the caller (S7's DynamicSplitter will pass its own). When null
    // the engine owns a local budget sized to `options.connections` (S7b D5).
    ConnectionBudget* connection_budget = nullptr;
    // Optional S7 split policy (S7b D1). Downloader (S7c) passes a DynamicSplitPolicy when
    // `DownloadOptions::dynamic_split` is true; the engine-level tests script decisions directly.
    SplitPolicy* split_policy = nullptr;
};

// Downloads `tasks` into `options.output_path`. All transfers run on the calling thread through
// libcurl multi. When the probe carries a resume validator the engine publishes a sidecar
// checkpoint (flush data, then atomically replace `<output>.flowget`); without a validator there is
// nothing a later run could safely resume from, so no checkpoint is written.
//
// The file is truncated only when no task carries progress. A resumed attempt keeps the bytes
// already on disk and requests just the missing suffix of each range.
SegmentedOutcome run_segmented(const DownloadOptions& options,
                               const ProbeResult& probe,
                               const std::vector<SegmentTask>& tasks,
                               const ProgressCallback& on_progress,
                               const std::atomic<bool>* cancel,
                               const SegmentedSettings& settings = {});

} // namespace flowget::detail

#endif /* FLOWGET_SEGMENTED_DOWNLOAD_H */
