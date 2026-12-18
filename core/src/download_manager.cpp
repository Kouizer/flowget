#include <flowget/db/settings_repository.h>
#include <flowget/download_manager.h>
#include <flowget/downloader.h>
#include <flowget/http_client.h>
#include <flowget/resume_state.h>
#include <flowget/secret_mask.h>

#include "download_util.h"
#include "exception_boundary.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace flowget {
namespace {

db::DbError make_db_error(db::DbErrorCode code, std::string message) {
    return db::DbError{code, 0, std::move(message)};
}

db::DbResult db_error(db::DbErrorCode code, std::string message) {
    return db::DbResult{make_db_error(code, std::move(message))};
}

bool state_is_active(DownloadState state) noexcept {
    return state == DownloadState::queued || state == DownloadState::running ||
           state == DownloadState::paused;
}

std::string normalize_output_path(std::string_view path) {
    std::string normalized{path};
#ifdef _WIN32
    for (char& character : normalized) {
        if (character == '/') {
            character = '\\';
        } else if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
#endif
    return normalized;
}

} // namespace

struct DownloadManager::Impl {
    struct ProgressCounters {
        std::atomic<std::int64_t> bytes_written{0};
        std::atomic<std::int64_t> total_bytes{-1};
    };

    struct SnapshotEntry {
        DownloadJob job;
        std::shared_ptr<ProgressCounters> counters;
    };

    struct CompletionEvent {
        db::JobId id = 0;
        std::uint64_t generation = 0;
        DownloadSummary summary;
    };

    struct WorkerSlot {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::shared_ptr<ProgressCounters> counters;
        std::shared_ptr<RateLimiter> managed_limiter;
        std::uint64_t generation = 0;
    };

    explicit Impl(ManagerOptions input) : options(std::move(input)) {
        if (!options.runner) {
            options.runner = [](const DownloadOptions& download_options,
                                const ProgressCallback& progress,
                                const std::atomic<bool>* cancel) {
                // HttpClient is a sequential single-thread facade; each runner call gets its own
                // instance so workers never share one transport/connection cache.
                HttpClient client;
                Downloader downloader(client);
                return downloader.download(download_options, progress, cancel);
            };
        }
        max_concurrent_ = std::max(1, options.max_concurrent);
        default_connections_ = std::max(1, options.default_connections);
        total_connection_cap_ = std::max(0, options.total_connection_cap);
        global_limiter_ = std::make_shared<RateLimiter>(options.global_rate_bps);
        thread_ = std::thread([this] { run_loop(); });
    }

