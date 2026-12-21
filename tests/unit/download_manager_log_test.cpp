// S9e Adim 5: manager events. Every state change emits one event on the manager thread through
// the shared LogRepository (log_events table); progress is never logged. These tests pin the
// lifecycle order, failed/completed payloads, masking, recovery count, settings events and the
// log.level / log.max_events settings loaded by start().

#include <flowget/db/database.h>
#include <flowget/db/download_repository.h>
#include <flowget/db/log_repository.h>
#include <flowget/db/settings_repository.h>
#include <flowget/download_manager.h>

#include "db_repository_support.h"
#include "download_manager_support.h"
#include "support/temp_dir.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadManager;
using flowget::DownloadState;
using flowget::DownloadSummary;
using flowget::JobUpdate;
using flowget::ManagerOptions;
using flowget::Schedule;
using flowget::db::Database;
using flowget::db::JobId;
using flowget::db::LogEvent;
using flowget::db::LogLevel;
using flowget::db::LogRepository;
using flowget::db::LogSettings;
using flowget::db::SettingsRepository;
using flowget::test::gated_runner;
using flowget::test::make_new_job;
using flowget::test::network_failure_summary;
using flowget::test::open_repository;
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

std::vector<LogEvent> read_events(const std::filesystem::path& db_path,
                                  std::optional<JobId> job_id = std::nullopt) {
    std::unique_ptr<Database> database;
    const flowget::db::DbResult opened = Database::open(utf8_path(db_path), database);
    EXPECT_TRUE(opened.ok()) << opened.error().message;
    if (!opened.ok()) {
        return {};
    }
    std::unique_ptr<LogRepository> logs;
    const flowget::db::DbResult created = LogRepository::create(*database, LogSettings{}, logs);
    EXPECT_TRUE(created.ok()) << created.error().message;
    if (!created.ok()) {
        return {};
    }
    std::vector<LogEvent> events;
    const flowget::db::DbResult listed = logs->list(1000, 0, job_id, events);
    EXPECT_TRUE(listed.ok()) << listed.error().message;
    return events;
}

std::vector<std::string> raw_log_messages(const std::filesystem::path& db_path) {
    std::unique_ptr<Database> database;
    const flowget::db::DbResult opened = Database::open(utf8_path(db_path), database);
    EXPECT_TRUE(opened.ok()) << opened.error().message;
    if (!opened.ok()) {
        return {};
    }
    flowget::db::Statement statement;
    const flowget::db::DbResult prepared =
        database->prepare("SELECT message FROM log_events ORDER BY id ASC", statement);
    EXPECT_TRUE(prepared.ok()) << prepared.error().message;
    std::vector<std::string> messages;
    while (statement.step() == flowget::db::StepOutcome::row) {
        messages.push_back(statement.column_text(0));
    }
    return messages;
}

void store_log_settings(const std::filesystem::path& db_path, const LogSettings& settings) {
    const auto repository = open_repository(db_path);
    ASSERT_NE(repository, nullptr);
    SettingsRepository store(repository->connection());
    require_ok(store.set_log_settings(settings));
}

DownloadSummary successful_summary(std::int64_t bytes) {
    DownloadSummary summary;
    summary.bytes_written = bytes;
    summary.http.response.content_length = bytes;
    return summary;
}

TEST(DownloadManagerLog, RecordsLifecycleEventsInOrderWithPayloads) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "logs.db";
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();

    ManagerOptions options = base_options(db_path);
    options.max_concurrent = 1;
    options.runner = gated_runner(stats, gate, {}, [](int, const flowget::DownloadOptions&) {
        return successful_summary(42);
    });
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id =
        require_enqueue(manager, make_new_job("life", utf8_path(directory.path() / "life.bin")));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 1; }));
    require_ok(manager.pause(id));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::paused));
    require_ok(manager.resume(id));
    ASSERT_TRUE(wait_until([&] { return stats->started_count() == 2; }));
    gate->permit(1);
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    manager.stop();

    const std::vector<LogEvent> events = read_events(db_path);
    ASSERT_EQ(events.size(), std::size_t{7});
    EXPECT_EQ(events[0].message, "recovery requeued 0 job(s)");
    EXPECT_FALSE(events[0].download_id.has_value());
    EXPECT_EQ(events[1].message, "job enqueued");
    EXPECT_EQ(events[2].message, "job started");
    EXPECT_EQ(events[3].message, "job paused");
    EXPECT_EQ(events[4].message, "job resumed");
    EXPECT_EQ(events[5].message, "job started");
    EXPECT_EQ(events[6].message.substr(0, 15), "job completed: ");
    EXPECT_NE(events[6].message.find("bytes=42"), std::string::npos) << events[6].message;
    EXPECT_NE(events[6].message.find("duration_ms="), std::string::npos) << events[6].message;
    for (std::size_t index = 1; index < events.size(); ++index) {
        ASSERT_TRUE(events[index].download_id.has_value()) << index;
        EXPECT_EQ(*events[index].download_id, id) << index;
        EXPECT_EQ(events[index].level, LogLevel::info) << index;
    }
    for (std::size_t index = 1; index < events.size(); ++index) {
        EXPECT_LE(events[index - 1].id, events[index].id);
    }
}

