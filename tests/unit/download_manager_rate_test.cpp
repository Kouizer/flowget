#include <flowget/db/database.h>
#include <flowget/download_manager.h>
#include <flowget/rate_limiter.h>

#include "download_manager_support.h"
#include "support/temp_dir.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using flowget::DownloadJob;
using flowget::DownloadManager;
using flowget::DownloadOptions;
using flowget::DownloadState;
using flowget::DownloadSummary;
using flowget::ManagerOptions;
using flowget::NewJob;
using flowget::RateLimiter;
using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::JobId;
using flowget::test::gated_runner;
using flowget::test::make_new_job;
using flowget::test::require_enqueue;
using flowget::test::require_ok;
using flowget::test::RunnerGate;
using flowget::test::RunnerStats;
using flowget::test::TempDir;
using flowget::test::utf8_path;
using flowget::test::wait_state;
using flowget::test::wait_until;

ManagerOptions base_options(const std::filesystem::path& db_path) {
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    return options;
}

DownloadSummary quick_success() {
    DownloadSummary summary;
    summary.bytes_written = 10;
    summary.http.response.content_length = 10;
    return summary;
}

TEST(DownloadManagerRate, DefaultProviderGetsChildLimiterUnderTheGlobalParent) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "global.db");
    options.global_rate_bps = 100 * 1024; // capacity 10 KiB
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    EXPECT_EQ(manager.global_rate(), 100U * 1024U);

    NewJob job = make_new_job("global", utf8_path(directory.path() / "global.bin"));
    job.rate_limit_bps = 0; // unlimited child: only the global parent binds
    const JobId id = require_enqueue(manager, job);
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    const std::vector<DownloadOptions> calls = stats->calls();
    ASSERT_EQ(calls.size(), std::size_t{1});
    const std::shared_ptr<RateLimiter> limiter = calls[0].rate_limiter;
    ASSERT_NE(limiter, nullptr);
    EXPECT_EQ(limiter->rate(), 0U);
    EXPECT_FALSE(limiter->unlimited());
    EXPECT_EQ(limiter->effective_capacity(), 10 * 1024);
    EXPECT_TRUE(limiter->try_consume(10 * 1024));

    require_ok(manager.set_global_rate(0));
    EXPECT_EQ(manager.global_rate(), 0U);
    EXPECT_TRUE(limiter->unlimited());
    EXPECT_TRUE(limiter->try_consume(1));

    require_ok(manager.set_global_rate(200 * 1024));
    EXPECT_EQ(manager.global_rate(), 200U * 1024U);
    EXPECT_FALSE(limiter->unlimited());
    EXPECT_EQ(limiter->effective_capacity(), 20 * 1024);
    EXPECT_TRUE(limiter->try_consume(20 * 1024));

    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerRate, JobRateBecomesTheChildLimiterRate) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "job.db");
    options.global_rate_bps = 400 * 1024; // capacity 40 KiB
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    NewJob job = make_new_job("job", utf8_path(directory.path() / "job.bin"));
    job.rate_limit_bps = 50 * 1024; // capacity 5 KiB, tighter than global
    const JobId id = require_enqueue(manager, job);
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    const auto calls = stats->calls();
    ASSERT_EQ(calls.size(), std::size_t{1});
    ASSERT_NE(calls[0].rate_limiter, nullptr);
    RateLimiter& limiter = *calls[0].rate_limiter;
    EXPECT_EQ(limiter.rate(), 50U * 1024U);
    EXPECT_EQ(limiter.capacity(), 5 * 1024);
    EXPECT_EQ(limiter.effective_capacity(), 5 * 1024);
    EXPECT_FALSE(limiter.unlimited());
    EXPECT_TRUE(limiter.try_consume(5 * 1024));

    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerRate, ProviderSuppliedLimiterIsUsedAsIsAndNotReparented) {
    TempDir directory;
    auto custom = std::make_shared<RateLimiter>(123 * 1024);
    const std::uint64_t custom_capacity = static_cast<std::uint64_t>(custom->capacity());
    ManagerOptions options = base_options(directory.path() / "custom.db");
    options.global_rate_bps = 64 * 1024; // global capacity 6.4 KiB, much tighter
    options.options_provider = [custom](const DownloadJob& job) {
        DownloadOptions provided;
        provided.url = job.url;
        provided.output_path = job.output_path;
        provided.connections = 2;
        provided.rate_limiter = custom;
        return provided;
    };
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    NewJob job = make_new_job("custom", utf8_path(directory.path() / "custom.bin"));
    job.rate_limit_bps = 77 * 1024;
    const JobId id = require_enqueue(manager, job);
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    const auto calls = stats->calls();
    ASSERT_EQ(calls.size(), std::size_t{1});
    EXPECT_EQ(calls[0].rate_limiter.get(), custom.get());
    EXPECT_EQ(custom->rate(), 123U * 1024U);
    // Not parented under the global limiter: its own capacity, not the global 6.4 KiB, is binding.
    EXPECT_EQ(custom->effective_capacity(), static_cast<std::int64_t>(custom_capacity));

    require_ok(manager.set_job_rate(id, 88 * 1024));
    const auto snapshot = manager.snapshot(id);
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_EQ(snapshot->job.rate_limit_bps, 88U * 1024U);
    EXPECT_EQ(custom->rate(), 123U * 1024U); // external limiter is never retuned

    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerRate, GlobalRatePersistsAcrossRestartAndDefaultsOnlyWhenAbsent) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "persist.db";
    {
        ManagerOptions options = base_options(path);
        options.global_rate_bps = 4096;
        options.runner = [](const DownloadOptions&,
                            const flowget::ProgressCallback&,
                            const std::atomic<bool>*) { return quick_success(); };
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        EXPECT_EQ(manager.global_rate(), 4096U);
        require_ok(manager.set_global_rate(8192));
        EXPECT_EQ(manager.global_rate(), 8192U);
        manager.stop();
    }
    {
        ManagerOptions options = base_options(path);
        options.global_rate_bps = 111; // persisted setting must win
        options.runner = [](const DownloadOptions&,
                            const flowget::ProgressCallback&,
                            const std::atomic<bool>*) { return quick_success(); };
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        EXPECT_EQ(manager.global_rate(), 8192U);
        manager.stop();
    }
}

