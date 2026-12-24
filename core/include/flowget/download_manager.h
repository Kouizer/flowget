#ifndef FLOWGET_DOWNLOAD_MANAGER_H
#define FLOWGET_DOWNLOAD_MANAGER_H

#include <flowget/db/download_repository.h>
#include <flowget/db/settings_repository.h>
#include <flowget/download.h>
#include <flowget/download_job.h>
#include <flowget/rate_limiter.h>
#include <flowget/schedule.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace flowget {

// One job as observed by callers that read the queue without touching SQLite. `bytes_written` and
// `total_bytes` are the in-memory progress of the current attempt (not durable; the sidecar is the
// durable segment state). `total_bytes` is -1 when the server did not announce a length.
struct JobSnapshot {
    DownloadJob job;
    std::int64_t bytes_written = 0;
    std::int64_t total_bytes = -1;
};

// Why new starts are currently blocked (S9f2). Computed on the manager thread from the same
// schedule/pause state `schedule()` uses; a paused queue takes precedence when both apply.
// Maintenance mode (`start_jobs = false`) always reports `none`.
enum class BlockedReason {
    none,
    queue_paused,
    outside_schedule,
};

// S9c test/extension seam around Downloader::download (ADR-0008: one synchronous download per
// worker thread). The default runs Downloader with a fresh HttpClient per call, because an
// HttpClient is a single-thread facade and is not shared between workers.
using DownloadRunner = std::function<DownloadSummary(
    const DownloadOptions&, const ProgressCallback&, const std::atomic<bool>*)>;

// S9e seam: builds the engine options for a job when it starts (including a resume/retry start).
// The manager applies the S9c total-connection budget on top of the returned `connections`.
//
// Speed limiter seam: when the returned DownloadOptions::rate_limiter is null, the manager installs
// a child limiter (job.rate_limit_bps) under its shared global limiter. A provider-supplied limiter
// is used as-is and is NOT parented under the global limiter or retuned by set_job_rate(); an S9e
// provider that supplies its own limiter is responsible for any global limits itself.
using OptionsProvider = std::function<DownloadOptions(const DownloadJob&)>;

// ManagerOptions::now returns Unix milliseconds (UTC), matching the queue schema. An empty
// std::function uses the system clock; tests can inject a deterministic clock.
struct ManagerOptions {
    std::string db_path;
    // S9f1 maintenance mode: when false, start() still opens the database, runs startup recovery
    // and loads snapshots, but no job is ever started and the runner is never invoked. Queue pause
    // and schedule settings are persisted but have no effect on starts in this mode.
    bool start_jobs = true;
    // At least 1. Jobs beyond this many runnable jobs stay queued.
    int max_concurrent = 3;
    // S9f2 one-run cap: when set, it wins over the persisted queue.max_concurrent setting and
    // `max_concurrent` for this manager lifetime, is clamped to 1..64 and is never written to the
    // database. Applied in start() before the first schedule pass.
    std::optional<int> max_concurrent_override;
    // Connection count used by the default OptionsProvider (at least 1).
    int default_connections = 8;
    // 0 means unlimited. When positive, a newly started job gets
    // min(requested, max(1, cap / (running_jobs_before_start + 1))) connections.
    // Running jobs are never rebalanced or reduced: the budget only limits the next start.
    int total_connection_cap = 0;
    // 0 means unlimited. Shared by every job as the parent of its per-job limiter. start() prefers
    // the persisted rate.global_bps setting and uses this value only when the setting is absent.
    std::uint64_t global_rate_bps = 0;
    OptionsProvider options_provider;
    DownloadRunner runner;
    std::function<std::int64_t()> now;
    // Local wall-clock provider for the schedule; empty uses the system local time. Tests inject a
    // fixed/controllable reading.
    std::function<LocalTime()> local_time;
    // How often the manager thread wakes from its wait to re-evaluate the schedule. Must be >= 1.
    std::chrono::milliseconds schedule_poll_ms{1000};
};

// S9c queue manager (ADR-0003 update, ADR-0008).
//
// Threading model:
//   * One manager thread owns the writer connection (DownloadRepository), all state transitions,
//     scheduling and worker cleanup (join). Workers never touch the database.
//   * Every active job runs Downloader::download (via `runner`) on its own worker thread, at most
//     `max_concurrent` at a time. Workers report progress through atomic counters and post their
//     DownloadSummary to the manager through an event queue.
//   * Public mutating methods enqueue a command and wait for it with a std::future, so they are
//     synchronous from the caller's point of view. The command queue mutex and the snapshot mutex
//     are leaf locks: no database call, runner invocation, thread join or logging happens while
//     either is held.
//   * The manager owns one global RateLimiter and hands each job a child limiter as
//     DownloadOptions::rate_limiter. Lock hierarchy: manager locks (command/snapshot) are never
//     held while calling a limiter; the limiter mutex is a leaf. Its own lock order is child ->
//     parent and a parent never locks a child, so no cycle exists.
//   * start() loads persisted settings over the same writer connection (rate.global_bps,
//     queue.max_concurrent, queue.paused, schedule.*, net.*, retry.*, log.*). An absent setting
//     falls back to defaults or ManagerOptions; a corrupt value fails start() with
//     DbErrorCode::corrupt.
//   * The single manager thread also re-evaluates the schedule on its condition-variable wait
//     timeout (schedule_poll_ms); no extra polling thread is created. While an enabled schedule is
//     outside its window, new jobs do not start and running jobs are cancelled, joined and written
//     back as queued (sidecar kept) so they restart automatically when the window opens. Pausing
//     the queue only blocks new starts and never touches running jobs.
//
// States follow DownloadRepository's transition table. A pause or cancel of a running job sets the
// engine cancellation flag and waits for the worker to return before writing `paused`/`cancelled`.
// A pause keeps the `.flowget` sidecar so `resume` starts a normal resumable download again.
// Shutdown (`stop`) cancels workers, waits for them and returns running jobs to `queued`, so the
// next manager continues them from their sidecars.
class DownloadManager {
public:
    explicit DownloadManager(ManagerOptions options);
    ~DownloadManager();