TEST(DownloadManagerLog, FailedEventCarriesErrorCodeAndMasksSecrets) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "failed.db";
    ManagerOptions options = base_options(db_path);
    options.runner = [](const flowget::DownloadOptions&,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) {
        return network_failure_summary(
            "GET http://user:S3CR3T-xyz@host.test/p?token=S3CR3T-xyz failed "
            "(Authorization: Bearer S3CR3T-xyz)");
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id = require_enqueue(
        manager, make_new_job("failed", utf8_path(directory.path() / "failed.bin")));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::failed));
    const std::optional<flowget::JobSnapshot> snapshot = manager.snapshot(id);
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_EQ(snapshot->job.state, DownloadState::failed);
    EXPECT_EQ(snapshot->job.error_message.find("S3CR3T-xyz"), std::string::npos);
    EXPECT_NE(snapshot->job.error_message.find("Authorization: ***"), std::string::npos)
        << snapshot->job.error_message;
    manager.stop();

    const std::vector<LogEvent> events = read_events(db_path);
    ASSERT_FALSE(events.empty());
    const LogEvent& failed = events.back();
    EXPECT_EQ(failed.level, LogLevel::error);
    ASSERT_TRUE(failed.download_id.has_value());
    EXPECT_EQ(*failed.download_id, id);
    EXPECT_NE(failed.message.find("job failed: code=network message="), std::string::npos)
        << failed.message;
    EXPECT_EQ(failed.message.find("S3CR3T-xyz"), std::string::npos) << failed.message;
    EXPECT_EQ(failed.message.find("Bearer"), std::string::npos) << failed.message;
    EXPECT_NE(failed.message.find("token=***"), std::string::npos) << failed.message;
    EXPECT_NE(failed.message.find("Authorization: ***"), std::string::npos) << failed.message;
    for (const std::string& stored : raw_log_messages(db_path)) {
        EXPECT_EQ(stored.find("S3CR3T-xyz"), std::string::npos) << stored;
    }

    std::unique_ptr<Database> database;
    const flowget::db::DbResult opened = Database::open(utf8_path(db_path), database);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    flowget::db::Statement statement;
    const flowget::db::DbResult prepared =
        database->prepare("SELECT error_message FROM downloads ORDER BY id ASC", statement);
    ASSERT_TRUE(prepared.ok()) << prepared.error().message;
    bool saw_row = false;
    while (statement.step() == flowget::db::StepOutcome::row) {
        saw_row = true;
        const std::string stored = statement.column_text(0);
        EXPECT_EQ(stored.find("S3CR3T-xyz"), std::string::npos) << stored;
        EXPECT_NE(stored.find("Authorization: ***"), std::string::npos) << stored;
    }
    EXPECT_TRUE(saw_row);
}