    ~Impl() {
        if (thread_.joinable()) {
            request_stop();
            thread_.join();
        }
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    std::int64_t now_ms() const {
        if (options.now) {
            return options.now();
        }
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    }

    void run_loop() {
        for (;;) {
            std::function<void()> command;
            CompletionEvent event;
            bool has_event = false;
            bool has_command = false;
            {
                std::unique_lock lock(command_mutex_);
                cv_.wait(lock, [this] {
                    return !completions_.empty() || !commands_.empty() || shutdown_requested_;
                });
                if (!completions_.empty()) {
                    event = std::move(completions_.front());
                    completions_.pop_front();
                    has_event = true;
                } else if (!commands_.empty()) {
                    command = std::move(commands_.front());
                    commands_.pop_front();
                    has_command = true;
                } else if (shutdown_requested_) {
                    break;
                }
            }
            if (has_event) {
                handle_completion(event);
            } else if (has_command) {
                command();
            }
        }
    }

    void wake_loop() {
        cv_.notify_all();
    }

    db::DbResult submit(std::function<db::DbResult()> action) {
        auto promise = std::make_shared<std::promise<db::DbResult>>();
        std::future<db::DbResult> future = promise->get_future();
        {
            const std::lock_guard lock(command_mutex_);
            if (shutdown_requested_ || !running_.load() || !thread_.joinable()) {
                return db_error(db::DbErrorCode::internal, "manager is not running");
            }
            commands_.emplace_back(
                [promise = std::move(promise), action = std::move(action)]() mutable {
                    db::DbResult result;
                    try {
                        result = action();
                    } catch (...) {
                        result = db_error(db::DbErrorCode::internal, "manager command failed");
                    }
                    promise->set_value(std::move(result));
                });
        }
        wake_loop();
        return future.get();
    }

    db::DbResult start() {
        auto promise = std::make_shared<std::promise<db::DbResult>>();
        std::future<db::DbResult> future = promise->get_future();
        {
            const std::lock_guard lock(command_mutex_);
            if (start_requested_ || shutdown_requested_ || !thread_.joinable()) {
                return db_error(db::DbErrorCode::invalid_argument, "manager is already started");
            }
            start_requested_ = true;
            commands_.emplace_back([this, promise = std::move(promise)]() mutable {
                db::DbResult result =
                    db_error(db::DbErrorCode::internal, "manager failed to start");
                try {
                    result = open_and_recover();
                } catch (...) {
                    running_.store(false);
                    settings_.reset();
                    repository_.reset();
                }
                promise->set_value(std::move(result));
            });
        }
        wake_loop();
        return future.get();
    }

    void request_stop() {
        const std::lock_guard stop_lock(stop_mutex_);
        if (!thread_.joinable()) {
            running_.store(false);
            return;
        }
        shutting_down_.store(true);
        auto promise = std::make_shared<std::promise<void>>();
        const std::future<void> future = promise->get_future();
        {
            const std::lock_guard lock(command_mutex_);
            shutdown_requested_ = true;
            commands_.emplace_back([this, promise = std::move(promise)]() mutable {
                try {
                    shutdown_on_manager_thread();
                } catch (...) {
                    repository_.reset();
                    running_.store(false);
                }
                promise->set_value();
            });
        }
        wake_loop();
        future.wait();
        if (thread_.joinable()) {
            thread_.join();
        }
        running_.store(false);
    }

    db::DbResult load_settings() {
        std::optional<std::int64_t> stored_rate;
        db::DbResult rate_read =
            settings_->get_int64(db::settings_keys::kRateGlobalBps, stored_rate);
        if (!rate_read.ok()) {
            return rate_read;
        }
        if (stored_rate.has_value()) {
            if (*stored_rate < 0) {
                return db_error(db::DbErrorCode::corrupt, "stored global rate limit is invalid");
            }
            global_limiter_->set_rate(static_cast<std::uint64_t>(*stored_rate));
        } else {
            global_limiter_->set_rate(options.global_rate_bps);
        }

        std::optional<std::int64_t> stored_concurrency;
        db::DbResult concurrency_read =
            settings_->get_int64(db::settings_keys::kQueueMaxConcurrent, stored_concurrency);
        if (!concurrency_read.ok()) {
            return concurrency_read;
        }
        if (stored_concurrency.has_value()) {
            if (*stored_concurrency < 1 ||
                *stored_concurrency > static_cast<std::int64_t>(std::numeric_limits<int>::max())) {
                return db_error(db::DbErrorCode::corrupt, "stored max_concurrent is invalid");
            }
            max_concurrent_ = static_cast<int>(*stored_concurrency);
        } else {
            max_concurrent_ = std::max(1, options.max_concurrent);
        }
        return db::DbResult{};
    }

    db::DbResult open_and_recover() {
        std::unique_ptr<db::DownloadRepository> repository;
        db::DbResult opened = db::DownloadRepository::open(options.db_path, repository);
        if (!opened.ok()) {
            return opened;
        }
        repository_ = std::move(repository);
        settings_ = std::make_unique<db::SettingsRepository>(repository_->connection());
        db::DbResult loaded = load_settings();
        if (!loaded.ok()) {
            settings_.reset();
            repository_.reset();
            return loaded;
        }
        db::RecoveryReport report;
        db::DbResult recovered = repository_->recover_on_startup(now_ms(), report);
        static_cast<void>(report);
        if (!recovered.ok()) {
            settings_.reset();
            repository_.reset();
            return recovered;
        }
        std::vector<DownloadJob> jobs;
        db::DbResult listed = repository_->list(jobs);
        if (!listed.ok()) {
            settings_.reset();
            repository_.reset();
            return listed;
        }
        {
            const std::lock_guard lock(snapshot_mutex_);
            snapshots_.clear();
            for (const DownloadJob& job : jobs) {
                SnapshotEntry entry;
                entry.job = job;
                entry.counters = std::make_shared<ProgressCounters>();
                snapshots_.emplace(job.id, std::move(entry));
            }
        }
        running_.store(true);
        schedule();
        return db::DbResult{};
    }

    std::thread take_worker(db::JobId id) {
        const auto it = workers_.find(id);
        if (it == workers_.end()) {
            return std::thread{};
        }
        if (it->second.cancel) {
            it->second.cancel->store(true);
        }
        std::thread worker = std::move(it->second.thread);
        workers_.erase(it);
        return worker;
    }

    void cancel_and_join_worker(db::JobId id) {
        std::thread worker = take_worker(id);
        if (worker.joinable()) {
            worker.join();
        }
    }

    void shutdown_on_manager_thread() {
        while (!workers_.empty()) {
            const db::JobId id = workers_.begin()->first;
            cancel_and_join_worker(id);
            const auto job = find_job(id);
            if (job.has_value()) {
                const std::int64_t now = now_ms();
                const db::DbResult updated = write_transition(
                    *job, DownloadState::queued, ErrorCode::ok, std::string{}, now);
                if (!updated.ok()) {
                    update_snapshot_job(
                        id, DownloadState::queued, ErrorCode::ok, std::string{}, now);
                }
            }
        }
        {
            const std::lock_guard lock(command_mutex_);
            completions_.clear();
        }
        settings_.reset();
        repository_.reset();
        running_.store(false);
    }

    std::optional<DownloadJob> find_job(db::JobId id) const {
        const std::lock_guard lock(snapshot_mutex_);
        const auto it = snapshots_.find(id);
        if (it == snapshots_.end()) {
            return std::nullopt;
        }
        return it->second.job;
    }

    void update_snapshot_job(db::JobId id,
                             DownloadState state,
                             ErrorCode code,
                             const std::string& message,
                             std::int64_t updated_at) {
        const std::lock_guard lock(snapshot_mutex_);
        const auto it = snapshots_.find(id);
        if (it == snapshots_.end()) {
            return;
        }
        it->second.job.state = state;
        it->second.job.error_code = code;
        it->second.job.error_message = mask_urls_in_text(message);
        it->second.job.updated_at_ms = updated_at;
    }

    db::DbResult write_transition(const DownloadJob& job,
                                  DownloadState state,
                                  ErrorCode code,
                                  const std::string& message,
                                  std::int64_t updated_at) {
        if (!repository_) {
            return db_error(db::DbErrorCode::internal, "manager is not running");
        }
        JobUpdate change;
        change.id = job.id;
        change.state = state;
        change.error_code = code;
        change.error_message = message;
        change.updated_at_ms = updated_at;
        db::DbResult updated = repository_->update(change);
        if (updated.ok()) {
            update_snapshot_job(job.id, state, code, message, updated_at);
        }
        return updated;
    }

    std::optional<DownloadJob> next_queued_job() const {
        const std::lock_guard lock(snapshot_mutex_);
        const DownloadJob* best = nullptr;
        for (const auto& [id, entry] : snapshots_) {
            static_cast<void>(id);
            if (entry.job.state != DownloadState::queued) {
                continue;
            }
            if (best == nullptr || entry.job.priority > best->priority ||
                (entry.job.priority == best->priority &&
                 (entry.job.created_at_ms < best->created_at_ms ||
                  (entry.job.created_at_ms == best->created_at_ms && entry.job.id < best->id)))) {
                best = &entry.job;
            }
        }
        if (best == nullptr) {
            return std::nullopt;
        }
        return *best;
    }

    void schedule() {
        if (shutting_down_.load()) {
            return;
        }
        while (static_cast<int>(workers_.size()) < max_concurrent_) {
            const std::optional<DownloadJob> next = next_queued_job();
            if (!next.has_value()) {
                break;
            }
            if (!start_job(*next)) {
                break;
            }
        }
    }

    bool start_job(const DownloadJob& job) {
        if (!repository_) {
            return false;
        }
        DownloadOptions download_options;
        if (options.options_provider) {
            download_options = options.options_provider(job);
        } else {
            download_options.url = job.url;
            download_options.output_path = job.output_path;
            download_options.connections = default_connections_;
        }
        download_options.connections = std::max(1, download_options.connections);
        if (total_connection_cap_ > 0) {
            const std::int64_t divisor = static_cast<std::int64_t>(workers_.size()) + 1;
            const std::int64_t allowed = std::max<std::int64_t>(
                1, static_cast<std::int64_t>(total_connection_cap_) / divisor);
            download_options.connections =
                static_cast<int>(std::min<std::int64_t>(download_options.connections, allowed));
        }
        // A provider-supplied limiter is kept as-is (S9e seam); otherwise the job gets a child
        // bucket under the manager's shared global limiter.
        std::shared_ptr<RateLimiter> managed_limiter;
        if (!download_options.rate_limiter) {
            managed_limiter = std::make_shared<RateLimiter>(
                static_cast<std::uint64_t>(job.rate_limit_bps), global_limiter_);
            download_options.rate_limiter = managed_limiter;
        }

        const std::int64_t now = now_ms();
        const db::DbResult updated =
            write_transition(job, DownloadState::running, ErrorCode::ok, std::string{}, now);
        if (!updated.ok()) {
            return false;
        }

        auto counters = std::make_shared<ProgressCounters>();
        {
            const std::lock_guard lock(snapshot_mutex_);
            const auto snapshot_it = snapshots_.find(job.id);
            if (snapshot_it == snapshots_.end()) {
                return false;
            }
            snapshot_it->second.counters = counters;
        }

        const std::uint64_t generation = next_generation_++;
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        auto runner = options.runner;
        const db::JobId id = job.id;
        WorkerSlot& slot = workers_[id];
        slot.cancel = cancel;
        slot.counters = counters;
        slot.managed_limiter = std::move(managed_limiter);
        slot.generation = generation;
        slot.thread = std::thread([this,
                                   id,
                                   generation,
                                   cancel = std::move(cancel),
                                   counters = std::move(counters),
                                   download_options = std::move(download_options),
                                   runner = std::move(runner)]() mutable {
            DownloadSummary summary;
            try {
                const ProgressCallback progress = [counters](const DownloadProgress& state) {
                    counters->bytes_written.store(state.bytes_written, std::memory_order_relaxed);
                    counters->total_bytes.store(state.total_bytes, std::memory_order_relaxed);
                };
                summary = runner(download_options, progress, cancel.get());
            } catch (const std::bad_alloc&) {
                summary = detail::download_failure(true, std::string{});
            } catch (const std::exception& error) {
                std::string detail;
                try {
                    detail = error.what();
                } catch (...) {
                    detail.clear();
                }
                summary = detail::download_failure(false, detail);
            } catch (...) {
                summary = detail::download_failure(false, std::string{});
            }
            {
                const std::lock_guard lock(command_mutex_);
                completions_.push_back(CompletionEvent{id, generation, std::move(summary)});
            }
            cv_.notify_all();
        });
        return true;
    }

    void handle_completion(const CompletionEvent& event) {
        const auto it = workers_.find(event.id);
        if (it == workers_.end() || it->second.generation != event.generation) {
            return;
        }
        std::thread worker = std::move(it->second.thread);
        const std::shared_ptr<ProgressCounters> counters = it->second.counters;
        workers_.erase(it);
        if (worker.joinable()) {
            worker.join();
        }
        if (counters) {
            counters->bytes_written.store(event.summary.bytes_written, std::memory_order_relaxed);
            const std::int64_t content_length = event.summary.http.response.content_length;
            if (content_length >= 0) {
                counters->total_bytes.store(content_length, std::memory_order_relaxed);
            }
        }
        if (!repository_) {
            return;
        }
        const std::int64_t now = now_ms();
        const db::DbResult recorded = repository_->record_result(event.id, event.summary, now);
        if (recorded.ok()) {
            const DownloadJobResult mapped = job_result_from_summary(event.summary);
            update_snapshot_job(
                event.id, mapped.state, mapped.error_code, mapped.error_message, now);
        }
        if (!shutting_down_.load()) {
            schedule();
        }
    }

    db::DbResult do_enqueue(const NewJob& job, db::JobId& out_id) {
        out_id = 0;
        if (!repository_) {
            return db_error(db::DbErrorCode::internal, "manager is not running");
        }
        const std::string normalized = normalize_output_path(job.output_path);
        {
            const std::lock_guard lock(snapshot_mutex_);
            for (const auto& [id, entry] : snapshots_) {
                static_cast<void>(id);
                if (state_is_active(entry.job.state) &&
                    normalize_output_path(entry.job.output_path) == normalized) {
                    return db_error(db::DbErrorCode::invalid_argument,
                                    "output path is already used by an active job");
                }
            }
        }
        const std::int64_t now = now_ms();
        db::JobId id = 0;
        db::DbResult added = repository_->enqueue(now, job, id);
        if (!added.ok()) {
            out_id = 0;
            return added;
        }
        DownloadJob stored;
        stored.id = id;
        stored.url = job.url;
        stored.output_path = job.output_path;
        stored.state = DownloadState::queued;
        stored.priority = job.priority;
        stored.created_at_ms = now;
        stored.updated_at_ms = now;
        stored.error_code = ErrorCode::ok;
        stored.rate_limit_bps = job.rate_limit_bps;
        {
            const std::lock_guard lock(snapshot_mutex_);
            SnapshotEntry entry;
            entry.job = std::move(stored);
            entry.counters = std::make_shared<ProgressCounters>();
            snapshots_.emplace(id, std::move(entry));
        }
        out_id = id;
        schedule();
        return db::DbResult{};
    }

    db::DbResult do_pause(db::JobId id) {
        const auto job = find_job(id);
        if (!job.has_value()) {
            return db_error(db::DbErrorCode::not_found, "job was not found");
        }
        if (job->state == DownloadState::queued) {
            return write_transition(
                *job, DownloadState::paused, ErrorCode::ok, std::string{}, now_ms());
        }
        if (job->state != DownloadState::running) {
            return db_error(db::DbErrorCode::invalid_argument,
                            "job state transition is not allowed");
        }
        cancel_and_join_worker(id);
        return write_transition(
            *job, DownloadState::paused, ErrorCode::ok, std::string{}, now_ms());
    }

    db::DbResult do_resume(db::JobId id) {
        const auto job = find_job(id);
        if (!job.has_value()) {
            return db_error(db::DbErrorCode::not_found, "job was not found");
        }
        if (job->state != DownloadState::paused && job->state != DownloadState::failed) {
            return db_error(db::DbErrorCode::invalid_argument,
                            "job state transition is not allowed");
        }
        db::DbResult updated =
            write_transition(*job, DownloadState::queued, ErrorCode::ok, std::string{}, now_ms());
        if (!updated.ok()) {
            return updated;
        }
        schedule();
        return db::DbResult{};
    }

    static db::DbResult delete_job_files(const std::string& output_path) {
        std::string error;
        if (!detail::remove_file(output_path, error)) {
            return db_error(db::DbErrorCode::io, "could not delete job files: " + error);
        }
        if (!detail::remove_file(resume_sidecar_path(output_path), error)) {
            return db_error(db::DbErrorCode::io, "could not delete job files: " + error);
        }
        return db::DbResult{};
    }

    db::DbResult do_cancel(db::JobId id, bool delete_partial) {
        const auto job = find_job(id);
        if (!job.has_value()) {
            return db_error(db::DbErrorCode::not_found, "job was not found");
        }
        if (job->state == DownloadState::completed || job->state == DownloadState::cancelled) {
            return db_error(db::DbErrorCode::invalid_argument,
                            "job state transition is not allowed");
        }
        if (job->state == DownloadState::running) {
            cancel_and_join_worker(id);
        }
        db::DbResult updated = write_transition(
            *job, DownloadState::cancelled, ErrorCode::cancelled, std::string{}, now_ms());
        if (!updated.ok()) {
            return updated;
        }
        if (delete_partial) {
            return delete_job_files(job->output_path);
        }
        return db::DbResult{};
    }

    db::DbResult do_remove(db::JobId id, bool delete_files) {
        auto job = find_job(id);
        if (!job.has_value()) {
            return db_error(db::DbErrorCode::not_found, "job was not found");
        }
        if (job->state == DownloadState::running) {
            cancel_and_join_worker(id);
            db::DbResult cancelled = write_transition(
                *job, DownloadState::cancelled, ErrorCode::cancelled, std::string{}, now_ms());
            if (!cancelled.ok()) {
                return cancelled;
            }
            job = find_job(id);
            if (!job.has_value()) {
                return db_error(db::DbErrorCode::not_found, "job was not found");
            }
        }
        if (delete_files) {
            db::DbResult deleted = delete_job_files(job->output_path);
            if (!deleted.ok()) {
                return deleted;
            }
        }
        db::DbResult removed = repository_->remove(id);
        if (!removed.ok()) {
            return removed;
        }
        {
            const std::lock_guard lock(snapshot_mutex_);
            snapshots_.erase(id);
        }
        return db::DbResult{};
    }

    db::DbResult do_set_max_concurrent(int value) {
        if (value < 1) {
            return db_error(db::DbErrorCode::invalid_argument, "max_concurrent must be at least 1");
        }
        if (!settings_) {
            return db_error(db::DbErrorCode::internal, "manager is not running");
        }
        db::DbResult saved =
            settings_->set(db::settings_keys::kQueueMaxConcurrent, std::to_string(value));
        if (!saved.ok()) {
            return saved;
        }
        max_concurrent_ = value;
        schedule();
        return db::DbResult{};
    }

    db::DbResult do_set_global_rate(std::uint64_t bytes_per_second) {
        if (bytes_per_second >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return db_error(db::DbErrorCode::invalid_argument, "rate limit is too large");
        }
        if (!settings_) {
            return db_error(db::DbErrorCode::internal, "manager is not running");
        }
        db::DbResult saved =
            settings_->set(db::settings_keys::kRateGlobalBps,
                           std::to_string(static_cast<unsigned long long>(bytes_per_second)));
        if (!saved.ok()) {
            return saved;
        }
        global_limiter_->set_rate(bytes_per_second);
        return db::DbResult{};
    }

    db::DbResult do_set_job_rate(db::JobId id, std::uint64_t bytes_per_second) {
        if (bytes_per_second >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return db_error(db::DbErrorCode::invalid_argument, "rate limit is too large");
        }
        if (!repository_) {
            return db_error(db::DbErrorCode::internal, "manager is not running");
        }
        const std::int64_t now = now_ms();
        db::DbResult updated = repository_->set_rate_limit(id, bytes_per_second, now);
        if (!updated.ok()) {
            return updated;
        }
        {
            const std::lock_guard lock(snapshot_mutex_);
            const auto it = snapshots_.find(id);
            if (it != snapshots_.end()) {
                it->second.job.rate_limit_bps = bytes_per_second;
                it->second.job.updated_at_ms = now;
            }
        }
        const auto worker = workers_.find(id);
        if (worker != workers_.end() && worker->second.managed_limiter) {
            worker->second.managed_limiter->set_rate(bytes_per_second);
        }
        return db::DbResult{};
    }

    std::uint64_t global_rate() const {
        return global_limiter_->rate();
    }

    std::optional<JobSnapshot> snapshot(db::JobId id) const {
        const std::lock_guard lock(snapshot_mutex_);
        const auto it = snapshots_.find(id);
        if (it == snapshots_.end()) {
            return std::nullopt;
        }
        JobSnapshot result;
        result.job = it->second.job;
        result.bytes_written = it->second.counters->bytes_written.load(std::memory_order_relaxed);
        result.total_bytes = it->second.counters->total_bytes.load(std::memory_order_relaxed);
        return result;
    }

    std::vector<JobSnapshot> list_snapshots() const {
        const std::lock_guard lock(snapshot_mutex_);
        std::vector<JobSnapshot> result;
        result.reserve(snapshots_.size());
        for (const auto& [id, entry] : snapshots_) {
            static_cast<void>(id);
            JobSnapshot snapshot;
            snapshot.job = entry.job;
            snapshot.bytes_written = entry.counters->bytes_written.load(std::memory_order_relaxed);
            snapshot.total_bytes = entry.counters->total_bytes.load(std::memory_order_relaxed);
            result.push_back(std::move(snapshot));
        }
        return result;
    }

    ManagerOptions options;
    std::unique_ptr<db::DownloadRepository> repository_;
    std::unique_ptr<db::SettingsRepository> settings_;
    std::shared_ptr<RateLimiter> global_limiter_;

    std::map<db::JobId, SnapshotEntry> snapshots_;
    mutable std::mutex snapshot_mutex_;

    std::map<db::JobId, WorkerSlot> workers_;
    std::uint64_t next_generation_ = 1;
    int max_concurrent_ = 3;
    int default_connections_ = 8;
    int total_connection_cap_ = 0;

    std::mutex command_mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> commands_;
    std::deque<CompletionEvent> completions_;
    bool shutdown_requested_ = false;
    bool start_requested_ = false;
    std::atomic<bool> shutting_down_{false};
    std::atomic<bool> running_{false};

    std::thread thread_;
    std::mutex stop_mutex_;
};

DownloadManager::DownloadManager(ManagerOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

DownloadManager::~DownloadManager() {
    stop();
}

db::DbResult DownloadManager::start() {
    return impl_->start();
}

void DownloadManager::stop() {
    impl_->request_stop();
}

bool DownloadManager::is_running() const noexcept {
    return impl_->running_.load();
}

db::DbResult DownloadManager::enqueue(const NewJob& job, db::JobId& out_id) {
    return impl_->submit([this, job, &out_id] { return impl_->do_enqueue(job, out_id); });
}

db::DbResult DownloadManager::pause(db::JobId id) {
    return impl_->submit([this, id] { return impl_->do_pause(id); });
}

db::DbResult DownloadManager::resume(db::JobId id) {
    return impl_->submit([this, id] { return impl_->do_resume(id); });
}

db::DbResult DownloadManager::cancel(db::JobId id, bool delete_partial) {
    return impl_->submit(
        [this, id, delete_partial] { return impl_->do_cancel(id, delete_partial); });
}

db::DbResult DownloadManager::remove(db::JobId id, bool delete_files) {
    return impl_->submit([this, id, delete_files] { return impl_->do_remove(id, delete_files); });
}

db::DbResult DownloadManager::set_max_concurrent(int max_concurrent) {
    return impl_->submit(
        [this, max_concurrent] { return impl_->do_set_max_concurrent(max_concurrent); });
}

db::DbResult DownloadManager::set_global_rate(std::uint64_t bytes_per_second) {
    return impl_->submit(
        [this, bytes_per_second] { return impl_->do_set_global_rate(bytes_per_second); });
}

db::DbResult DownloadManager::set_job_rate(db::JobId id, std::uint64_t bytes_per_second) {
    return impl_->submit(
        [this, id, bytes_per_second] { return impl_->do_set_job_rate(id, bytes_per_second); });
}

std::uint64_t DownloadManager::global_rate() const {
    return impl_->global_rate();
}

std::optional<JobSnapshot> DownloadManager::snapshot(db::JobId id) const {
    return impl_->snapshot(id);
}

std::vector<JobSnapshot> DownloadManager::list_snapshots() const {
    return impl_->list_snapshots();
}

} // namespace flowget
