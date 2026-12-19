#include <flowget/db/database.h>
#include <flowget/db/download_repository.h>
#include <flowget/download_manager.h>

#include "db_repository_support.h"
#include "download_manager_support.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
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
using flowget::ErrorCode;
using flowget::HttpError;
using flowget::JobOptions;
using flowget::JobSnapshot;
using flowget::JobUpdate;
using flowget::ManagerOptions;
using flowget::NewJob;
using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::JobId;
using flowget::test::cancelled_summary;
using flowget::test::gated_runner;
using flowget::test::make_new_job;
using flowget::test::network_failure_summary;
using flowget::test::open_repository;
using flowget::test::path_from_utf8;
using flowget::test::require_enqueue;
using flowget::test::require_ok;
using flowget::test::RunnerGate;
using flowget::test::RunnerStats;
using flowget::test::TempDir;
using flowget::test::utf8_path;
using flowget::test::wait_state;
using flowget::test::wait_until;
using flowget::test::write_file;

std::string sidecar_for(const std::string& output_path) {
    return output_path + ".flowget";
}

void expect_db_error(const DbResult& result,
                     DbErrorCode expected_code,
                     std::string_view expected_message_part) {
    ASSERT_FALSE(result.ok());
    if (result.ok()) {
        return;
    }
    EXPECT_EQ(result.error().code, expected_code)
        << flowget::db::db_error_code_name(result.error().code) << ": " << result.error().message;
    EXPECT_NE(result.error().message.find(expected_message_part), std::string::npos)
        << result.error().message;
    EXPECT_EQ(result.error().message.find("not implemented"), std::string::npos)
        << result.error().message;
}

bool state_is_reachable(DownloadState from, DownloadState to) {
    if (from == to) {
        return true;
    }
    constexpr int count = flowget::kDownloadStateCount;
    bool reach[count][count] = {};
    for (int a = 0; a < count; ++a) {
        for (int b = 0; b < count; ++b) {
            reach[a][b] =
                a == b || flowget::is_valid_state_transition(static_cast<DownloadState>(a),
                                                             static_cast<DownloadState>(b));
        }
    }
    for (int k = 0; k < count; ++k) {
        for (int a = 0; a < count; ++a) {
            for (int b = 0; b < count; ++b) {
                reach[a][b] = reach[a][b] || (reach[a][k] && reach[k][b]);
            }
        }
    }
    return reach[static_cast<int>(from)][static_cast<int>(to)];
}

ManagerOptions base_options(const std::filesystem::path& db_path) {
    ManagerOptions options;
    options.db_path = utf8_path(db_path);
    return options;
}

TEST(DownloadManagerTest, RespectsMaxConcurrencyFifoAndPriority) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.max_concurrent = 3;
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    std::vector<JobId> ids;
    ids.reserve(10);
    for (int index = 0; index < 10; ++index) {
        const int priority = (index == 7 || index == 8) ? 5 : 0;
        ids.push_back(require_enqueue(
            manager,
            make_new_job("job-" + std::to_string(index),
                         utf8_path(directory.path() / ("job-" + std::to_string(index) + ".bin")),
                         priority)));
    }

    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 3; }));
    EXPECT_EQ(stats->active_count(), 3);
    EXPECT_EQ(stats->peak_count(), 3);
    EXPECT_EQ(stats->paths(),
              (std::vector<std::string>{
                  utf8_path(directory.path() / "job-0.bin"),
                  utf8_path(directory.path() / "job-1.bin"),
                  utf8_path(directory.path() / "job-2.bin"),
              }));

    gate->permit();
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 4; }));
    EXPECT_EQ(stats->active_count(), 3);
    EXPECT_EQ(stats->paths()[3], utf8_path(directory.path() / "job-7.bin"));

    gate->permit();
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 5; }));
    EXPECT_EQ(stats->paths()[4], utf8_path(directory.path() / "job-8.bin"));

    gate->permit(20);
    ASSERT_TRUE(wait_until([&] { return stats->finished_count() == 10; }));
    EXPECT_EQ(stats->started_count(), 10);
    EXPECT_EQ(stats->peak_count(), 3);
    EXPECT_EQ(stats->paths(),
              (std::vector<std::string>{
                  utf8_path(directory.path() / "job-0.bin"),
                  utf8_path(directory.path() / "job-1.bin"),
                  utf8_path(directory.path() / "job-2.bin"),
                  utf8_path(directory.path() / "job-7.bin"),
                  utf8_path(directory.path() / "job-8.bin"),
                  utf8_path(directory.path() / "job-3.bin"),
                  utf8_path(directory.path() / "job-4.bin"),
                  utf8_path(directory.path() / "job-5.bin"),
                  utf8_path(directory.path() / "job-6.bin"),
                  utf8_path(directory.path() / "job-9.bin"),
              }));

    for (const JobId id : ids) {
        ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    }
    manager.stop();
}

