// S9f3 Adım 2: 500-job manager simulation with the seeded fake runner, a real SQLite queue file,
// random control operations and invariants 1-6 (no lost jobs, concurrency cap, one completion per
// job, content digest, balanced final states, DB integrity and no leaked threads).

#include <flowget/db/database.h>
#include <flowget/db/download_repository.h>
#include <flowget/download_manager.h>
#include <flowget/sha256.h>

#include "support/fake_runner.h"
#include "support/seeded_rng.h"
#include "support/sim_env.h"
#include "support/temp_dir.h"
#include "support/thread_count.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadJob;
using flowget::DownloadManager;
using flowget::DownloadOptions;
using flowget::DownloadState;
using flowget::JobSnapshot;
using flowget::ManagerOptions;
using flowget::NewJob;
using flowget::ProgressCallback;
using flowget::Sha256;
using flowget::db::Database;
using flowget::db::DbResult;
using flowget::db::JobId;
using flowget::db::Statement;
using flowget::db::StepOutcome;
using flowget::test::FakeInjectionContext;
using flowget::test::FakeRunner;
using flowget::test::FakeRunnerEventKind;
using flowget::test::FakeRunnerLog;
using flowget::test::FakeRunnerOptions;
using flowget::test::InjectionPoint;
using flowget::test::SeededRng;
using flowget::test::TempDir;
using flowget::test::current_process_thread_count;
using flowget::test::fake_content;
using flowget::test::fake_content_digest;
using flowget::test::fake_job_key_from_url;
using flowget::test::make_fake_job;
using flowget::test::path_from_utf8;
using flowget::test::simulation_seed_count;
using flowget::test::utf8_path;

constexpr int kJobCount = 500;
constexpr int kControlSteps = 96;
constexpr int kMaxConcurrentLimit = 64;

std::string read_file_bytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open()) {
        return {};
    }
    return std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

int count_running(const std::vector<JobSnapshot>& snapshots) {
    int running = 0;
    for (const JobSnapshot& snapshot : snapshots) {
        if (snapshot.job.state == DownloadState::running) {
            ++running;
        }
    }
    return running;
}

bool simulation_terminal(DownloadState state) {
    return state == DownloadState::completed || state == DownloadState::failed ||
           state == DownloadState::cancelled;
}

bool all_terminal(const std::vector<JobSnapshot>& snapshots) {
    for (const JobSnapshot& snapshot : snapshots) {
        if (!simulation_terminal(snapshot.job.state)) {
            return false;
        }
    }
    return true;
}

// Counter/condition-variable pacing gate. Workers block in FakeRunnerOptions::before_chunk until
// the control loop grants permits; no sleep or wall-clock pacing is involved. Opening the gate
// (during an operation that joins a worker, and for the final drain) lets workers run freely.
class PaceGate {
public:
    [[nodiscard]] bool chunk_permit(const std::atomic<bool>* cancel) {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [&] {
            return open_ || permits_ > 0 ||
                   (cancel != nullptr && cancel->load(std::memory_order_relaxed));
        });
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return false;
        }
        if (!open_) {
            --permits_;
            ++consumed_;
        }
        ++progress_;
        cv_.notify_all();
        return true;
    }

    // Grants a batch and waits (event-based) for the batch to be consumed or for all runner
    // invocations to end. Leftover permits are withdrawn so the gate closes again.
    void grant_and_wait(int count) {
        std::unique_lock lock(mutex_);
        const std::uint64_t before = consumed_;
        permits_ += count;
        cv_.notify_all();
        cv_.wait(lock, [&] {
            return open_ || consumed_ - before >= static_cast<std::uint64_t>(count) ||
                   active_runs_ == 0;
        });
        if (!open_) {
            permits_ = 0;
        }
    }

    void enter_run() {
        const std::lock_guard lock(mutex_);
        ++active_runs_;
        ++progress_;
        cv_.notify_all();
    }

    void leave_run() {
        const std::lock_guard lock(mutex_);
        --active_runs_;
        ++runs_finished_;
        ++progress_;
        cv_.notify_all();
    }

    [[nodiscard]] int active_runs() {
        const std::lock_guard lock(mutex_);
        return active_runs_;
    }

    bool wait_run_finished_until(std::uint64_t& seen,
                                 std::chrono::steady_clock::time_point deadline) {
        std::unique_lock lock(mutex_);
        const bool finished = cv_.wait_until(
            lock, deadline, [&] { return runs_finished_ != seen; });
        seen = runs_finished_;
        return finished;
    }

    void set_open(bool value) {
        const std::lock_guard lock(mutex_);
        open_ = value;
        cv_.notify_all();
    }

    void wake_waiters() {
        const std::lock_guard lock(mutex_);
        cv_.notify_all();
    }

    void notify_all() {
        const std::lock_guard lock(mutex_);
        ++progress_;
        cv_.notify_all();
    }

    void wait_progress(std::uint64_t& seen, const std::atomic<bool>* stop) {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [&] {
            return progress_ != seen || (stop != nullptr && stop->load(std::memory_order_acquire));
        });
        seen = progress_;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    int permits_ = 0;
    std::uint64_t consumed_ = 0;
    std::uint64_t progress_ = 0;
    int active_runs_ = 0;
    std::uint64_t runs_finished_ = 0;
    bool open_ = false;
};

