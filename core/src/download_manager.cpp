#include <flowget/db/log_repository.h>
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
#include <ctime>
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

// Local wall-clock reading from the system clock. The thread-safe variants are used because the
// manager thread is the only caller today, but the function stays safe if that ever changes.
LocalTime system_local_time() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &now) != 0) {
        return {};
    }
#else
    if (localtime_r(&now, &local) == nullptr) {
        return {};
    }
#endif
    LocalTime result;
    result.weekday = (local.tm_wday + 6) % 7; // tm_wday: 0 = Sunday -> 0 = Monday
    result.minute_of_day = local.tm_hour * 60 + local.tm_min;
    return result;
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
        std::int64_t started_at_ms = 0;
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
        start_jobs_ = options.start_jobs;
        max_concurrent_ = std::max(1, options.max_concurrent);
        default_connections_ = std::max(1, options.default_connections);
        total_connection_cap_ = std::max(0, options.total_connection_cap);
        schedule_poll_ms_ =
            std::chrono::milliseconds{std::max<std::int64_t>(1, options.schedule_poll_ms.count())};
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

    // S9e event log on the manager thread over the shared writer connection. State changes are
    // already committed in their own repository transaction; a logging failure must not turn a
    // successful transition into an error for the caller, so append errors are intentionally not
    // propagated (the LogRepository itself validates and masks before writing).
    void log_event(std::int64_t ts_ms,
                   db::LogLevel level,
                   std::optional<db::JobId> job_id,
                   std::string_view message) const {
        if (!logs_) {
            return;
        }
        const db::DbResult appended = logs_->append(ts_ms, level, job_id, message);
        static_cast<void>(appended);
    }

    void run_loop() {
        for (;;) {
            std::function<void()> command;
            CompletionEvent event;
            bool has_event = false;
            bool has_command = false;
            bool timed_out = false;
            {
                std::unique_lock lock(command_mutex_);
                const bool woken = cv_.wait_for(lock, schedule_poll_ms_, [this] {
                    return !completions_.empty() || !commands_.empty() || shutdown_requested_;
                });
                timed_out = !woken;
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
            } else if (timed_out) {
                schedule();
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
                    logs_.reset();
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
                    logs_.reset();
                    settings_.reset();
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
        }
        if (options.max_concurrent_override.has_value()) {
            max_concurrent_ = std::clamp(*options.max_concurrent_override, 1, 64);
        } else if (stored_concurrency.has_value()) {
            max_concurrent_ = static_cast<int>(*stored_concurrency);
        } else {
            max_concurrent_ = std::max(1, options.max_concurrent);
        }

        std::optional<bool> stored_paused;
        db::DbResult paused_read =
            settings_->get_bool(db::settings_keys::kQueuePaused, stored_paused);
        if (!paused_read.ok()) {
            return paused_read;
        }
        queue_paused_ = stored_paused.value_or(false);

        std::optional<bool> stored_enabled;
        db::DbResult enabled_read =
            settings_->get_bool(db::settings_keys::kScheduleEnabled, stored_enabled);
        if (!enabled_read.ok()) {
            return enabled_read;
        }
        std::optional<std::int64_t> stored_start;
        db::DbResult start_read =
            settings_->get_int64(db::settings_keys::kScheduleStartMin, stored_start);
        if (!start_read.ok()) {
            return start_read;
        }
        std::optional<std::int64_t> stored_end;
        db::DbResult end_read =
            settings_->get_int64(db::settings_keys::kScheduleEndMin, stored_end);
        if (!end_read.ok()) {
            return end_read;
        }
        std::optional<std::int64_t> stored_mask;
        db::DbResult mask_read =
            settings_->get_int64(db::settings_keys::kScheduleDaysMask, stored_mask);
        if (!mask_read.ok()) {
            return mask_read;
        }
        const std::int64_t start_value = stored_start.value_or(0);
        const std::int64_t end_value = stored_end.value_or(0);
        const std::int64_t mask_value = stored_mask.value_or(0x7F);
        if (start_value < 0 || start_value > 1439 || end_value < 0 || end_value > 1439 ||
            mask_value < 0 || mask_value > 0x7F) {
            return db_error(db::DbErrorCode::corrupt, "stored schedule is invalid");
        }
        Schedule loaded_schedule;
        loaded_schedule.enabled = stored_enabled.value_or(false);
        loaded_schedule.start_min = static_cast<int>(start_value);
        loaded_schedule.end_min = static_cast<int>(end_value);
        loaded_schedule.days_mask = static_cast<std::uint8_t>(mask_value);
        if (!loaded_schedule.valid()) {
            return db_error(db::DbErrorCode::corrupt, "stored schedule is invalid");
        }
        schedule_ = loaded_schedule;

        // S9e: validate and load the global network/retry and log settings here so a corrupt
        // stored value rejects start() instead of silently falling back. The log knobs are
        // consumed by LogRepository in Adım 5; the network settings feed the default provider.
        db::NetworkSettings loaded_network;
        db::DbResult network_read = settings_->get_network_settings(loaded_network);
        if (!network_read.ok()) {
            return network_read;
        }
        db::LogSettings loaded_log;
        db::DbResult log_read = settings_->get_log_settings(loaded_log);
        if (!log_read.ok()) {
            return log_read;
        }
        {
            const std::lock_guard lock(snapshot_mutex_);
            network_settings_ = std::move(loaded_network);
            log_settings_ = loaded_log;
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
            logs_.reset();
            settings_.reset();
            repository_.reset();
            return loaded;
        }
        std::unique_ptr<db::LogRepository> logs;
        db::DbResult logs_created =
            db::LogRepository::create(repository_->connection(), log_settings_, logs);
        if (!logs_created.ok()) {
            settings_.reset();
            repository_.reset();
            return logs_created;
        }
        logs_ = std::move(logs);
        db::RecoveryReport report;
        db::DbResult recovered = repository_->recover_on_startup(now_ms(), report);
        if (!recovered.ok()) {
            logs_.reset();
            settings_.reset();
            repository_.reset();
            return recovered;
        }
        std::vector<DownloadJob> jobs;
        db::DbResult listed = repository_->list(jobs);
        if (!listed.ok()) {
            logs_.reset();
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
        log_event(now_ms(),
                  db::LogLevel::info,
                  std::nullopt,
                  "recovery requeued " + std::to_string(report.requeued.size()) + " job(s)");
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
        logs_.reset();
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

    LocalTime current_local_time() const {
        if (options.local_time) {
            return options.local_time();
        }
        return system_local_time();
    }

    bool schedule_outside_window() const {
        return schedule_.enabled && !schedule_.is_active(current_local_time());
    }

    BlockedReason blocked_reason_on_thread() const {
        if (!start_jobs_) {
            return BlockedReason::none;
        }
        if (queue_paused_) {
            return BlockedReason::queue_paused;
        }
        if (schedule_outside_window()) {
            return BlockedReason::outside_schedule;
        }
        return BlockedReason::none;
    }

    void preempt_running_for_schedule() {
        if (workers_.empty()) {
            return;
        }
        std::vector<db::JobId> ids;
        ids.reserve(workers_.size());
        for (const auto& [id, slot] : workers_) {
            static_cast<void>(slot);
            ids.push_back(id);
        }
        for (const db::JobId id : ids) {
            cancel_and_join_worker(id);
            const auto job = find_job(id);
            if (!job.has_value()) {
                continue;
            }
            const std::int64_t now = now_ms();
            const db::DbResult updated =
                write_transition(*job, DownloadState::queued, ErrorCode::ok, std::string{}, now);
            if (!updated.ok()) {
                update_snapshot_job(id, DownloadState::queued, ErrorCode::ok, std::string{}, now);
            }
        }
    }

    void schedule() {
        if (shutting_down_.load()) {
            return;
        }
        // S9f1 maintenance mode: queue pause and schedule settings are persisted but no start is
        // ever attempted and the runner is never invoked.
        if (!start_jobs_) {
            return;
        }
        const bool schedule_inactive = schedule_outside_window();
        if (schedule_inactive) {
            preempt_running_for_schedule();
            return;
        }
        if (queue_paused_) {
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

    // S9e default OptionsProvider (used only when no caller options_provider is set). Reads the
    // per-job options on the manager thread over the shared writer connection and applies
    // per-job > global > built-in precedence. A failed per-job read leaves the job queued (it is
    // not started this pass) rather than running with silently wrong options.
    bool build_default_options(const DownloadJob& job, DownloadOptions& out) {
        JobOptions job_options;
        const db::DbResult loaded = repository_->load_job_options(job.id, job_options);
        if (!loaded.ok()) {
            return false;
        }
        db::NetworkSettings global;
        {
            const std::lock_guard lock(snapshot_mutex_);
            global = network_settings_;
        }
        DownloadOptions result;
        result.url = job.url;
        result.output_path = job.output_path;
        if (!job_options.user_agent.empty()) {
            result.user_agent = job_options.user_agent;
        } else if (global.user_agent.has_value() && !global.user_agent->empty()) {
            result.user_agent = *global.user_agent;
        }
        // Job proxy: nullopt = no per-job choice (fall through), "" = explicitly disabled, other
        // = the proxy URL. The global proxy keeps the same three states.
        result.proxy = job_options.proxy.has_value() ? job_options.proxy : global.proxy;
        if (job_options.connections != 0) {
            result.connections = job_options.connections;
        } else if (global.connections.has_value()) {
            result.connections = *global.connections;
        } else {
            result.connections = default_connections_;
        }
        for (const auto& [name, value] : job_options.headers) {
            result.headers.emplace(name, value);
        }
        result.expected_sha256 = job_options.expected_sha256;
        result.retry.max_consecutive_no_progress_attempts =
            global.max_no_progress_attempts.value_or(
                result.retry.max_consecutive_no_progress_attempts);
        result.retry.base_backoff = std::chrono::milliseconds{
            global.base_backoff_ms.value_or(static_cast<int>(result.retry.base_backoff.count()))};
        result.retry.backoff_cap = std::chrono::milliseconds{
            global.backoff_cap_ms.value_or(static_cast<int>(result.retry.backoff_cap.count()))};
        result.retry.stall_timeout = std::chrono::milliseconds{
            global.stall_timeout_ms.value_or(static_cast<int>(result.retry.stall_timeout.count()))};
        out = std::move(result);
        return true;
    }

    bool start_job(const DownloadJob& job) {
        if (!repository_) {
            return false;
        }
        DownloadOptions download_options;
        if (options.options_provider) {
            download_options = options.options_provider(job);
        } else if (!build_default_options(job, download_options)) {
            return false;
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
        log_event(now, db::LogLevel::info, job.id, "job started");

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
        slot.started_at_ms = now;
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
        const std::int64_t started_at_ms = it->second.started_at_ms;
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
            switch (mapped.state) {
            case DownloadState::completed: {
                const std::int64_t bytes = std::max<std::int64_t>(0, event.summary.bytes_written);
                const std::int64_t duration_ms = std::max<std::int64_t>(0, now - started_at_ms);
                log_event(now,
                          db::LogLevel::info,
                          event.id,
                          "job completed: bytes=" + std::to_string(bytes) +
                              " duration_ms=" + std::to_string(duration_ms));
                break;
            }
            case DownloadState::failed: {
                std::string message =
                    "job failed: code=" + std::string(error_code_name(mapped.error_code));
                if (!mapped.error_message.empty()) {
                    message += " message=" + mapped.error_message;
                }
                log_event(now, db::LogLevel::error, event.id, message);
                break;
            }
            case DownloadState::cancelled:
                log_event(now, db::LogLevel::info, event.id, "job cancelled");
                break;
            case DownloadState::queued:
            case DownloadState::running:
            case DownloadState::paused:
                break;
            }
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
        log_event(now, db::LogLevel::info, id, "job enqueued");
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
            const std::int64_t now = now_ms();
            db::DbResult updated =
                write_transition(*job, DownloadState::paused, ErrorCode::ok, std::string{}, now);
            if (updated.ok()) {
                log_event(now, db::LogLevel::info, id, "job paused");
            }
            return updated;
        }
        if (job->state != DownloadState::running) {
            return db_error(db::DbErrorCode::invalid_argument,
                            "job state transition is not allowed");
        }
        cancel_and_join_worker(id);
        const std::int64_t now = now_ms();
        db::DbResult updated =
            write_transition(*job, DownloadState::paused, ErrorCode::ok, std::string{}, now);
        if (updated.ok()) {
            log_event(now, db::LogLevel::info, id, "job paused");
        }
        return updated;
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
        const std::int64_t now = now_ms();
        db::DbResult updated =
            write_transition(*job, DownloadState::queued, ErrorCode::ok, std::string{}, now);
        if (!updated.ok()) {
            return updated;
        }
        log_event(now, db::LogLevel::info, id, "job resumed");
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
        const std::int64_t now = now_ms();
        db::DbResult updated = write_transition(
            *job, DownloadState::cancelled, ErrorCode::cancelled, std::string{}, now);
        if (!updated.ok()) {
            return updated;
        }
        log_event(now, db::LogLevel::info, id, "job cancelled");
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
            const std::int64_t now = now_ms();
            db::DbResult cancelled = write_transition(
                *job, DownloadState::cancelled, ErrorCode::cancelled, std::string{}, now);
            if (!cancelled.ok()) {
                return cancelled;
            }
            log_event(now, db::LogLevel::info, id, "job cancelled");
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
        // The job row is gone, so this event cannot carry download_id (the FK would reject it);
        // the id stays in the message and ON DELETE SET NULL already unlinked the job's history.
        log_event(
            now_ms(), db::LogLevel::info, std::nullopt, "job removed: id=" + std::to_string(id));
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
        log_event(now_ms(),
                  db::LogLevel::info,
                  std::nullopt,
                  "global rate changed: bps=" + std::to_string(bytes_per_second));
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
        log_event(now,
                  db::LogLevel::info,
                  id,
                  "job rate changed: bps=" + std::to_string(bytes_per_second));
        return db::DbResult{};
    }

    std::uint64_t global_rate() const {
        return global_limiter_->rate();
    }

    db::DbResult do_set_network_settings(const db::NetworkSettings& value) {
        if (!settings_) {
            return db_error(db::DbErrorCode::internal, "manager is not running");
        }
        db::DbResult saved = settings_->set_network_settings(value);
        if (!saved.ok()) {
            return saved;
        }
        {
            const std::lock_guard lock(snapshot_mutex_);
            network_settings_ = value;
        }
        return db::DbResult{};
    }

    db::NetworkSettings network_settings() const {
        const std::lock_guard lock(snapshot_mutex_);
        return network_settings_;
    }

    db::DbResult do_set_queue_paused(bool paused) {
        if (!settings_) {
            return db_error(db::DbErrorCode::internal, "manager is not running");
        }
        db::DbResult saved = settings_->set(db::settings_keys::kQueuePaused, paused ? "1" : "0");
        if (!saved.ok()) {
            return saved;
        }
        queue_paused_ = paused;
        log_event(
            now_ms(), db::LogLevel::info, std::nullopt, paused ? "queue paused" : "queue resumed");
        if (!paused) {
            schedule();
        }
        return db::DbResult{};
    }

    db::DbResult do_set_schedule(Schedule value) {
        if (!value.valid()) {
            return db_error(db::DbErrorCode::invalid_argument, "schedule is invalid");
        }
        if (!settings_) {
            return db_error(db::DbErrorCode::internal, "manager is not running");
        }
        std::vector<std::pair<std::string, std::string>> entries;
        entries.emplace_back(std::string(db::settings_keys::kScheduleEnabled),
                             value.enabled ? "1" : "0");
        entries.emplace_back(std::string(db::settings_keys::kScheduleStartMin),
                             std::to_string(value.start_min));
        entries.emplace_back(std::string(db::settings_keys::kScheduleEndMin),
                             std::to_string(value.end_min));
        entries.emplace_back(std::string(db::settings_keys::kScheduleDaysMask),
                             std::to_string(static_cast<unsigned>(value.days_mask)));
        db::DbResult saved = settings_->set_batch(entries);
        if (!saved.ok()) {
            return saved;
        }
        schedule_ = value;
        log_event(now_ms(),
                  db::LogLevel::info,
                  std::nullopt,
                  "schedule changed: enabled=" + std::to_string(value.enabled ? 1 : 0) +
                      " start_min=" + std::to_string(value.start_min) +
                      " end_min=" + std::to_string(value.end_min) +
                      " days_mask=" + std::to_string(static_cast<unsigned>(value.days_mask)));
        schedule();
        return db::DbResult{};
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
    std::unique_ptr<db::LogRepository> logs_;
    db::LogSettings log_settings_;
    std::shared_ptr<RateLimiter> global_limiter_;

    std::map<db::JobId, SnapshotEntry> snapshots_;
    mutable std::mutex snapshot_mutex_;

    std::map<db::JobId, WorkerSlot> workers_;
    std::uint64_t next_generation_ = 1;
    bool start_jobs_ = true;
    int max_concurrent_ = 3;
    int default_connections_ = 8;
    int total_connection_cap_ = 0;
    std::chrono::milliseconds schedule_poll_ms_{1000};
    Schedule schedule_;
    bool queue_paused_ = false;
    // Guarded by snapshot_mutex_ (leaf lock): written by load_settings/do_set_network_settings on
    // the manager thread, read by build_default_options and the public getter.
    db::NetworkSettings network_settings_;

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

BlockedReason DownloadManager::blocked_reason() {
    BlockedReason reason = BlockedReason::none;
    const db::DbResult submitted = impl_->submit([this, &reason] {
        reason = impl_->blocked_reason_on_thread();
        return db::DbResult{};
    });
    static_cast<void>(submitted);
    return reason;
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

db::DbResult DownloadManager::set_queue_paused(bool paused) {
    return impl_->submit([this, paused] { return impl_->do_set_queue_paused(paused); });
}

db::DbResult DownloadManager::set_schedule(Schedule schedule) {
    return impl_->submit([this, schedule] { return impl_->do_set_schedule(schedule); });
}

db::DbResult DownloadManager::set_network_settings(db::NetworkSettings settings) {
    return impl_->submit([this, settings = std::move(settings)] {
        return impl_->do_set_network_settings(settings);
    });
}

db::NetworkSettings DownloadManager::network_settings() const {
    return impl_->network_settings();
}

std::optional<JobSnapshot> DownloadManager::snapshot(db::JobId id) const {
    return impl_->snapshot(id);
}

std::vector<JobSnapshot> DownloadManager::list_snapshots() const {
    return impl_->list_snapshots();
}

} // namespace flowget