TEST(DownloadManagerTest, SetMaxConcurrentFillsNewSlotsAndNeverInterruptsRunning) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.max_concurrent = 1;
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    for (int index = 0; index < 5; ++index) {
        require_enqueue(
            manager,
            make_new_job("job-" + std::to_string(index),
                         utf8_path(directory.path() / ("job-" + std::to_string(index) + ".bin"))));
    }
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    EXPECT_EQ(stats->active_count(), 1);

    require_ok(manager.set_max_concurrent(3));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 3; }));
    EXPECT_EQ(stats->active_count(), 3);
    EXPECT_EQ(stats->peak_count(), 3);

    require_ok(manager.set_max_concurrent(1));
    gate->permit(2);
    ASSERT_TRUE(
        wait_until([&] { return stats->finished_count() == 2 && stats->active_count() == 1; }));
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(stats->started_count(), 3);
    EXPECT_EQ(stats->active_count(), 1);

    gate->permit(1);
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 4; }));
    EXPECT_EQ(stats->active_count(), 1);
    gate->permit(10);
    ASSERT_TRUE(wait_until([&] { return stats->finished_count() == 5; }));
    EXPECT_EQ(stats->started_count(), 5);
    manager.stop();
}

TEST(DownloadManagerTest, PauseRunningKeepsSidecarAndResumeStartsAgain) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    const std::string output = utf8_path(directory.path() / "resume.bin");

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.runner = gated_runner(
        stats,
        gate,
        [output](int, const DownloadOptions& call, const flowget::ProgressCallback&) {
            write_file(sidecar_for(call.output_path), "sidecar-" + output);
        },
        [](int call_index, const DownloadOptions&) {
            EXPECT_GE(call_index, 0);
            return DownloadSummary{};
        });
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id = require_enqueue(manager, make_new_job("resume", output));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(sidecar_for(output))));

    require_ok(manager.pause(id));
    EXPECT_EQ(stats->cancel_count(), 1);
    const auto paused = manager.snapshot(id);
    ASSERT_TRUE(paused.has_value());
    EXPECT_EQ(paused->job.state, DownloadState::paused);
    EXPECT_TRUE(std::filesystem::exists(path_from_utf8(sidecar_for(output))));

    gate->permit(1);
    require_ok(manager.resume(id));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    EXPECT_EQ(stats->finished_count(), 2);
    const std::vector<DownloadOptions> calls = stats->calls();
    ASSERT_EQ(calls.size(), std::size_t{2});
    EXPECT_EQ(calls[0].url, "https://example.test/resume");
    EXPECT_EQ(calls[1].url, "https://example.test/resume");
    EXPECT_EQ(calls[0].output_path, output);
    EXPECT_EQ(calls[1].output_path, output);
    manager.stop();
}

TEST(DownloadManagerTest, CancelRunningAndDeletePartialRemovesOutputAndSidecar) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    const std::string output_a = utf8_path(directory.path() / "cancel-a.bin");
    const std::string output_b = utf8_path(directory.path() / "cancel-b.bin");

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.max_concurrent = 2;
    options.runner = gated_runner(
        stats, gate, [](int, const DownloadOptions& call, const flowget::ProgressCallback&) {
            write_file(call.output_path, "partial");
            write_file(sidecar_for(call.output_path), "sidecar");
        });
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id_a = require_enqueue(manager, make_new_job("cancel-a", output_a));
    const JobId id_b = require_enqueue(manager, make_new_job("cancel-b", output_b));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(output_a)));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(sidecar_for(output_a))));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(output_b)));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(sidecar_for(output_b))));

    require_ok(manager.cancel(id_a));
    const auto cancelled_a = manager.snapshot(id_a);
    ASSERT_TRUE(cancelled_a.has_value());
    EXPECT_EQ(cancelled_a->job.state, DownloadState::cancelled);
    EXPECT_EQ(cancelled_a->job.error_code, ErrorCode::cancelled);
    EXPECT_TRUE(std::filesystem::exists(path_from_utf8(output_a)));
    EXPECT_TRUE(std::filesystem::exists(path_from_utf8(sidecar_for(output_a))));

    require_ok(manager.cancel(id_b, true));
    const auto cancelled_b = manager.snapshot(id_b);
    ASSERT_TRUE(cancelled_b.has_value());
    EXPECT_EQ(cancelled_b->job.state, DownloadState::cancelled);
    EXPECT_FALSE(std::filesystem::exists(path_from_utf8(output_b)));
    EXPECT_FALSE(std::filesystem::exists(path_from_utf8(sidecar_for(output_b))));
    EXPECT_TRUE(std::filesystem::exists(path_from_utf8(output_a)));
    EXPECT_EQ(stats->cancel_count(), 2);
    manager.stop();
}