TEST(DownloadManagerLog, RunnerExceptionMasksSensitiveHeadersInSnapshotAndEvent) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "exception.db";
    ManagerOptions options = base_options(db_path);
    options.runner = [](const flowget::DownloadOptions&,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) -> DownloadSummary {
        throw std::runtime_error(
            "runner failed (Authorization: Bearer S3CR3T-xyz; Cookie: sid=S3CR3T-xyz)");
    };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id = require_enqueue(
        manager, make_new_job("exception", utf8_path(directory.path() / "exception.bin")));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::failed));
    const std::optional<flowget::JobSnapshot> snapshot = manager.snapshot(id);
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_EQ(snapshot->job.error_code, flowget::ErrorCode::internal);
    EXPECT_EQ(snapshot->job.error_message.find("S3CR3T-xyz"), std::string::npos)
        << snapshot->job.error_message;
    EXPECT_EQ(snapshot->job.error_message.find("Bearer"), std::string::npos)
        << snapshot->job.error_message;
    EXPECT_NE(snapshot->job.error_message.find("Authorization: ***"), std::string::npos)
        << snapshot->job.error_message;
    manager.stop();

    const std::vector<LogEvent> events = read_events(db_path);
    ASSERT_FALSE(events.empty());
    bool saw_failed = false;
    for (const LogEvent& event : events) {
        EXPECT_EQ(event.message.find("S3CR3T-xyz"), std::string::npos) << event.message;
        EXPECT_EQ(event.message.find("Bearer"), std::string::npos) << event.message;
        if (event.message.find("job failed: code=internal") != std::string::npos) {
            saw_failed = true;
            EXPECT_NE(event.message.find("Authorization: ***"), std::string::npos) << event.message;
        }
    }
    EXPECT_TRUE(saw_failed);
    for (const std::string& stored : raw_log_messages(db_path)) {
        EXPECT_EQ(stored.find("S3CR3T-xyz"), std::string::npos) << stored;
    }

    std::unique_ptr<Database> database;
    const flowget::db::DbResult opened = Database::open(utf8_path(db_path), database);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    flowget::db::Statement statement;
    const flowget::db::DbResult prepared =
        database->prepare("SELECT error_message FROM downloads ORDER BY id ASC", statement);
    ASSERT_TRUE(prepared.ok()) << prepared.error().message;
    bool saw_row = false;
    while (statement.step() == flowget::db::StepOutcome::row) {
        saw_row = true;
        const std::string stored = statement.column_text(0);
        EXPECT_EQ(stored.find("S3CR3T-xyz"), std::string::npos) << stored;
        EXPECT_NE(stored.find("Authorization: ***"), std::string::npos) << stored;
    }
    EXPECT_TRUE(saw_row);
}

TEST(DownloadManagerLog, RemoveLogsRemovedEventAndKeepsHistoryWithNullJobId) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "remove.db";
    ManagerOptions options = base_options(db_path);
    options.runner = [](const flowget::DownloadOptions&,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) { return successful_summary(3); };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    const JobId id =
        require_enqueue(manager, make_new_job("gone", utf8_path(directory.path() / "gone.bin")));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    require_ok(manager.remove(id));
    manager.stop();

    const std::vector<LogEvent> events = read_events(db_path);
    ASSERT_EQ(events.size(), std::size_t{5});
    EXPECT_EQ(events[0].message, "recovery requeued 0 job(s)");
    EXPECT_EQ(events[1].message, "job enqueued");
    EXPECT_EQ(events[2].message, "job started");
    EXPECT_NE(events[3].message.find("job completed: "), std::string::npos);
    EXPECT_EQ(events[4].message, "job removed: id=" + std::to_string(id));
    for (std::size_t index = 1; index < events.size(); ++index) {
        EXPECT_FALSE(events[index].download_id.has_value()) << index;
    }
    EXPECT_EQ(events[4].level, LogLevel::info);
}

TEST(DownloadManagerLog, StartupRecoveryLogsRequeuedCount) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "recovery.db";
    {
        const auto repository = open_repository(db_path);
        ASSERT_NE(repository, nullptr);
        for (int index = 0; index < 2; ++index) {
            const JobId id = flowget::test::enqueue_job(
                *repository,
                100 + index,
                make_new_job(
                    "crashed-" + std::to_string(index),
                    utf8_path(directory.path() / ("crashed-" + std::to_string(index) + ".bin"))));
            JobUpdate running;
            running.id = id;
            running.state = DownloadState::running;
            running.updated_at_ms = 110 + index;
            require_ok(repository->update(running));
        }
    }
    auto stats = std::make_shared<RunnerStats>();
    auto gate = std::make_shared<RunnerGate>();
    ManagerOptions options = base_options(db_path);
    options.max_concurrent = 1;
    options.runner = gated_runner(stats, gate);
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    manager.stop();

    const std::vector<LogEvent> events = read_events(db_path);
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events[0].message, "recovery requeued 2 job(s)");
    EXPECT_EQ(events[0].level, LogLevel::info);
    EXPECT_FALSE(events[0].download_id.has_value());
}