TEST(DownloadManagerRate, ZeroGlobalRatePersistsAndRestartsWithUnlimitedParent) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "zero-rate.db";
    {
        ManagerOptions options = base_options(path);
        options.global_rate_bps = 4096;
        options.runner = [](const DownloadOptions&,
                            const flowget::ProgressCallback&,
                            const std::atomic<bool>*) { return quick_success(); };
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        EXPECT_EQ(manager.global_rate(), 4096U);
        require_ok(manager.set_global_rate(0));
        EXPECT_EQ(manager.global_rate(), 0U);
        manager.stop();
    }
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path);
        options.global_rate_bps = 111; // persisted 0 ("unlimited") must win and stay valid
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        EXPECT_EQ(manager.global_rate(), 0U);

        const JobId id = require_enqueue(
            manager, make_new_job("zero", utf8_path(directory.path() / "zero.bin")));
        ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
        const auto calls = stats->calls();
        ASSERT_EQ(calls.size(), std::size_t{1});
        ASSERT_NE(calls[0].rate_limiter, nullptr);
        EXPECT_TRUE(calls[0].rate_limiter->unlimited());
        EXPECT_EQ(calls[0].rate_limiter->rate(), 0U);

        gate->permit(1);
        ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
        manager.stop();
    }
}

TEST(DownloadManagerRate, MaxConcurrentPersistsAndStartPrefersTheStoredValue) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "concurrency.db";
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path);
        options.max_concurrent = 1;
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        require_ok(manager.set_max_concurrent(2));
        manager.stop();
    }
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path);
        options.max_concurrent = 1; // persisted 2 must win
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        const JobId first =
            require_enqueue(manager, make_new_job("a", utf8_path(directory.path() / "a.bin")));
        const JobId second =
            require_enqueue(manager, make_new_job("b", utf8_path(directory.path() / "b.bin")));
        ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
        EXPECT_EQ(stats->active_count(), 2);
        EXPECT_EQ(stats->peak_count(), 2);
        gate->permit(2);
        ASSERT_TRUE(wait_state(manager, first, DownloadState::completed));
        ASSERT_TRUE(wait_state(manager, second, DownloadState::completed));
        manager.stop();
    }
}