TEST(DownloadManagerTest, PauseAndCancelQueuedNeverInvokeTheRunner) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    const std::string blocker = utf8_path(directory.path() / "blocker.bin");
    const std::string paused_path = utf8_path(directory.path() / "paused.bin");
    const std::string cancelled_path = utf8_path(directory.path() / "cancelled.bin");

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.max_concurrent = 1;
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId running = require_enqueue(manager, make_new_job("blocker", blocker));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    const JobId paused = require_enqueue(manager, make_new_job("paused", paused_path));
    const JobId cancelled = require_enqueue(manager, make_new_job("cancelled", cancelled_path));

    require_ok(manager.pause(paused));
    require_ok(manager.cancel(cancelled));
    const auto paused_snapshot = manager.snapshot(paused);
    ASSERT_TRUE(paused_snapshot.has_value());
    EXPECT_EQ(paused_snapshot->job.state, DownloadState::paused);
    const auto cancelled_snapshot_now = manager.snapshot(cancelled);
    ASSERT_TRUE(cancelled_snapshot_now.has_value());
    EXPECT_EQ(cancelled_snapshot_now->job.state, DownloadState::cancelled);
    expect_db_error(manager.cancel(cancelled), DbErrorCode::invalid_argument, "not allowed");
    expect_db_error(manager.pause(cancelled), DbErrorCode::invalid_argument, "not allowed");
    EXPECT_EQ(stats->started_count(), 1);
    EXPECT_EQ(stats->paths(), (std::vector<std::string>{blocker}));

    gate->permit(10);
    ASSERT_TRUE(wait_state(manager, running, DownloadState::completed));
    EXPECT_EQ(stats->started_count(), 1);

    require_ok(manager.resume(paused));
    ASSERT_TRUE(wait_state(manager, paused, DownloadState::completed));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    EXPECT_EQ(stats->paths()[1], paused_path);
    const auto cancelled_snapshot = manager.snapshot(cancelled);
    ASSERT_TRUE(cancelled_snapshot.has_value());
    EXPECT_EQ(cancelled_snapshot->job.state, DownloadState::cancelled);
    manager.stop();
}

TEST(DownloadManagerTest, StopRequeuesRunningJobsAndNextManagerContinues) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "queue.db";
    const std::string first_path = utf8_path(directory.path() / "first.bin");
    const std::string second_path = utf8_path(directory.path() / "second.bin");

    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    JobId first = 0;
    JobId second = 0;
    {
        ManagerOptions options = base_options(db_path);
        options.max_concurrent = 2;
        options.runner = gated_runner(stats, gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        first = require_enqueue(manager, make_new_job("first", first_path));
        second = require_enqueue(manager, make_new_job("second", second_path));
        ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));

        manager.stop();
        EXPECT_FALSE(manager.is_running());
        EXPECT_EQ(stats->cancel_count(), 2);
        const auto first_snapshot = manager.snapshot(first);
        const auto second_snapshot = manager.snapshot(second);
        ASSERT_TRUE(first_snapshot.has_value());
        ASSERT_TRUE(second_snapshot.has_value());
        EXPECT_EQ(first_snapshot->job.state, DownloadState::queued);
        EXPECT_EQ(second_snapshot->job.state, DownloadState::queued);
        manager.stop();
        EXPECT_FALSE(manager.is_running());
    }

    auto next_stats = std::make_shared<RunnerStats>();
    auto next_gate = std::make_shared<RunnerGate>();
    next_gate->permit(10);
    {
        ManagerOptions options = base_options(db_path);
        options.max_concurrent = 2;
        options.runner = gated_runner(next_stats, next_gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        ASSERT_TRUE(wait_state(manager, first, DownloadState::completed));
        ASSERT_TRUE(wait_state(manager, second, DownloadState::completed));
        EXPECT_EQ(next_stats->started_count(), 2);
        EXPECT_EQ(next_stats->finished_count(), 2);
    }

    const std::filesystem::path destructor_db = directory.path() / "destructor.db";
    auto destructor_stats = std::make_shared<RunnerStats>();
    auto destructor_gate = std::make_shared<RunnerGate>();
    JobId destructor_job = 0;
    {
        ManagerOptions options = base_options(destructor_db);
        options.max_concurrent = 1;
        options.runner = gated_runner(destructor_stats, destructor_gate);
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        destructor_job = require_enqueue(
            manager, make_new_job("destructor", utf8_path(directory.path() / "destructor.bin")));
        ASSERT_TRUE(wait_until([&] { return destructor_stats->started_count() == 1; }));
    }
    EXPECT_EQ(destructor_stats->cancel_count(), 1);
    std::unique_ptr<Database> raw;
    ASSERT_TRUE(Database::open(utf8_path(destructor_db), raw).ok());
    std::optional<DownloadJob> stored;
    ASSERT_TRUE(flowget::db::load_job(*raw, destructor_job, stored).ok());
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->state, DownloadState::queued);
}

TEST(DownloadManagerTest, StartupRecoveryRequeuesAndRunsCrashedRunningJobs) {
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
    gate->permit(10);
    ManagerOptions options = base_options(db_path);
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    EXPECT_EQ(stats->paths(), (std::vector<std::string>{output}));
    manager.stop();

    std::unique_ptr<Database> raw;
    ASSERT_TRUE(Database::open(utf8_path(db_path), raw).ok());
    std::optional<DownloadJob> stored;
    ASSERT_TRUE(flowget::db::load_job(*raw, id, stored).ok());
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->state, DownloadState::completed);
}