TEST(DownloadManagerLog, QueueScheduleAndRateChangesLogEvents) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "settings-events.db";
    ManagerOptions options = base_options(db_path);
    options.runner = [](const flowget::DownloadOptions&,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) { return successful_summary(0); };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    require_ok(manager.set_queue_paused(true));
    require_ok(manager.set_queue_paused(false));
    Schedule schedule;
    schedule.enabled = false;
    schedule.start_min = 60;
    schedule.end_min = 120;
    schedule.days_mask = 31;
    require_ok(manager.set_schedule(schedule));
    require_ok(manager.set_global_rate(12345));
    const JobId id =
        require_enqueue(manager, make_new_job("rates", utf8_path(directory.path() / "rates.bin")));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::completed));
    require_ok(manager.set_job_rate(id, 678));
    manager.stop();

    const std::vector<LogEvent> events = read_events(db_path);
    ASSERT_EQ(events.size(), std::size_t{9});
    EXPECT_EQ(events[0].message, "recovery requeued 0 job(s)");
    EXPECT_EQ(events[1].message, "queue paused");
    EXPECT_EQ(events[2].message, "queue resumed");
    EXPECT_EQ(events[3].message,
              "schedule changed: enabled=0 start_min=60 end_min=120 days_mask=31");
    EXPECT_EQ(events[4].message, "global rate changed: bps=12345");
    EXPECT_EQ(events[5].message, "job enqueued");
    EXPECT_EQ(events[6].message, "job started");
    EXPECT_EQ(events[7].message.substr(0, 15), "job completed: ");
    EXPECT_EQ(events[8].message, "job rate changed: bps=678");
    for (std::size_t index = 0; index <= 4; ++index) {
        EXPECT_FALSE(events[index].download_id.has_value()) << index;
    }
    for (std::size_t index = 5; index <= 8; ++index) {
        ASSERT_TRUE(events[index].download_id.has_value()) << index;
        EXPECT_EQ(*events[index].download_id, id) << index;
    }
}

TEST(DownloadManagerLog, LogLevelSettingFiltersInfoEvents) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "level.db";
    LogSettings settings;
    settings.level = static_cast<int>(LogLevel::error);
    store_log_settings(db_path, settings);

    ManagerOptions options = base_options(db_path);
    options.runner = [](const flowget::DownloadOptions&,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) { return network_failure_summary("boom"); };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());
    const JobId id =
        require_enqueue(manager, make_new_job("level", utf8_path(directory.path() / "level.bin")));
    ASSERT_TRUE(wait_state(manager, id, DownloadState::failed));
    manager.stop();

    const std::vector<LogEvent> events = read_events(db_path);
    ASSERT_EQ(events.size(), std::size_t{1});
    EXPECT_EQ(events[0].level, LogLevel::error);
    EXPECT_NE(events[0].message.find("job failed: code=network"), std::string::npos)
        << events[0].message;
}

TEST(DownloadManagerLog, ManagerHonorsLogMaxEventsSetting) {
    TempDir directory;
    const std::filesystem::path db_path = directory.path() / "cap.db";
    LogSettings settings;
    settings.max_events = 100;
    store_log_settings(db_path, settings);

    ManagerOptions options = base_options(db_path);
    options.runner = [](const flowget::DownloadOptions&,
                        const flowget::ProgressCallback&,
                        const std::atomic<bool>*) { return successful_summary(1); };
    DownloadManager manager(std::move(options));
    require_ok(manager.start());

    for (int index = 0; index < 40; ++index) {
        const std::string name = "cap-" + std::to_string(index);
        const JobId id = require_enqueue(
            manager, make_new_job(name, utf8_path(directory.path() / (name + ".bin"))));
        ASSERT_TRUE(wait_state(manager, id, DownloadState::completed)) << name;
    }
    manager.stop();

    const std::vector<LogEvent> events = read_events(db_path);
    EXPECT_LE(events.size(), std::size_t{100});
    ASSERT_FALSE(events.empty());
    EXPECT_NE(events.back().message.find("job completed: "), std::string::npos)
        << events.back().message;
}

} // namespace