struct SimulationOutcome {
    int peak_running = 0;
    int completed = 0;
    int failed = 0;
    int cancelled = 0;
    int removed = 0;
    int control_steps = 0;
    std::array<int, 6> applied{};
    std::int64_t enqueue_ms = 0;
    std::int64_t controls_ms = 0;
    std::int64_t cleanup_ms = 0;
    std::int64_t verify_ms = 0;
    std::vector<std::string> violations;
};

std::string join_violations(const std::vector<std::string>& violations) {
    std::string joined;
    for (const std::string& violation : violations) {
        if (!joined.empty()) {
            joined += "; ";
        }
        joined += violation;
    }
    return joined;
}

class SimulationRun {
public:
    SimulationRun(int initial_cap, std::uint64_t seed, const std::filesystem::path& root)
        : cap_(initial_cap),
          seed_(seed),
          rng_(seed),
          run_dir_(root / ("sim-" + std::to_string(initial_cap) + "-" + std::to_string(seed))),
          db_path_(run_dir_ / "queue.db") {
        cap_.store(initial_cap, std::memory_order_relaxed);
    }

    SimulationOutcome execute() {
        create_run_dir();
        threads_before_ = current_process_thread_count();
        log_ = std::make_shared<FakeRunnerLog>();
        if (!start_manager()) {
            return finish_without_manager_checks();
        }
        const auto enqueue_start = std::chrono::steady_clock::now();
        enqueue_jobs();
        outcome_.enqueue_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - enqueue_start)
                                  .count();
        start_monitor();
        if (!unpause_and_release_initial_burst()) {
            early_failed_ = true;
            return teardown();
        }
        const auto controls_start = std::chrono::steady_clock::now();
        random_controls();
        outcome_.controls_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - controls_start)
                                   .count();
        stop_monitor();
        const auto cleanup_start = std::chrono::steady_clock::now();
        cleanup_to_terminal();
        outcome_.cleanup_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - cleanup_start)
                                  .count();
        return teardown();
    }