TEST(DownloadManagerTest, FailureIsNaturalAndResumeIsManualOnly) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    gate->permit(10);

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.runner = gated_runner(stats, gate, {}, [](int call_index, const DownloadOptions&) {
        return call_index == 0 ? network_failure_summary("connection failed") : DownloadSummary{};
    });
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id = require_enqueue(
        manager, make_new_job("failure", utf8_path(directory.path() / "failure.bin")));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::failed));
    const auto failed = manager.snapshot(id);
    ASSERT_TRUE(failed.has_value());
    EXPECT_EQ(failed->job.error_code, ErrorCode::network);
    EXPECT_FALSE(failed->job.error_message.empty());

    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(stats->started_count(), 1);
    EXPECT_EQ(stats->finished_count(), 1);

    require_ok(manager.resume(id));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    const auto completed = manager.snapshot(id);
    ASSERT_TRUE(completed.has_value());
    EXPECT_EQ(completed->job.error_code, ErrorCode::ok);
    EXPECT_TRUE(completed->job.error_message.empty());
    expect_db_error(manager.resume(id), DbErrorCode::invalid_argument, "not allowed");
    expect_db_error(manager.pause(id), DbErrorCode::invalid_argument, "not allowed");
    const auto still_completed = manager.snapshot(id);
    ASSERT_TRUE(still_completed.has_value());
    EXPECT_EQ(still_completed->job.state, DownloadState::completed);
    manager.stop();

    std::unique_ptr<Database> raw;
    ASSERT_TRUE(Database::open(utf8_path(directory.path() / "queue.db"), raw).ok());
    std::optional<DownloadJob> stored;
    ASSERT_TRUE(flowget::db::load_job(*raw, id, stored).ok());
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->state, DownloadState::completed);
    EXPECT_EQ(stored->error_code, ErrorCode::ok);
}

TEST(DownloadManagerTest, RunnerExceptionBecomesFailedInternalAndManagerSurvives) {
    TempDir directory;
    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.runner = [](const DownloadOptions& call,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) -> DownloadSummary {
        if (call.url.find("boom") != std::string::npos) {
            throw std::runtime_error("runner failed for http://user:secret@host/file");
        }
        return DownloadSummary{};
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId bad =
        require_enqueue(manager, make_new_job("boom", utf8_path(directory.path() / "boom.bin")));
    ASSERT_TRUE(wait_state(manager, bad, DownloadState::failed));
    const auto failed = manager.snapshot(bad);
    ASSERT_TRUE(failed.has_value());
    EXPECT_EQ(failed->job.error_code, ErrorCode::internal);
    EXPECT_FALSE(failed->job.error_message.empty());
    EXPECT_EQ(failed->job.error_message.find("secret"), std::string::npos);
    EXPECT_NE(failed->job.error_message.find("***"), std::string::npos);

    const JobId good =
        require_enqueue(manager, make_new_job("good", utf8_path(directory.path() / "good.bin")));
    ASSERT_TRUE(wait_state(manager, good, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerTest, RejectsOutputPathConflictsWhileNonTerminal) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.max_concurrent = 1;
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const std::string output = utf8_path(directory.path() / "same.bin");
    const JobId first = require_enqueue(manager, make_new_job("first", output));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));

    flowget::db::JobId duplicate = 0;
    expect_db_error(manager.enqueue(make_new_job("duplicate", output), duplicate),
                    DbErrorCode::invalid_argument,
                    "output path");
    EXPECT_EQ(duplicate, 0);

#ifdef _WIN32
    std::string uppercase = output;
    std::transform(uppercase.begin(), uppercase.end(), uppercase.begin(), [](unsigned char value) {
        return static_cast<char>(std::toupper(value));
    });
    expect_db_error(manager.enqueue(make_new_job("case", uppercase), duplicate),
                    DbErrorCode::invalid_argument,
                    "output path");
    EXPECT_EQ(duplicate, 0);

    std::string slashes = output;
    std::replace(slashes.begin(), slashes.end(), '\\', '/');
    expect_db_error(manager.enqueue(make_new_job("slash", slashes), duplicate),
                    DbErrorCode::invalid_argument,
                    "output path");
    EXPECT_EQ(duplicate, 0);
#endif

    gate->permit(10);
    ASSERT_TRUE(wait_state(manager, first, DownloadState::completed));

    const JobId reuse = require_enqueue(manager, make_new_job("reuse", output));
    ASSERT_TRUE(wait_state(manager, reuse, DownloadState::completed));
    manager.stop();
}

