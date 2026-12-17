#ifndef FLOWGET_TEST_DOWNLOAD_MANAGER_SUPPORT_H
#define FLOWGET_TEST_DOWNLOAD_MANAGER_SUPPORT_H

#include <flowget/download_manager.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace flowget::test {

inline std::string utf8_path(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

inline std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

inline void write_file(const std::string& utf8, std::string_view contents) {
    std::ofstream stream(path_from_utf8(utf8), std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(stream.is_open()) << utf8;
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}

template <typename Predicate>
bool wait_until(Predicate predicate,
                std::chrono::milliseconds timeout = std::chrono::milliseconds{10'000}) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return predicate();
}

inline NewJob
make_new_job(const std::string& name, const std::string& output_path, int priority = 0) {
    return NewJob{"https://example.test/" + name, output_path, priority};
}

inline db::JobId require_enqueue(DownloadManager& manager, const NewJob& job) {
    db::JobId id = 0;
    const db::DbResult result = manager.enqueue(job, id);
    EXPECT_TRUE(result.ok()) << db::db_error_code_name(result.error().code) << ": "
                             << result.error().message;
    return id;
}

inline void require_ok(const db::DbResult& result) {
    EXPECT_TRUE(result.ok()) << db::db_error_code_name(result.error().code) << ": "
                             << result.error().message;
}

inline bool wait_state(DownloadManager& manager,
                       db::JobId id,
                       DownloadState state,
                       std::chrono::milliseconds timeout = std::chrono::milliseconds{10'000}) {
    return wait_until(
        [&] {
            const auto snapshot = manager.snapshot(id);
            return snapshot.has_value() && snapshot->job.state == state;
        },
        timeout);
}

struct RunnerStats {
    mutable std::mutex mutex;
    std::condition_variable cv;
    int active = 0;
    int peak = 0;
    int started = 0;
    int finished = 0;
    int cancel_seen = 0;
    std::vector<std::string> started_paths;
    std::vector<DownloadOptions> options;

    void begin(const DownloadOptions& call_options) {
        std::lock_guard lock(mutex);
        ++started;
        ++active;
        peak = std::max(peak, active);
        started_paths.push_back(call_options.output_path);
        options.push_back(call_options);
        cv.notify_all();
    }

    void end(bool cancelled) {
        std::lock_guard lock(mutex);
        --active;
        ++finished;
        if (cancelled) {
            ++cancel_seen;
        }
        cv.notify_all();
    }

    [[nodiscard]] int active_count() const {
        std::lock_guard lock(mutex);
        return active;
    }

    [[nodiscard]] int started_count() const {
        std::lock_guard lock(mutex);
        return started;
    }

    [[nodiscard]] int finished_count() const {
        std::lock_guard lock(mutex);
        return finished;
    }

    [[nodiscard]] int peak_count() const {
        std::lock_guard lock(mutex);
        return peak;
    }

    [[nodiscard]] int cancel_count() const {
        std::lock_guard lock(mutex);
        return cancel_seen;
    }

    [[nodiscard]] std::vector<std::string> paths() const {
        std::lock_guard lock(mutex);
        return started_paths;
    }

    [[nodiscard]] std::vector<DownloadOptions> calls() const {
        std::lock_guard lock(mutex);
        return options;
    }
};

// Test gate: a call either consumes one permit (finishes with whatever the test configured) or
// returns cancelled after the engine cancellation flag is raised.
class RunnerGate {
public:
    void permit(int count = 1) {
        {
            std::lock_guard lock(mutex_);
            permits_ += count;
        }
        cv_.notify_all();
    }

    [[nodiscard]] bool wait_turn(const std::atomic<bool>* cancel) {
        std::unique_lock lock(mutex_);
        while (true) {
            if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
                return false;
            }
            if (permits_ > 0) {
                --permits_;
                return true;
            }
            cv_.wait_for(lock, std::chrono::milliseconds{1});
        }
    }

    void wake() {
        cv_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    int permits_ = 0;
};

inline DownloadSummary cancelled_summary() {
    DownloadSummary summary;
    summary.http.error = HttpError::aborted;
    return summary;
}

inline DownloadSummary network_failure_summary(std::string message = "connection failed") {
    DownloadSummary summary;
    summary.http.error = HttpError::connect;
    summary.message = std::move(message);
    return summary;
}

using RunnerStartHook =
    std::function<void(int call_index, const DownloadOptions&, const ProgressCallback&)>;
using RunnerDoneHook = std::function<DownloadSummary(int call_index, const DownloadOptions&)>;

// Records every call in `stats`, waits at `gate`, and returns `on_done(call_index)` after a permit.
// Without a permit it returns a cancelled summary as soon as the engine cancel flag is raised.
inline DownloadRunner gated_runner(std::shared_ptr<RunnerStats> stats,
                                   std::shared_ptr<RunnerGate> gate,
                                   RunnerStartHook on_start = {},
                                   RunnerDoneHook on_done = {}) {
    auto call_counter = std::make_shared<std::atomic<int>>(0);
    return [stats = std::move(stats),
            gate = std::move(gate),
            on_start = std::move(on_start),
            on_done = std::move(on_done),
            call_counter](const DownloadOptions& options,
                          const ProgressCallback& progress,
                          const std::atomic<bool>* cancel) -> DownloadSummary {
        const int index = call_counter->fetch_add(1);
        if (on_start) {
            on_start(index, options, progress);
        }
        stats->begin(options);
        const bool released = gate->wait_turn(cancel);
        if (!released) {
            stats->end(true);
            return cancelled_summary();
        }
        DownloadSummary summary = on_done ? on_done(index, options) : DownloadSummary{};
        stats->end(false);
        return summary;
    };
}

} // namespace flowget::test

#endif /* FLOWGET_TEST_DOWNLOAD_MANAGER_SUPPORT_H */