private:
    void create_run_dir() {
        std::error_code error;
        std::filesystem::create_directories(run_dir_, error);
        if (error) {
            add_violation("cannot create run directory: " + error.message());
        }
    }

    bool start_manager() {
        FakeRunnerOptions runner_options;
        runner_options.seed = seed_;
        runner_options.min_chunks = 1;
        runner_options.max_chunks = 8;
        runner_options.on_injection = [this](const FakeInjectionContext& context) {
            if (context.point == InjectionPoint::before_start) {
                while (!gate_open_.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
            }
        };
        runner_options.before_chunk = [this](std::uint64_t,
                                             int,
                                             const std::atomic<bool>* cancel) {
            return gate_.chunk_permit(cancel);
        };
        FakeRunner runner(std::move(runner_options), log_);

        ManagerOptions options;
        options.db_path = utf8_path(db_path_);
        options.max_concurrent = cap_.load(std::memory_order_relaxed);
        options.schedule_poll_ms = std::chrono::milliseconds{1000};
        options.runner = [this, runner = std::move(runner)](
                             const DownloadOptions& download_options,
                             const ProgressCallback& progress,
                             const std::atomic<bool>* cancel) {
            gate_.enter_run();
            struct ActiveRunGuard {
                PaceGate* gate;
                ~ActiveRunGuard() {
                    gate->leave_run();
                }
            } guard{&gate_};
            return runner(download_options, progress, cancel);
        };
        manager_ = std::make_unique<DownloadManager>(std::move(options));
        const DbResult started = manager_->start();
        if (!started.ok()) {
            add_violation("start failed: " + started.error().message);
            return false;
        }
        const DbResult paused = manager_->set_queue_paused(true);
        if (!paused.ok()) {
            add_violation("set_queue_paused(true) failed: " + paused.error().message);
            return false;
        }
        queue_paused_.store(true, std::memory_order_release);
        return true;
    }

    void enqueue_jobs() {
        added_ids_.reserve(kJobCount);
        for (int index = 0; index < kJobCount; ++index) {
            const std::uint64_t key = static_cast<std::uint64_t>(index + 1);
            const int priority = rng_.range(0, 4);
            const NewJob job = make_fake_job(key, run_dir_, priority);
            JobId id = 0;
            const DbResult result = manager_->enqueue(job, id);
            if (!result.ok()) {
                add_violation("enqueue failed for key " + std::to_string(key) + ": " +
                              result.error().message);
                continue;
            }
            added_ids_.push_back(id);
        }
        if (added_ids_.size() != static_cast<std::size_t>(kJobCount)) {
            add_violation("only " + std::to_string(added_ids_.size()) + " of " +
                          std::to_string(kJobCount) + " jobs were enqueued");
        }
    }

    void start_monitor() {
        monitor_ = std::thread([this] {
            std::uint64_t seen = 0;
            while (!monitor_stop_.load(std::memory_order_acquire)) {
                const std::vector<JobSnapshot> snapshots = manager_->list_snapshots();
                const int running = count_running(snapshots);
                record_peak(running);
                const int cap = cap_.load(std::memory_order_acquire);
                if (running > cap) {
                    add_violation("monitor observed running=" + std::to_string(running) +
                                  " > cap=" + std::to_string(cap));
                }
                gate_.wait_progress(seen, &monitor_stop_);
            }
        });
    }

    void stop_monitor() {
        monitor_stop_.store(true, std::memory_order_release);
        gate_.notify_all();
        if (monitor_.joinable()) {
            monitor_.join();
        }
    }

    bool unpause_and_release_initial_burst() {
        const DbResult unpaused = manager_->set_queue_paused(false);
        if (!unpaused.ok()) {
            add_violation("set_queue_paused(false) failed: " + unpaused.error().message);
            gate_open_.store(true, std::memory_order_release);
            return false;
        }
        queue_paused_.store(false, std::memory_order_release);

        const std::vector<JobSnapshot> snapshots = manager_->list_snapshots();
        const int running = count_running(snapshots);
        record_peak(running);
        const int cap = cap_.load(std::memory_order_acquire);
        if (running > cap) {
            add_violation("initial burst running=" + std::to_string(running) +
                          " > cap=" + std::to_string(cap));
            gate_open_.store(true, std::memory_order_release);
            return false;
        }
        gate_open_.store(true, std::memory_order_release);
        return true;
    }

    void record_peak(int running) {
        int current = peak_.load(std::memory_order_relaxed);
        while (running > current &&
               !peak_.compare_exchange_weak(current, running, std::memory_order_relaxed)) {
        }
    }

    template <typename Predicate>
    JobId pick_target(const std::vector<JobSnapshot>& snapshots, Predicate predicate) {
        std::vector<JobId> candidates;
        for (const JobSnapshot& snapshot : snapshots) {
            if (predicate(snapshot.job.state)) {
                candidates.push_back(snapshot.job.id);
            }
        }
        if (candidates.empty()) {
            return 0;
        }
        return candidates[rng_.index(candidates.size())];
    }

    // Manager operations that cancel and join a running worker would block while its worker waits
    // for a permit. Run them on a helper thread and keep waking the gate waiters so the cancelled
    // worker observes its flag and returns; no permits are granted while the operation is pending.
    template <typename Operation>
    bool run_blocking_operation(Operation&& operation) {
        std::atomic<bool> done{false};
        std::atomic<bool> result{false};
        std::thread helper([&] {
            result.store(operation(), std::memory_order_release);
            done.store(true, std::memory_order_release);
        });
        while (!done.load(std::memory_order_acquire)) {
            gate_.wake_waiters();
            std::this_thread::yield();
        }
        helper.join();
        return result.load(std::memory_order_acquire);
    }

    bool apply_pause(const std::vector<JobSnapshot>& snapshots) {
        const JobId id = pick_target(snapshots, [](DownloadState state) {
            return state == DownloadState::running || state == DownloadState::queued;
        });
        return id != 0 &&
               run_blocking_operation([&] { return manager_->pause(id).ok(); });
    }

    bool apply_resume(const std::vector<JobSnapshot>& snapshots) {
        const JobId id = pick_target(snapshots, [](DownloadState state) {
            return state == DownloadState::paused || state == DownloadState::failed;
        });
        return id != 0 && manager_->resume(id).ok();
    }

    bool apply_cancel(const std::vector<JobSnapshot>& snapshots) {
        const JobId id = pick_target(snapshots, [](DownloadState state) {
            return state != DownloadState::completed && state != DownloadState::cancelled;
        });
        if (id == 0) {
            return false;
        }
        const bool delete_partial = (rng_.next() & 1U) != 0U;
        return run_blocking_operation(
            [&] { return manager_->cancel(id, delete_partial).ok(); });
    }

    bool apply_remove(const std::vector<JobSnapshot>& snapshots) {
        const JobId id = pick_target(snapshots, [](DownloadState) { return true; });
        if (id == 0) {
            return false;
        }
        const bool delete_files = (rng_.next() & 1U) != 0U;
        return run_blocking_operation(
            [&] { return manager_->remove(id, delete_files).ok(); });
    }

    bool apply_set_max(const std::vector<JobSnapshot>& snapshots) {
        const int running = count_running(snapshots);
        const int old_cap = cap_.load(std::memory_order_acquire);
        int new_cap = old_cap;
        if (running == 0 && queue_paused_.load(std::memory_order_acquire)) {
            new_cap = rng_.range(1, kMaxConcurrentLimit);
        } else {
            new_cap = old_cap + rng_.range(0, kMaxConcurrentLimit - old_cap);
        }
        // Publish the new bound before the manager can schedule under it (increases), or while
        // nothing can start (decreases only when the queue is paused and no job is running).
        cap_.store(new_cap, std::memory_order_release);
        const DbResult result = manager_->set_max_concurrent(new_cap);
        if (!result.ok()) {
            cap_.store(old_cap, std::memory_order_release);
            return false;
        }
        return true;
    }

    bool apply_queue_pause() {
        const bool pause = (rng_.next() & 1U) != 0U;
        const DbResult result = manager_->set_queue_paused(pause);
        if (result.ok()) {
            queue_paused_.store(pause, std::memory_order_release);
        }
        return result.ok();
    }

    bool apply_control(int op, const std::vector<JobSnapshot>& snapshots) {
        switch (op) {
        case 0:
            return apply_pause(snapshots);
        case 1:
            return apply_resume(snapshots);
        case 2:
            return apply_cancel(snapshots);
        case 3:
            return apply_remove(snapshots);
        case 4:
            return apply_set_max(snapshots);
        default:
            return apply_queue_pause();
        }
    }

    void sample_snapshots(const std::vector<JobSnapshot>& snapshots) {
        const int running = count_running(snapshots);
        record_peak(running);
        const int cap = cap_.load(std::memory_order_acquire);
        if (running > cap) {
            add_violation("control sample running=" + std::to_string(running) +
                          " > cap=" + std::to_string(cap));
        }
    }

    void random_controls() {
        std::vector<JobSnapshot> snapshots = manager_->list_snapshots();
        sample_snapshots(snapshots);
        for (int step = 0; step < kControlSteps; ++step) {
            if (snapshots.empty() || all_terminal(snapshots)) {
                break;
            }
            const int op = rng_.range(0, 5);
            if (apply_control(op, snapshots)) {
                ++outcome_.applied[static_cast<std::size_t>(op)];
            }
            outcome_.control_steps = step + 1;
            if (step + 1 < kControlSteps) {
                gate_.grant_and_wait(1 + rng_.range(0, 7));
            }
            snapshots = manager_->list_snapshots();
            sample_snapshots(snapshots);
        }
    }

    void cleanup_to_terminal() {
        gate_.set_open(true);
        const DbResult unpaused = manager_->set_queue_paused(false);
        if (!unpaused.ok()) {
            add_violation("cleanup unpause failed: " + unpaused.error().message);
        }
        queue_paused_.store(false, std::memory_order_release);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{120};
        std::uint64_t finished_seen = 0;
        for (;;) {
            const std::vector<JobSnapshot> snapshots = manager_->list_snapshots();
            bool any_nonterminal = false;
            for (const JobSnapshot& snapshot : snapshots) {
                if (snapshot.job.state == DownloadState::paused) {
                    static_cast<void>(manager_->resume(snapshot.job.id));
                }
                if (!simulation_terminal(snapshot.job.state)) {
                    any_nonterminal = true;
                }
            }
            if (!any_nonterminal) {
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                add_violation("watchdog: jobs did not reach terminal states");
                return;
            }
            if (gate_.active_runs() > 0) {
                gate_.wait_run_finished_until(finished_seen, deadline);
            } else {
                // A worker finished and the manager is writing the terminal row or about to
                // schedule the next queued job; no runner event is pending yet.
                std::this_thread::yield();
            }
        }
    }

    SimulationOutcome teardown() {
        stop_monitor();
        gate_.set_open(true);
        if (manager_) {
            manager_->stop();
            manager_.reset();
        }
        outcome_.peak_running = peak_.load(std::memory_order_relaxed);
        const std::size_t threads_after = current_process_thread_count();
        if (threads_after != threads_before_) {
            add_violation("thread count changed: before=" + std::to_string(threads_before_) +
                          " after=" + std::to_string(threads_after));
        }
        if (!early_failed_) {
            const auto verify_start = std::chrono::steady_clock::now();
            verify_database();
            outcome_.verify_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - verify_start)
                                     .count();
        }
        return std::move(outcome_);
    }

    SimulationOutcome finish_without_manager_checks() {
        early_failed_ = true;
        stop_monitor();
        gate_open_.store(true, std::memory_order_release);
        gate_.set_open(true);
        if (manager_) {
            manager_->stop();
            manager_.reset();
        }
        return std::move(outcome_);
    }

    void check_completed_events() {
        std::map<std::uint64_t, int> completed_by_key;
        for (const auto& event : log_->events()) {
            if (event.kind == FakeRunnerEventKind::completed) {
                ++completed_by_key[event.job_key];
            }
        }
        for (const auto& [key, count] : completed_by_key) {
            if (count > 1) {
                add_violation("job key " + std::to_string(key) + " completed " +
                              std::to_string(count) + " times");
            }
            const std::filesystem::path output =
                run_dir_ / ("job-" + std::to_string(key) + ".bin");
            if (std::filesystem::exists(output)) {
                check_content(utf8_path(output), key, true);
            }
        }
    }

    void check_completed_log_events(Database& database) {
        Statement duplicates;
        DbResult prepared = database.prepare(
            "SELECT download_id, COUNT(*) FROM log_events "
            "WHERE download_id IS NOT NULL AND message LIKE 'job completed:%' "
            "GROUP BY download_id HAVING COUNT(*) > 1",
            duplicates);
        if (!prepared.ok()) {
            add_violation("log duplicate query failed: " + prepared.error().message);
            return;
        }
        while (duplicates.step() == StepOutcome::row) {
            add_violation("job " + std::to_string(duplicates.column_int64(0)) +
                          " has " + std::to_string(duplicates.column_int64(1)) +
                          " completed log events");
        }
    }

    void check_content(const std::string& utf8_output,
                       std::uint64_t key,
                       bool file_required) {
        const std::filesystem::path output = path_from_utf8(utf8_output);
        if (!std::filesystem::exists(output)) {
            if (file_required) {
                add_violation("completed job key " + std::to_string(key) + " file is missing");
            }
            return;
        }
        const std::string content = read_file_bytes(output);
        const std::string expected = fake_content(key);
        if (content != expected) {
            add_violation("job key " + std::to_string(key) + " content differs from fake content");
            return;
        }
        const std::string digest = Sha256::hex_digest(content.data(), content.size());
        if (digest != fake_content_digest(key)) {
            add_violation("job key " + std::to_string(key) + " digest mismatch");
        }
    }

    void check_rows_and_content(const std::vector<DownloadJob>& rows) {
        std::map<JobId, const DownloadJob*> by_id;
        for (const DownloadJob& row : rows) {
            by_id[row.id] = &row;
        }
        int completed = 0;
        int failed = 0;
        int cancelled = 0;
        int removed = 0;
        for (const JobId id : added_ids_) {
            const auto found = by_id.find(id);
            if (found == by_id.end()) {
                ++removed;
                continue;
            }
            switch (found->second->state) {
            case DownloadState::completed:
                ++completed;
                check_content(found->second->output_path, id_to_key(found->second->url), true);
                break;
            case DownloadState::failed:
                ++failed;
                break;
            case DownloadState::cancelled:
                ++cancelled;
                break;
            case DownloadState::queued:
            case DownloadState::running:
            case DownloadState::paused:
                add_violation("job " + std::to_string(id) + " ended in state " +
                              flowget::download_state_name(found->second->state));
                break;
            }
        }
        if (rows.size() != added_ids_.size() - static_cast<std::size_t>(removed)) {
            add_violation("database has rows outside the added job ids");
        }
        const int added = static_cast<int>(added_ids_.size());
        if (added != completed + failed + cancelled + removed) {
            add_violation("counts unbalanced: added=" + std::to_string(added) + " completed=" +
                          std::to_string(completed) + " failed=" + std::to_string(failed) +
                          " cancelled=" + std::to_string(cancelled) +
                          " removed=" + std::to_string(removed));
        }
        outcome_.completed = completed;
        outcome_.failed = failed;
        outcome_.cancelled = cancelled;
        outcome_.removed = removed;
    }

    std::uint64_t id_to_key(const std::string& url) {
        const auto key = fake_job_key_from_url(url);
        if (!key.has_value()) {
            add_violation("job URL has no fake key: " + url);
            return 0;
        }
        return *key;
    }

    void verify_database() {
        check_completed_events();
        std::unique_ptr<Database> database;
        const DbResult opened = Database::open(utf8_path(db_path_), database);
        if (!opened.ok()) {
            add_violation("open final database failed: " + opened.error().message);
            return;
        }
        Statement check;
        const DbResult prepared = database->prepare("PRAGMA integrity_check", check);
        if (!prepared.ok() || check.step() != StepOutcome::row ||
            check.column_text(0) != "ok") {
            add_violation("PRAGMA integrity_check did not return ok");
        }
        check_completed_log_events(*database);
        std::vector<DownloadJob> rows;
        const DbResult listed = flowget::db::list_jobs(*database, rows);
        if (!listed.ok()) {
            add_violation("list_jobs failed: " + listed.error().message);
            return;
        }
        check_rows_and_content(rows);
    }

    void add_violation(std::string message) {
        const std::lock_guard lock(violation_mutex_);
        if (outcome_.violations.size() < 20) {
            outcome_.violations.push_back(std::move(message));
        }
    }

    std::atomic<int> cap_{0};
    std::uint64_t seed_ = 0;
    SeededRng rng_;
    std::filesystem::path run_dir_;
    std::filesystem::path db_path_;
    std::shared_ptr<FakeRunnerLog> log_;
    std::unique_ptr<DownloadManager> manager_;
    std::vector<JobId> added_ids_;
    std::atomic<bool> gate_open_{false};
    PaceGate gate_;
    std::atomic<bool> queue_paused_{false};
    std::atomic<int> peak_{0};
    std::atomic<bool> monitor_stop_{false};
    std::thread monitor_;
    std::size_t threads_before_ = 0;
    bool early_failed_ = false;
    std::mutex violation_mutex_;
    SimulationOutcome outcome_;
};