TEST(DownloadManagerTest, RemoveCancelsAndWaitsThenDeletesFiles) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    const std::string running_path = utf8_path(directory.path() / "running.bin");
    const std::string paused_path = utf8_path(directory.path() / "paused.bin");

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.max_concurrent = 1;
    options.runner = gated_runner(
        stats, gate, [](int, const DownloadOptions& call, const flowget::ProgressCallback&) {
            write_file(call.output_path, "partial");
            write_file(sidecar_for(call.output_path), "sidecar");
        });
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId running = require_enqueue(manager, make_new_job("running", running_path));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(running_path)));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(sidecar_for(running_path))));

    require_ok(manager.remove(running, true));
    EXPECT_FALSE(manager.snapshot(running).has_value());
    EXPECT_FALSE(std::filesystem::exists(path_from_utf8(running_path)));
    EXPECT_FALSE(std::filesystem::exists(path_from_utf8(sidecar_for(running_path))));
    EXPECT_EQ(stats->cancel_count(), 1);

    const JobId paused = require_enqueue(manager, make_new_job("paused", paused_path));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    require_ok(manager.pause(paused));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(paused_path)));
    ASSERT_TRUE(std::filesystem::exists(path_from_utf8(sidecar_for(paused_path))));
    require_ok(manager.remove(paused, true));
    EXPECT_FALSE(manager.snapshot(paused).has_value());
    EXPECT_FALSE(std::filesystem::exists(path_from_utf8(paused_path)));
    EXPECT_FALSE(std::filesystem::exists(path_from_utf8(sidecar_for(paused_path))));

    expect_db_error(manager.remove(9999, false), DbErrorCode::not_found, "not found");
    expect_db_error(manager.pause(9999), DbErrorCode::not_found, "not found");
    manager.stop();
}

TEST(DownloadManagerTest, RemoveKeepsRowWhenFilesCannotBeDeleted) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "queue.db";
    const std::filesystem::path blocked = directory.path() / "blocked.bin";
    ASSERT_TRUE(std::filesystem::create_directories(blocked));
    write_file(utf8_path(blocked / "child"), "keeps the directory non-empty");
    const std::string blocked_utf8 = utf8_path(blocked);
    const std::string sidecar = sidecar_for(blocked_utf8);
    write_file(sidecar, "sidecar");

    ManagerOptions options = base_options(db_path);
    options.runner = [](const DownloadOptions&,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) { return DownloadSummary{}; };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id = require_enqueue(manager, make_new_job("blocked", blocked_utf8));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));

    expect_db_error(manager.remove(id, true), DbErrorCode::io, "delete job files");
    const auto kept = manager.snapshot(id);
    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(kept->job.state, DownloadState::completed);
    EXPECT_TRUE(std::filesystem::exists(path_from_utf8(sidecar)));

    std::unique_ptr<Database> reader;
    ASSERT_TRUE(Database::open(utf8_path(db_path), reader).ok());
    std::optional<DownloadJob> stored;
    ASSERT_TRUE(flowget::db::load_job(*reader, id, stored).ok());
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->state, DownloadState::completed);

    std::filesystem::remove(blocked / "child");
    std::filesystem::remove(blocked);
    require_ok(manager.remove(id, true));
    EXPECT_FALSE(manager.snapshot(id).has_value());
    EXPECT_FALSE(std::filesystem::exists(path_from_utf8(sidecar)));
    manager.stop();
}

TEST(DownloadManagerTest, TotalConnectionBudgetAppliesAtStartOnly) {
    TempDir directory;
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();

    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.max_concurrent = 4;
    options.default_connections = 8;
    options.total_connection_cap = 8;
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    for (int index = 0; index < 4; ++index) {
        require_enqueue(manager,
                        make_new_job("budget-" + std::to_string(index),
                                     utf8_path(directory.path() /
                                               ("budget-" + std::to_string(index) + ".bin"))));
    }
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 4; }));

    // cap / (running_before_start + 1): 8/1, 8/2, 8/3, 8/4 => 8, 4, 2, 2 (min at least 1).
    const std::vector<DownloadOptions> calls = stats->calls();
    ASSERT_EQ(calls.size(), std::size_t{4});
    std::map<std::string, int> connections_by_path;
    for (const DownloadOptions& call : calls) {
        connections_by_path[call.output_path] = call.connections;
    }
    EXPECT_EQ(connections_by_path[utf8_path(directory.path() / "budget-0.bin")], 8);
    EXPECT_EQ(connections_by_path[utf8_path(directory.path() / "budget-1.bin")], 4);
    EXPECT_EQ(connections_by_path[utf8_path(directory.path() / "budget-2.bin")], 2);
    EXPECT_EQ(connections_by_path[utf8_path(directory.path() / "budget-3.bin")], 2);
    for (const DownloadOptions& call : calls) {
        EXPECT_GE(call.connections, 1);
    }
    gate->permit(10);
    manager.stop();
}