    DownloadManager(const DownloadManager&) = delete;
    DownloadManager& operator=(const DownloadManager&) = delete;
    DownloadManager(DownloadManager&&) = delete;
    DownloadManager& operator=(DownloadManager&&) = delete;

    // Opens the queue database on the manager thread, runs recover_on_startup(), publishes the
    // loaded jobs and starts queued work (unless ManagerOptions::start_jobs is false, the S9f1
    // maintenance mode). Returns the database error synchronously on failure.
    db::DbResult start();
    // Cancels and joins every worker, writes running jobs back as queued, stops the manager thread
    // and closes the database. Idempotent; the destructor calls it. No timeout is applied.
    void stop();

    [[nodiscard]] bool is_running() const noexcept;

    // S9f2: runs on the manager thread (same queue as every other manager command). Reports why
    // queued jobs cannot start right now, or `none` when starts are unblocked (also maintenance
    // mode). Queue pause wins over an inactive schedule window when both hold.
    [[nodiscard]] BlockedReason blocked_reason();

    // Inserts a queued job and schedules it if a slot is free. A non-terminal job with the same
    // output path (normalised path comparison, case-insensitive on Windows) is rejected with
    // invalid_argument. Terminal jobs (completed/failed/cancelled) do not block reuse of a path.
    db::DbResult enqueue(const NewJob& job, db::JobId& out_id);

    // queued -> paused immediately; running -> cancel flag, then paused when the worker returns.
    // paused keeps the output and sidecar. Other states are invalid_argument.
    db::DbResult pause(db::JobId id);

    // paused -> queued or failed -> queued (explicit retry, never automatic). Other states are
    // invalid_argument.
    db::DbResult resume(db::JobId id);

    // queued|paused|failed -> cancelled immediately; running -> cancel flag, then cancelled when
    // the worker returns. With delete_partial, the output file and its sidecar are removed after
    // the transition; a deletion failure is reported as io while the job stays cancelled.
    db::DbResult cancel(db::JobId id, bool delete_partial = false);

    // Removes the row. queued/paused/terminal jobs are removed immediately; a running job is first
    // cancelled and its worker joined. With delete_files the job's own output_path and
    // resume_sidecar_path(output_path) are removed first. If a file cannot be removed, the row is
    // kept and io is returned (no half delete).
    db::DbResult remove(db::JobId id, bool delete_files = false);

    // At least 1. Increasing starts queued jobs immediately; decreasing never interrupts running
    // jobs and simply prevents new starts until the active count drops below the new limit.
    // The value is persisted (queue.max_concurrent) and loaded by the next start().
    db::DbResult set_max_concurrent(int max_concurrent);

    // Runtime-adjustable speed limits. 0 means unlimited. set_global_rate retunes the shared parent
    // limiter immediately (all running jobs see it) and persists rate.global_bps; set_job_rate
    // updates the job row, snapshot and, when the job is running with a manager-created limiter,
    // its child limiter immediately. A rate above INT64_MAX is invalid_argument. A
    // provider-supplied limiter is never retuned.
    db::DbResult set_global_rate(std::uint64_t bytes_per_second);
    db::DbResult set_job_rate(db::JobId id, std::uint64_t bytes_per_second);
    [[nodiscard]] std::uint64_t global_rate() const;

    // Persists queue.paused (load()ed by start()). True stops NEW starts only: running jobs are
    // never interrupted or cancelled by pausing the queue. False starts eligible queued jobs when
    // the schedule window allows it.
    db::DbResult set_queue_paused(bool paused);

    // Validates and persists schedule.enabled/start_min/end_min/days_mask in one batch (loaded by
    // start()). Invalid minutes (< 0 or >= 1440) or mask bits above bit 6 are invalid_argument and
    // change nothing. If the new schedule is enabled and currently outside its window, running jobs
    // are immediately cancelled, joined and returned to queued (sidecars kept); if it allows work
    // now, queued jobs start immediately.
    db::DbResult set_schedule(Schedule schedule);

    // S9e global network/retry defaults. The struct is the complete desired state: present values
    // are validated (invalid_argument and nothing changes on failure) and persisted with absent
    // keys erased in one transaction. The default OptionsProvider uses them for jobs that start
    // afterwards with precedence per-job option > global setting > built-in default; a
    // caller-supplied options_provider is used as-is and unaffected. `network_settings()` returns
    // a thread-safe copy of the in-memory state loaded by start() (all fields nullopt before it).
    db::DbResult set_network_settings(db::NetworkSettings settings);
    [[nodiscard]] db::NetworkSettings network_settings() const;

    // In-memory snapshots in ascending job-id order. `snapshot` returns nullopt for unknown ids.
    [[nodiscard]] std::optional<JobSnapshot> snapshot(db::JobId id) const;
    [[nodiscard]] std::vector<JobSnapshot> list_snapshots() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace flowget

#endif /* FLOWGET_DOWNLOAD_MANAGER_H */