TEST(ManagerSimulationTest, FiveHundredJobsAcrossConcurrencyCapsKeepInvariants) {
    const int seed_count = simulation_seed_count();
    const int caps[] = {1, 4, 16, 64};
    int runs = 0;
    for (int seed_index = 0; seed_index < seed_count; ++seed_index) {
        for (const int cap : caps) {
            TempDir directory;
            const std::uint64_t seed =
                0x9F300000ULL + static_cast<std::uint64_t>(seed_index) * 1000003ULL +
                static_cast<std::uint64_t>(cap) * 7919ULL;
            SimulationRun simulation(cap, seed, directory.path());
            const SimulationOutcome outcome = simulation.execute();
            std::cout << "[S9f3-SIM] seed=" << seed << " cap=" << cap
                      << " peak=" << outcome.peak_running << " completed=" << outcome.completed
                      << " failed=" << outcome.failed << " cancelled=" << outcome.cancelled
                      << " removed=" << outcome.removed
                      << " steps=" << outcome.control_steps
                      << " ms(enqueue=" << outcome.enqueue_ms
                      << ",controls=" << outcome.controls_ms
                      << ",cleanup=" << outcome.cleanup_ms
                      << ",verify=" << outcome.verify_ms << ") applied=[";
            for (std::size_t index = 0; index < outcome.applied.size(); ++index) {
                if (index != 0) {
                    std::cout << ",";
                }
                std::cout << outcome.applied[index];
            }
            std::cout << "]" << std::endl;
            SCOPED_TRACE(testing::Message() << "seed=" << seed << " cap=" << cap);
            EXPECT_TRUE(outcome.violations.empty())
                << join_violations(outcome.violations);
            ++runs;
        }
    }
    EXPECT_EQ(runs, seed_count * 4);
}

} // namespace