TEST(DownloadManagerTest, SnapshotsExposeProgressAndDisappearAfterRemove) {
    TempDir directory;
    std::atomic<bool> progress_reported{false};
    std::atomic<bool> finish{false};
    ManagerOptions options = base_options(directory.path() / "queue.db");
    options.runner = [&](const DownloadOptions&,
                         const flowget::ProgressCallback& progress,
                         const std::atomic<bool>* cancel) -> DownloadSummary {
        progress(flowget::DownloadProgress{50, 100});
        progress_reported.store(true);
        while (!finish.load()) {
            if (cancel != nullptr && cancel->load()) {
                return cancelled_summary();
            }
            std::this_thread::sleep_for(1ms);
        }
        DownloadSummary summary;
        summary.bytes_written = 100;
        summary.http.response.content_length = 100;
        return summary;
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id = require_enqueue(
        manager, make_new_job("progress", utf8_path(directory.path() / "progress.bin")));
    ASSERT_TRUE(wait_until([&] { return progress_reported.load(); }));
    const auto running = manager.snapshot(id);
    ASSERT_TRUE(running.has_value());
    EXPECT_EQ(running->job.state, DownloadState::running);
    EXPECT_EQ(running->bytes_written, 50);
    EXPECT_EQ(running->total_bytes, 100);

    finish.store(true);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    const auto completed = manager.snapshot(id);
    ASSERT_TRUE(completed.has_value());
    EXPECT_EQ(completed->bytes_written, 100);
    EXPECT_EQ(completed->total_bytes, 100);
    const std::vector<JobSnapshot> listed = manager.list_snapshots();
    ASSERT_EQ(listed.size(), std::size_t{1});
    EXPECT_EQ(listed[0].job.id, id);

    require_ok(manager.remove(id, false));
    EXPECT_FALSE(manager.snapshot(id).has_value());
    EXPECT_TRUE(manager.list_snapshots().empty());
    manager.stop();
}

TEST(DownloadManagerTest, OptionsProviderFeedsRunnerAndManagerAddsDefaultLimiter) {
    TempDir directory;
    {
        auto provider_calls = std::make_shared<std::atomic<int>>(0);
        auto captured_calls = std::make_shared<std::atomic<int>>(0);
        std::mutex captured_mutex;
        std::vector<DownloadOptions> captured;
        ManagerOptions options = base_options(directory.path() / "provider.db");
        options.options_provider = [provider_calls](const DownloadJob& job) {
            provider_calls->fetch_add(1);
            DownloadOptions provided;
            provided.url = job.url;
            provided.output_path = job.output_path;
            provided.connections = 5;
            provided.user_agent = "Custom/1";
            return provided;
        };
        options.runner =
            [captured_calls, &captured_mutex, &captured](const DownloadOptions& call,
                                                         const flowget::ProgressCallback&,
                                                         const std::atomic<bool>*) {
                captured_calls->fetch_add(1);
                std::lock_guard lock(captured_mutex);
                captured.push_back(call);
                return DownloadSummary{};
            };
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        const std::string output = utf8_path(directory.path() / "provider.bin");
        const JobId id = require_enqueue(manager, make_new_job("provider", output));
        ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
        EXPECT_GE(provider_calls->load(), 1);
        ASSERT_EQ(captured_calls->load(), 1);
        std::lock_guard lock(captured_mutex);
        ASSERT_EQ(captured.size(), std::size_t{1});
        EXPECT_EQ(captured[0].url, "https://example.test/provider");
        EXPECT_EQ(captured[0].output_path, output);
        EXPECT_EQ(captured[0].connections, 5);
        EXPECT_EQ(captured[0].user_agent, "Custom/1");
        ASSERT_NE(captured[0].rate_limiter, nullptr);
        EXPECT_EQ(captured[0].rate_limiter->rate(), 0U);
        EXPECT_TRUE(captured[0].rate_limiter->unlimited());
        manager.stop();
    }
    {
        std::mutex captured_mutex;
        std::vector<DownloadOptions> captured;
        ManagerOptions options = base_options(directory.path() / "default-provider.db");
        options.default_connections = 6;
        options.runner = [&captured_mutex, &captured](const DownloadOptions& call,
                                                      const flowget::ProgressCallback&,
                                                      const std::atomic<bool>*) {
            std::lock_guard lock(captured_mutex);
            captured.push_back(call);
            return DownloadSummary{};
        };
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        const std::string output = utf8_path(directory.path() / "default.bin");
        const JobId id = require_enqueue(manager, make_new_job("default", output));
        ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
        std::lock_guard lock(captured_mutex);
        ASSERT_EQ(captured.size(), std::size_t{1});
        EXPECT_EQ(captured[0].url, "https://example.test/default");
        EXPECT_EQ(captured[0].output_path, output);
        EXPECT_EQ(captured[0].connections, 6);
        ASSERT_NE(captured[0].rate_limiter, nullptr);
        EXPECT_EQ(captured[0].rate_limiter->rate(), 0U);
        EXPECT_TRUE(captured[0].rate_limiter->unlimited());
        manager.stop();
    }
}

TEST(DownloadManagerTest, StressRandomCommandsStopAndKeepTransitionsValid) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "stress.db";
    constexpr int kWorkers = 8;
    constexpr int kCommandsPerWorker = 150;
    constexpr int kTotalCommands = kWorkers * kCommandsPerWorker;
    constexpr std::uint32_t kSeed = 0x5EED59C3u;

    struct SharedState {
        std::mutex mutex;
        std::vector<JobId> ids;
        std::map<JobId, DownloadState> last_state;
        std::vector<std::string> violations;
    };

    auto shared = std::make_shared<SharedState>();
    auto runner_calls = std::make_shared<std::atomic<std::uint32_t>>(0);
    std::atomic<int> command_count{0};
    std::atomic<int> sequence_counter{0};

    ManagerOptions options = base_options(db_path);
    options.max_concurrent = 4;
    options.runner = [runner_calls](const DownloadOptions& call,
                                    const flowget::ProgressCallback& progress,
                                    const std::atomic<bool>* cancel) -> DownloadSummary {
        const std::uint32_t call_index = runner_calls->fetch_add(1);
        const auto delay = std::chrono::microseconds{
            static_cast<std::int64_t>((static_cast<std::uint64_t>(call_index) * 7919u) % 1500u)};
        const auto deadline = std::chrono::steady_clock::now() + delay;
        progress(flowget::DownloadProgress{10, 100});
        while (std::chrono::steady_clock::now() < deadline) {
            if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
                return cancelled_summary();
            }
            std::this_thread::sleep_for(std::chrono::microseconds{100});
        }
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return cancelled_summary();
        }
        DownloadSummary summary;
        summary.bytes_written = 100;
        summary.http.response.content_length = 100;
        EXPECT_FALSE(call.output_path.empty());
        return summary;
    };

    auto manager_holder = std::make_unique<DownloadManager>(std::move(options));
    DownloadManager& manager = *manager_holder;
    require_ok(manager.start());

    std::vector<std::thread> workers;
    workers.reserve(kWorkers);
    for (int worker_index = 0; worker_index < kWorkers; ++worker_index) {
        workers.emplace_back([&, worker_index] {
            std::mt19937 rng(kSeed + static_cast<std::uint32_t>(worker_index) * 7919u);
            for (int step = 0; step < kCommandsPerWorker; ++step) {
                JobId target = 0;
                {
                    std::lock_guard lock(shared->mutex);
                    if (!shared->ids.empty()) {
                        const auto pick = static_cast<std::size_t>(rng()) % shared->ids.size();
                        target = shared->ids[pick];
                    }
                }
                const int op = static_cast<int>(rng() % 100u);
                if (target == 0 || op < 20) {
                    const int sequence = sequence_counter.fetch_add(1);
                    const std::string name = "stress-" + std::to_string(sequence);
                    NewJob job = make_new_job(name,
                                              utf8_path(directory.path() / (name + ".bin")),
                                              static_cast<int>(rng() % 5u));
                    JobId id = 0;
                    const DbResult result = manager.enqueue(job, id);
                    if (result.ok()) {
                        std::lock_guard lock(shared->mutex);
                        shared->ids.push_back(id);
                    }
                } else if (op < 40) {
                    static_cast<void>(manager.pause(target));
                } else if (op < 60) {
                    static_cast<void>(manager.resume(target));
                } else if (op < 80) {
                    static_cast<void>(manager.cancel(target, (rng() % 2u) == 0));
                } else if (op < 90) {
                    static_cast<void>(manager.remove(target, (rng() % 2u) == 0));
                } else {
                    static_cast<void>(manager.set_max_concurrent(1 + static_cast<int>(rng() % 6u)));
                }
                command_count.fetch_add(1);

                const std::vector<JobSnapshot> snapshots = manager.list_snapshots();
                std::lock_guard lock(shared->mutex);
                for (const JobSnapshot& snapshot : snapshots) {
                    const auto previous = shared->last_state.find(snapshot.job.id);
                    if (previous != shared->last_state.end() &&
                        previous->second != snapshot.job.state &&
                        !state_is_reachable(previous->second, snapshot.job.state)) {
                        shared->violations.push_back(
                            "job " + std::to_string(snapshot.job.id) + ": " +
                            flowget::download_state_name(previous->second) + " -> " +
                            flowget::download_state_name(snapshot.job.state));
                    }
                    shared->last_state[snapshot.job.id] = snapshot.job.state;
                }
            }
        });
    }
    for (std::thread& worker : workers) {
        worker.join();
    }
    EXPECT_EQ(command_count.load(), kTotalCommands);

    const auto stop_begin = std::chrono::steady_clock::now();
    auto stopped = std::make_shared<std::promise<void>>();
    std::future<void> stopped_future = stopped->get_future();
    std::thread stopper([&manager, stopped] {
        manager.stop();
        stopped->set_value();
    });
    const bool stopped_in_time =
        stopped_future.wait_for(std::chrono::seconds{5}) == std::future_status::ready;
    if (!stopped_in_time) {
        stopper.detach();
        static_cast<void>(manager_holder.release());
        FAIL() << "stop() did not return within 5 s (deadlock)";
    }
    stopper.join();
    const auto stop_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - stop_begin)
                             .count();
    EXPECT_LT(stop_ms, 2'000) << "stop() took " << stop_ms << " ms";
    EXPECT_FALSE(manager.is_running());

    for (const std::string& violation : shared->violations) {
        ADD_FAILURE() << violation;
    }
    const std::vector<JobSnapshot> final_snapshots = manager.list_snapshots();
    EXPECT_FALSE(final_snapshots.empty());

    std::unique_ptr<Database> raw;
    ASSERT_TRUE(Database::open(utf8_path(db_path), raw).ok());
    std::vector<DownloadJob> rows;
    require_ok(flowget::db::list_jobs(*raw, rows));
    EXPECT_GT(rows.size(), std::size_t{0});
    std::map<JobId, DownloadState> snapshot_states;
    for (const JobSnapshot& snapshot : final_snapshots) {
        snapshot_states[snapshot.job.id] = snapshot.job.state;
    }
    for (const DownloadJob& job : rows) {
        EXPECT_NE(job.state, DownloadState::running);
        const int state_value = static_cast<int>(job.state);
        EXPECT_GE(state_value, 0);
        EXPECT_LT(state_value, flowget::kDownloadStateCount);
        std::optional<DownloadJob> loaded;
        require_ok(flowget::db::load_job(*raw, job.id, loaded));
        ASSERT_TRUE(loaded.has_value());
        EXPECT_EQ(loaded->state, job.state);
        const auto snapshot = snapshot_states.find(job.id);
        ASSERT_NE(snapshot, snapshot_states.end());
        EXPECT_EQ(snapshot->second, job.state);
    }
}

