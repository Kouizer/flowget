// S9f1 maintenance mode: `ManagerOptions::start_jobs = false` opens the database, runs startup
// recovery and publishes snapshots, but never starts a job and never invokes the runner. Mutating
// manager methods still work offline (conflict check, event log, file deletion).

#include <flowget/db/database.h>
#include <flowget/db/download_repository.h>
#include <flowget/download_manager.h>
#include <flowget/schedule.h>

#include "db_repository_support.h"
#include "download_manager_support.h"
#include "support/temp_dir.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadJob;
using flowget::DownloadManager;
using flowget::DownloadState;
using flowget::JobUpdate;
using flowget::LocalTime;
using flowget::ManagerOptions;
using flowget::NewJob;
using flowget::Schedule;
using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::JobId;
using flowget::db::Statement;
using flowget::test::gated_runner;
using flowget::test::make_new_job;
using flowget::test::require_enqueue;
using flowget::test::require_ok;
using flowget::test::RunnerGate;
using flowget::test::RunnerStats;
using flowget::test::TempDir;
using flowget::test::utf8_path;
using flowget::test::write_file;

ManagerOptions maintenance_options(const std::filesystem::path& db_path) {
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    options.start_jobs = false;
    return options;
}

void expect_state(const DownloadManager& manager, JobId id, DownloadState expected) {
    const auto snapshot = manager.snapshot(id);
    ASSERT_TRUE(snapshot.has_value()) << id;
    EXPECT_EQ(snapshot->job.state, expected) << id;
}

std::int64_t count_log_events(const std::filesystem::path& db_path) {
    std::unique_ptr<Database> database;
    const DbResult opened = Database::open(utf8_path(db_path), database);
    EXPECT_TRUE(opened.ok()) << opened.error().message;
    if (!opened.ok()) {
        return -1;
    }
    Statement statement;
    const DbResult prepared = database->prepare("SELECT COUNT(*) FROM log_events", statement);
    EXPECT_TRUE(prepared.ok()) << prepared.error().message;
    if (!prepared.ok() || statement.step() != flowget::db::StepOutcome::row) {
        return -1;
    }
    return statement.column_int64(0);
}

TEST(MaintenanceModeTest, MutatingCommandsWorkOfflineAndNeverCallTheRunner) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "queue.db";
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();

    ManagerOptions options = maintenance_options(db_path);
    options.runner = gated_runner(stats, gate);
    // Active schedule window and an unpaused queue: neither may start anything in maintenance mode.
    options.local_time = [] { return LocalTime{0, 600}; };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const std::string output = utf8_path(directory.path() / "first.bin");
    const JobId first = require_enqueue(manager, make_new_job("first", output));
    expect_state(manager, first, DownloadState::queued);

    // Duplicate active output is still rejected by the conflict check.
    JobId duplicate_id = 0;
    const DbResult duplicate = manager.enqueue(make_new_job("dup", output), duplicate_id);
    ASSERT_FALSE(duplicate.ok());
    EXPECT_EQ(duplicate.error().code, DbErrorCode::invalid_argument);

    Schedule active;
    active.enabled = true;
    active.start_min = 0;
    active.end_min = 1439;
    active.days_mask = 0x7F;
    require_ok(manager.set_schedule(active));
    require_ok(manager.set_queue_paused(false));
    expect_state(manager, first, DownloadState::queued);

    require_ok(manager.pause(first));
    expect_state(manager, first, DownloadState::paused);
    require_ok(manager.resume(first));
    expect_state(manager, first, DownloadState::queued);
    require_ok(manager.pause(first));
    require_ok(manager.cancel(first));
    expect_state(manager, first, DownloadState::cancelled);

    // cancel(delete_partial) removes the output and its sidecar even offline.
    const std::string partial = utf8_path(directory.path() / "partial.bin");
    write_file(partial, "partial");
    write_file(partial + ".flowget", "sidecar");
    const JobId second = require_enqueue(manager, make_new_job("second", partial));
    expect_state(manager, second, DownloadState::queued);
    require_ok(manager.cancel(second, true));
    expect_state(manager, second, DownloadState::cancelled);
    EXPECT_FALSE(std::filesystem::exists(flowget::test::path_from_utf8(partial)));
    EXPECT_FALSE(std::filesystem::exists(flowget::test::path_from_utf8(partial + ".flowget")));

    // remove(delete_files) works for a queued job as well.
    const std::string removable = utf8_path(directory.path() / "removable.bin");
    write_file(removable, "remove me");
    const JobId third = require_enqueue(manager, make_new_job("third", removable, 5));
    expect_state(manager, third, DownloadState::queued);
    require_ok(manager.remove(third, true));
    EXPECT_FALSE(manager.snapshot(third).has_value());
    EXPECT_FALSE(std::filesystem::exists(flowget::test::path_from_utf8(removable)));

    // set_* persist and snapshots expose the remaining rows.
    require_ok(manager.set_max_concurrent(2));
    require_ok(manager.set_global_rate(1024));
    require_ok(manager.set_job_rate(first, 2048));
    EXPECT_EQ(manager.list_snapshots().size(), 2U);

    manager.stop();
    EXPECT_EQ(stats->started_count(), 0);
    EXPECT_EQ(stats->finished_count(), 0);
    EXPECT_GT(count_log_events(db_path), 0);
}

TEST(MaintenanceModeTest, StartupRecoveryRequeuesRunningJobsButDoesNotStartThem) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "queue.db";
    const std::string output = utf8_path(directory.path() / "crashed.bin");

    auto repository = flowget::test::open_repository(db_path);
    ASSERT_NE(repository, nullptr);
    const JobId id = flowget::test::enqueue_job(*repository, 100, make_new_job("crashed", output));
    JobUpdate running;
    running.id = id;
    running.state = DownloadState::running;
    running.updated_at_ms = 110;
    require_ok(repository->update(running));
    repository.reset();

    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = maintenance_options(db_path);
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    // Recovery ran: the crashed running row is queued in memory and in the database, and it stays
    // queued because no work may start in maintenance mode.
    expect_state(manager, id, DownloadState::queued);
    {
        auto reader = flowget::test::open_repository(db_path);
        ASSERT_NE(reader, nullptr);
        const std::optional<DownloadJob> stored = [&] {
            std::optional<DownloadJob> job;
            require_ok(reader->load(id, job));
            return job;
        }();
        ASSERT_TRUE(stored.has_value());
        EXPECT_EQ(stored->state, DownloadState::queued);
    }
    manager.stop();
    EXPECT_EQ(stats->started_count(), 0);
    EXPECT_EQ(stats->finished_count(), 0);
}

} // namespace