TEST(DownloadManagerRate, SetJobRateRetunesARunningChildAndPersistsAcrossRestart) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "retune.db";
    std::atomic<std::int64_t> clock{1000};
    std::shared_ptr<RateLimiter> limiter;
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path);
        options.now = [&clock] { return clock.load(); };
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());

        NewJob job = make_new_job("retune", utf8_path(directory.path() / "retune.bin"));
        job.rate_limit_bps = 100 * 1024;
        const JobId id = require_enqueue(manager, job);
        ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
        limiter = stats->calls()[0].rate_limiter;
        ASSERT_NE(limiter, nullptr);
        EXPECT_EQ(limiter->rate(), 100U * 1024U);

        clock.store(2000);
        require_ok(manager.set_job_rate(id, 250 * 1024));
        EXPECT_EQ(limiter->rate(), 250U * 1024U);
        const auto snapshot = manager.snapshot(id);
        ASSERT_TRUE(snapshot.has_value());
        EXPECT_EQ(snapshot->job.rate_limit_bps, 250U * 1024U);
        EXPECT_EQ(snapshot->job.updated_at_ms, 2000);

        const DbResult missing = manager.set_job_rate(999, 1);
        EXPECT_FALSE(missing.ok());
        EXPECT_EQ(missing.error().code, DbErrorCode::not_found);
        const std::uint64_t too_large =
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1U;
        const DbResult huge = manager.set_job_rate(id, too_large);
        EXPECT_FALSE(huge.ok());
        EXPECT_EQ(huge.error().code, DbErrorCode::invalid_argument);
        EXPECT_EQ(limiter->rate(), 250U * 1024U);

        // stop() returns the running job to queued, keeping the persisted rate for the next start.
        manager.stop();
    }
    {
        auto stats = std::make_shared<RunnerStats>();
        auto gate = std::make_shared<RunnerGate>();
        ManagerOptions options = base_options(path);
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        ASSERT_TRUE(wait_until([&] { return stats->started_count() >= 1; }));
        const auto calls = stats->calls();
        ASSERT_FALSE(calls.empty());
        ASSERT_NE(calls[0].rate_limiter, nullptr);
        EXPECT_EQ(calls[0].rate_limiter->rate(), 250U * 1024U);
        manager.stop();
    }
}

TEST(DownloadManagerRate, SetJobRateUpdatesAQueuedJobBeforeItStarts) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(directory.path() / "queued.db");
    options.max_concurrent = 1;
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId running =
        require_enqueue(manager, make_new_job("first", utf8_path(directory.path() / "first.bin")));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    const JobId queued = require_enqueue(
        manager, make_new_job("second", utf8_path(directory.path() / "second.bin")));
    const auto before = manager.snapshot(queued);
    ASSERT_TRUE(before.has_value());
    EXPECT_EQ(before->job.state, DownloadState::queued);
    EXPECT_EQ(before->job.rate_limit_bps, 0U);

    require_ok(manager.set_job_rate(queued, 300 * 1024));
    const auto updated = manager.snapshot(queued);
    ASSERT_TRUE(updated.has_value());
    EXPECT_EQ(updated->job.rate_limit_bps, 300U * 1024U);

    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, running, DownloadState::completed));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    const auto calls = stats->calls();
    ASSERT_EQ(calls.size(), std::size_t{2});
    ASSERT_NE(calls[1].rate_limiter, nullptr);
    EXPECT_EQ(calls[1].rate_limiter->rate(), 300U * 1024U);

    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, queued, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerRate, StartRejectsCorruptRateAndConcurrencySettings) {
    TempDir directory;
    const auto check_corrupt = [&](const std::filesystem::path& path) {
        DownloadManager manager(base_options(path));
        const DbResult result = manager.start();
        EXPECT_FALSE(result.ok());
        if (!result.ok()) {
            EXPECT_EQ(result.error().code, DbErrorCode::corrupt);
        }
        EXPECT_FALSE(manager.is_running());
    };

    {
        const std::filesystem::path path = directory.path() / "bad-rate.db";
        std::unique_ptr<Database> database;
        ASSERT_TRUE(Database::open(utf8_path(path), database).ok());
        ASSERT_TRUE(
            database->execute("INSERT INTO settings (key, value) VALUES ('rate.global_bps', 'abc')")
                .ok());
        check_corrupt(path);
    }
    {
        const std::filesystem::path path = directory.path() / "negative-rate.db";
        std::unique_ptr<Database> database;
        ASSERT_TRUE(Database::open(utf8_path(path), database).ok());
        ASSERT_TRUE(
            database->execute("INSERT INTO settings (key, value) VALUES ('rate.global_bps', '-1')")
                .ok());
        check_corrupt(path);
    }
    {
        const std::filesystem::path path = directory.path() / "bad-concurrency.db";
        std::unique_ptr<Database> database;
        ASSERT_TRUE(Database::open(utf8_path(path), database).ok());
        ASSERT_TRUE(
            database
                ->execute("INSERT INTO settings (key, value) VALUES ('queue.max_concurrent', '0')")
                .ok());
        check_corrupt(path);
    }
}

} // namespace