TEST(DownloadManagerTest, EnqueuePersistsJobOptionsAndRejectsInvalidOnesAtomically) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "options.db";
    {
        ManagerOptions options = base_options(path);
        options.runner = [](const DownloadOptions&,
                            const flowget::ProgressCallback&,
                            const std::atomic<bool>*) { return DownloadSummary{}; };
        DownloadManager manager(std::move(options));
        require_ok(manager.start());

        NewJob job = make_new_job("with-options", utf8_path(directory.path() / "opts.bin"));
        job.options.user_agent = "Manager-UA/1";
        job.options.proxy = "http://proxy.test:8080";
        job.options.connections = 3;
        job.options.expected_sha256 = std::string(64, 'b');
        job.options.headers = {{"X-Token", "abc"}, {"Cookie", "session=1"}};
        const JobId id = require_enqueue(manager, job);
        ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
        manager.stop();
    }

    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);
    JobOptions loaded;
    const DbResult loaded_result = repository->load_job_options(1, loaded);
    ASSERT_TRUE(loaded_result.ok()) << loaded_result.error().message;
    EXPECT_EQ(loaded.user_agent, "Manager-UA/1");
    ASSERT_TRUE(loaded.proxy.has_value());
    EXPECT_EQ(*loaded.proxy, "http://proxy.test:8080");
    EXPECT_EQ(loaded.connections, 3);
    EXPECT_EQ(loaded.expected_sha256, std::string(64, 'b'));
    ASSERT_EQ(loaded.headers.size(), std::size_t{2});
    EXPECT_EQ(loaded.headers[0].first, "cookie");
    EXPECT_EQ(loaded.headers[0].second, "session=1");
    EXPECT_EQ(loaded.headers[1].first, "x-token");
    EXPECT_EQ(loaded.headers[1].second, "abc");

    // A rejected option set leaves neither a snapshot nor any job/option row behind.
    const std::filesystem::path invalid_path = directory.path() / "invalid-options.db";
    {
        ManagerOptions options = base_options(invalid_path);
        options.runner = [](const DownloadOptions&,
                            const flowget::ProgressCallback&,
                            const std::atomic<bool>*) { return DownloadSummary{}; };
        DownloadManager manager(std::move(options));
        require_ok(manager.start());
        NewJob invalid = make_new_job("bad", utf8_path(directory.path() / "bad.bin"));
        invalid.options.headers = {{"Content-Length", "5"}};
        JobId id = 99;
        const DbResult rejected = manager.enqueue(invalid, id);
        ASSERT_FALSE(rejected.ok());
        EXPECT_EQ(rejected.error().code, DbErrorCode::invalid_argument);
        EXPECT_EQ(id, 0);
        EXPECT_TRUE(manager.list_snapshots().empty());
        manager.stop();
    }
    const auto empty_repository = open_repository(invalid_path);
    ASSERT_NE(empty_repository, nullptr);
    std::vector<DownloadJob> jobs;
    ASSERT_TRUE(empty_repository->list(jobs).ok());
    EXPECT_TRUE(jobs.empty());
    JobOptions missing;
    const DbResult missing_options = empty_repository->load_job_options(1, missing);
    ASSERT_FALSE(missing_options.ok());
    EXPECT_EQ(missing_options.error().code, DbErrorCode::not_found);
}

} // namespace
