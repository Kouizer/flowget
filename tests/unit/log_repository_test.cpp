// S9e Adim 5: LogRepository on the existing log_events table. The writer shares the single
// DownloadRepository connection (ADR-0003); these tests pin level filtering, message masking and
// truncation, bulk rotation with an in-memory counter, listing and the ON DELETE SET NULL link.

#include <flowget/db/download_repository.h>
#include <flowget/db/log_repository.h>
#include <flowget/db/settings_repository.h>

#include "db_repository_support.h"
#include "support/temp_dir.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::DownloadRepository;
using flowget::db::JobId;
using flowget::db::LogEvent;
using flowget::db::LogLevel;
using flowget::db::LogRepository;
using flowget::db::LogSettings;
using flowget::test::db_to_utf8;
using flowget::test::require_job;
using flowget::test::TempDir;

std::unique_ptr<LogRepository> open_logs(Database& database, LogSettings settings = {}) {
    std::unique_ptr<LogRepository> logs;
    const DbResult result = LogRepository::create(database, settings, logs);
    EXPECT_TRUE(result.ok()) << flowget::db::db_error_code_name(result.error().code) << ": "
                             << result.error().message;
    return logs;
}

std::int64_t raw_event_count(Database& database) {
    flowget::db::Statement statement;
    const DbResult prepared = database.prepare("SELECT COUNT(*) FROM log_events", statement);
    EXPECT_TRUE(prepared.ok()) << prepared.error().message;
    EXPECT_EQ(statement.step(), flowget::db::StepOutcome::row);
    return statement.column_int64(0);
}

std::vector<std::string> raw_messages(Database& database) {
    std::vector<std::string> messages;
    flowget::db::Statement statement;
    const DbResult prepared =
        database.prepare("SELECT message FROM log_events ORDER BY id ASC", statement);
    EXPECT_TRUE(prepared.ok()) << prepared.error().message;
    while (statement.step() == flowget::db::StepOutcome::row) {
        messages.push_back(statement.column_text(0));
    }
    return messages;
}

std::vector<LogEvent> list_all(LogRepository& logs, JobId after_id = 0) {
    std::vector<LogEvent> events;
    const DbResult result =
        logs.list(flowget::db::kLogListMaxLimit, after_id, std::nullopt, events);
    EXPECT_TRUE(result.ok()) << result.error().message;
    return events;
}

std::int64_t seed_log_rows(Database& database, std::int64_t count, std::string_view message) {
    flowget::db::Transaction transaction;
    EXPECT_TRUE(database.begin(transaction).ok());
    flowget::db::Statement insert;
    const DbResult prepared = database.prepare(
        "INSERT INTO log_events (ts, level, download_id, message) VALUES (?, 2, NULL, ?)", insert);
    EXPECT_TRUE(prepared.ok()) << prepared.error().message;
    for (std::int64_t index = 0; index < count; ++index) {
        EXPECT_TRUE(insert.bind_int64(1, index).ok());
        EXPECT_TRUE(insert.bind_text(2, message).ok());
        EXPECT_EQ(insert.step(), flowget::db::StepOutcome::done);
        EXPECT_TRUE(insert.reset().ok());
    }
    EXPECT_TRUE(transaction.commit().ok());
    return count;
}

TEST(LogRepository, LevelNamesAndParsingCoverTheWholeRange) {
    using flowget::db::log_level_from_int;
    using flowget::db::log_level_name;
    EXPECT_STREQ(log_level_name(LogLevel::trace), "trace");
    EXPECT_STREQ(log_level_name(LogLevel::debug), "debug");
    EXPECT_STREQ(log_level_name(LogLevel::info), "info");
    EXPECT_STREQ(log_level_name(LogLevel::warn), "warn");
    EXPECT_STREQ(log_level_name(LogLevel::error), "error");
    for (int value = 0; value <= 4; ++value) {
        const auto parsed = log_level_from_int(value);
        ASSERT_TRUE(parsed.has_value());
        EXPECT_EQ(static_cast<int>(*parsed), value);
    }
    EXPECT_FALSE(log_level_from_int(-1).has_value());
    EXPECT_FALSE(log_level_from_int(5).has_value());
}

TEST(LogRepository, AppendAndListRoundTripInAscendingIdOrder) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    flowget::NewJob job;
    job.url = "https://example.test/job.bin";
    job.output_path = db_to_utf8(directory.path() / "job.bin");
    const JobId job_id = flowget::test::enqueue_job(*repository, 500, job);
    ASSERT_GT(job_id, 0);

    ASSERT_TRUE(logs->append(1000, LogLevel::info, std::nullopt, "queue event").ok());
    ASSERT_TRUE(logs->append(2000, LogLevel::warn, job_id, "job event").ok());

    const std::vector<LogEvent> events = list_all(*logs);
    ASSERT_EQ(events.size(), std::size_t{2});
    EXPECT_EQ(events[0].ts_ms, 1000);
    EXPECT_EQ(events[0].level, LogLevel::info);
    EXPECT_FALSE(events[0].download_id.has_value());
    EXPECT_EQ(events[0].message, "queue event");
    EXPECT_EQ(events[1].ts_ms, 2000);
    EXPECT_EQ(events[1].level, LogLevel::warn);
    ASSERT_TRUE(events[1].download_id.has_value());
    EXPECT_EQ(*events[1].download_id, job_id);
    EXPECT_EQ(events[1].message, "job event");
    EXPECT_LT(events[0].id, events[1].id);

    // The event is stored on the shared writer connection, readable by an independent connection.
    const auto reader = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(reader, nullptr);
    EXPECT_EQ(raw_messages(reader->connection()).size(), std::size_t{2});
}

TEST(LogRepository, LevelFilterSkipsEventsBelowTheConfiguredThreshold) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    LogSettings settings;
    settings.level = 3;
    const auto logs = open_logs(repository->connection(), settings);
    ASSERT_NE(logs, nullptr);

    ASSERT_TRUE(logs->append(1, LogLevel::trace, std::nullopt, "trace").ok());
    ASSERT_TRUE(logs->append(2, LogLevel::debug, std::nullopt, "debug").ok());
    ASSERT_TRUE(logs->append(3, LogLevel::info, std::nullopt, "info").ok());
    ASSERT_TRUE(logs->append(4, LogLevel::warn, std::nullopt, "warn").ok());
    ASSERT_TRUE(logs->append(5, LogLevel::error, std::nullopt, "error").ok());

    const std::vector<LogEvent> events = list_all(*logs);
    ASSERT_EQ(events.size(), std::size_t{2});
    EXPECT_EQ(events[0].level, LogLevel::warn);
    EXPECT_EQ(events[0].message, "warn");
    EXPECT_EQ(events[1].level, LogLevel::error);
    EXPECT_EQ(events[1].message, "error");
    EXPECT_EQ(raw_event_count(repository->connection()), 2);
}

TEST(LogRepository, MasksUrlSecretsAndSensitiveHeadersBeforeWriting) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    ASSERT_TRUE(logs->append(10,
                             LogLevel::error,
                             std::nullopt,
                             "GET https://user:S3CR3T-xyz@host.test/p?token=S3CR3T-xyz&id=1 failed "
                             "(Authorization: Bearer S3CR3T-xyz; Cookie: sid=S3CR3T-xyz)")
                    .ok());
    ASSERT_TRUE(logs->append(11,
                             LogLevel::warn,
                             std::nullopt,
                             "retry after 1 s; X-Request-Id: keep-me; "
                             "X-Api-Key: S3CR3T-xyz")
                    .ok());

    const std::vector<LogEvent> events = list_all(*logs);
    ASSERT_EQ(events.size(), std::size_t{2});
    // Header values are masked to the end of the line, so a credential cannot survive a ';' or ')'.
    EXPECT_EQ(events[0].message,
              "GET https://***@host.test/p?token=***&id=*** failed (Authorization: ***");
    EXPECT_EQ(events[1].message, "retry after 1 s; X-Request-Id: keep-me; X-Api-Key: ***");

    for (const std::string& stored : raw_messages(repository->connection())) {
        EXPECT_EQ(stored.find("S3CR3T-xyz"), std::string::npos) << stored;
        EXPECT_EQ(stored.find("user:"), std::string::npos) << stored;
        EXPECT_EQ(stored.find("Bearer"), std::string::npos) << stored;
    }
    EXPECT_EQ(events[0].message.find("S3CR3T-xyz"), std::string::npos);
    EXPECT_EQ(events[1].message.find("S3CR3T-xyz"), std::string::npos);
}

TEST(LogRepository, TruncatesLongMessagesToTwoKiBWithATrailingEllipsis) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    const std::string exact(flowget::db::kLogMessageMaxBytes, 'a');
    const std::string long_ascii(flowget::db::kLogMessageMaxBytes + 500, 'b');
    // Two-byte 'ş' repeated so the cut must not split a code point.
    std::string long_utf8;
    for (int index = 0; index < 3000; ++index) {
        long_utf8 += "\xC5\x9F";
    }
    ASSERT_TRUE(logs->append(1, LogLevel::info, std::nullopt, exact).ok());
    ASSERT_TRUE(logs->append(2, LogLevel::info, std::nullopt, long_ascii).ok());
    ASSERT_TRUE(logs->append(3, LogLevel::info, std::nullopt, long_utf8).ok());

    const std::vector<LogEvent> events = list_all(*logs);
    ASSERT_EQ(events.size(), std::size_t{3});
    EXPECT_EQ(events[0].message, exact);
    ASSERT_LE(events[1].message.size(), flowget::db::kLogMessageMaxBytes);
    EXPECT_TRUE(events[1].message.ends_with("\xE2\x80\xA6"));
    ASSERT_LE(events[2].message.size(), flowget::db::kLogMessageMaxBytes);
    EXPECT_TRUE(events[2].message.ends_with("\xE2\x80\xA6"));
    // Every byte in the stored UTF-8 keeps whole 2-byte pairs before the ellipsis.
    const std::string body = events[2].message.substr(0, events[2].message.size() - 3);
    ASSERT_EQ(body.size() % 2, std::size_t{0});
    for (std::size_t index = 0; index + 1 < body.size(); index += 2) {
        EXPECT_EQ(body[index], '\xC5');
        EXPECT_EQ(static_cast<unsigned char>(body[index + 1]), 0x9Fu);
    }
}

TEST(LogRepository, RotationDeletesTheOldestEventsInBulkAtMaxEvents) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    LogSettings settings;
    settings.max_events = 100;
    const auto logs = open_logs(repository->connection(), settings);
    ASSERT_NE(logs, nullptr);

    for (int index = 0; index < 250; ++index) {
        ASSERT_TRUE(
            logs->append(index, LogLevel::info, std::nullopt, "event-" + std::to_string(index))
                .ok());
        const std::int64_t count = raw_event_count(repository->connection());
        ASSERT_LE(count, 100) << "after append " << index;
    }

    const std::vector<LogEvent> events = list_all(*logs);
    ASSERT_LE(events.size(), std::size_t{100});
    ASSERT_FALSE(events.empty());
    // The newest event survives and the oldest ones are gone.
    EXPECT_EQ(events.back().message, "event-249");
    EXPECT_EQ(events.front().message.find("event-0"), std::string::npos);
    EXPECT_GT(events.front().ts_ms, 0);
    // Bulk deletion left headroom instead of trimming one row per write: the last append cannot
    // leave the table at exactly the cap with the previous one above it.
    EXPECT_EQ(raw_event_count(repository->connection()), static_cast<std::int64_t>(events.size()));
}

TEST(LogRepository, RotationAtTheDefaultCapKeepsTheNewestEvents) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    // Seed the equivalent of 10 000 earlier events in one transaction, then append 500: 10 500
    // events have passed through the log while the default cap of 10 000 stays in force.
    ASSERT_EQ(seed_log_rows(repository->connection(), 10000, "seed"), 10000);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    for (int index = 0; index < 500; ++index) {
        ASSERT_TRUE(
            logs->append(index, LogLevel::info, std::nullopt, "fresh-" + std::to_string(index))
                .ok());
    }
    const std::int64_t count = raw_event_count(repository->connection());
    EXPECT_LE(count, 10000);
    EXPECT_GT(count, 0);
    const std::vector<LogEvent> newest = list_all(*logs, 10000);
    ASSERT_EQ(newest.size(), std::size_t{500});
    for (int index = 0; index < 500; ++index) {
        EXPECT_EQ(newest[static_cast<std::size_t>(index)].message,
                  "fresh-" + std::to_string(index));
    }
    const std::vector<std::string> stored = raw_messages(repository->connection());
    ASSERT_FALSE(stored.empty());
    // The oldest seed rows were removed in bulk; the newest seed and every fresh event remain.
    EXPECT_NE(stored.front(), "seed-0");
    EXPECT_EQ(stored.back(), "fresh-499");
}

TEST(LogRepository, CounterSurvivesReopenSoRotationStaysAtTheCap) {
    TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    {
        const auto repository = flowget::test::open_repository(path);
        ASSERT_NE(repository, nullptr);
        LogSettings settings;
        settings.max_events = 100;
        const auto logs = open_logs(repository->connection(), settings);
        ASSERT_NE(logs, nullptr);
        for (int index = 0; index < 150; ++index) {
            ASSERT_TRUE(
                logs->append(index, LogLevel::info, std::nullopt, "first-" + std::to_string(index))
                    .ok());
        }
        EXPECT_LE(raw_event_count(repository->connection()), 100);
    }
    {
        const auto repository = flowget::test::open_repository(path);
        ASSERT_NE(repository, nullptr);
        LogSettings settings;
        settings.max_events = 100;
        // The fresh LogRepository counts the rows that already exist; appending past the cap must
        // rotate immediately rather than trusting a zeroed in-memory counter.
        const auto logs = open_logs(repository->connection(), settings);
        ASSERT_NE(logs, nullptr);
        for (int index = 0; index < 20; ++index) {
            ASSERT_TRUE(logs->append(1000 + index,
                                     LogLevel::info,
                                     std::nullopt,
                                     "second-" + std::to_string(index))
                            .ok());
            EXPECT_LE(raw_event_count(repository->connection()), 100);
        }
        EXPECT_EQ(list_all(*logs).back().message, "second-19");
    }
}

TEST(LogRepository, ListPaginatesAndFiltersByJob) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    flowget::NewJob first;
    first.url = "https://example.test/first.bin";
    first.output_path = db_to_utf8(directory.path() / "first.bin");
    const JobId job_a = flowget::test::enqueue_job(*repository, 10, first);
    flowget::NewJob second;
    second.url = "https://example.test/second.bin";
    second.output_path = db_to_utf8(directory.path() / "second.bin");
    const JobId job_b = flowget::test::enqueue_job(*repository, 11, second);
    ASSERT_GT(job_a, 0);
    ASSERT_NE(job_a, job_b);

    ASSERT_TRUE(logs->append(1, LogLevel::info, std::nullopt, "queue").ok());
    ASSERT_TRUE(logs->append(2, LogLevel::info, job_a, "job-a1").ok());
    ASSERT_TRUE(logs->append(3, LogLevel::info, job_b, "job-b").ok());
    ASSERT_TRUE(logs->append(4, LogLevel::info, job_a, "job-a2").ok());

    std::vector<LogEvent> page;
    ASSERT_TRUE(logs->list(2, 0, std::nullopt, page).ok());
    ASSERT_EQ(page.size(), std::size_t{2});
    EXPECT_EQ(page[0].message, "queue");
    EXPECT_EQ(page[1].message, "job-a1");
    const JobId last_seen = page.back().id;

    ASSERT_TRUE(logs->list(2, last_seen, std::nullopt, page).ok());
    ASSERT_EQ(page.size(), std::size_t{2});
    EXPECT_EQ(page[0].message, "job-b");
    EXPECT_EQ(page[1].message, "job-a2");

    ASSERT_TRUE(logs->list(10, 0, job_a, page).ok());
    ASSERT_EQ(page.size(), std::size_t{2});
    EXPECT_EQ(page[0].message, "job-a1");
    EXPECT_EQ(page[1].message, "job-a2");

    // Filters apply after after_id.
    ASSERT_TRUE(logs->list(10, page[0].id, job_a, page).ok());
    ASSERT_EQ(page.size(), std::size_t{1});
    EXPECT_EQ(page[0].message, "job-a2");
}

TEST(LogRepository, ListRejectsInvalidLimitAndNegativeAfterId) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    std::vector<LogEvent> out;
    EXPECT_EQ(logs->list(0, 0, std::nullopt, out).error().code, DbErrorCode::invalid_argument);
    EXPECT_EQ(logs->list(flowget::db::kLogListMaxLimit + 1, 0, std::nullopt, out).error().code,
              DbErrorCode::invalid_argument);
    EXPECT_EQ(logs->list(10, -1, std::nullopt, out).error().code, DbErrorCode::invalid_argument);
    EXPECT_TRUE(out.empty());
}

TEST(LogRepository, CreateRejectsInvalidSettingsAndClosedDatabase) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    std::unique_ptr<LogRepository> logs;
    LogSettings invalid_level;
    invalid_level.level = 5;
    EXPECT_EQ(LogRepository::create(repository->connection(), invalid_level, logs).error().code,
              DbErrorCode::invalid_argument);
    EXPECT_EQ(logs, nullptr);

    LogSettings invalid_cap;
    invalid_cap.max_events = 99;
    EXPECT_EQ(LogRepository::create(repository->connection(), invalid_cap, logs).error().code,
              DbErrorCode::invalid_argument);
    EXPECT_EQ(logs, nullptr);

    Database closed;
    EXPECT_EQ(LogRepository::create(closed, LogSettings{}, logs).error().code,
              DbErrorCode::internal);
    EXPECT_EQ(logs, nullptr);
}

TEST(LogRepository, CorruptStoredLevelReadsAsCorrupt) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    ASSERT_TRUE(logs->append(1, LogLevel::info, std::nullopt, "good").ok());
    ASSERT_TRUE(repository->connection()
                    .execute("INSERT INTO log_events (ts, level, download_id, message) "
                             "VALUES (2, 9, NULL, 'bad level')")
                    .ok());
    std::vector<LogEvent> events;
    const DbResult result = logs->list(10, 0, std::nullopt, events);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::corrupt);
    EXPECT_TRUE(events.empty());
}

TEST(LogRepository, DeletedJobEventsRemainWithNullDownloadId) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    flowget::NewJob job;
    job.url = "https://example.test/file.bin";
    job.output_path = db_to_utf8(directory.path() / "file.bin");
    const JobId id = flowget::test::enqueue_job(*repository, 10, job);
    ASSERT_GT(id, 0);
    ASSERT_TRUE(logs->append(20, LogLevel::info, id, "job event").ok());
    ASSERT_TRUE(logs->append(21, LogLevel::info, std::nullopt, "queue event").ok());

    ASSERT_TRUE(repository->remove(id).ok());
    const std::vector<LogEvent> events = list_all(*logs);
    ASSERT_EQ(events.size(), std::size_t{2});
    EXPECT_FALSE(events[0].download_id.has_value());
    EXPECT_EQ(events[0].message, "job event");
    EXPECT_FALSE(events[1].download_id.has_value());

    std::vector<LogEvent> filtered;
    ASSERT_TRUE(logs->list(10, 0, id, filtered).ok());
    EXPECT_TRUE(filtered.empty());
}

TEST(LogRepository, AppendForAMissingJobFailsAndLeavesNoRow) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    const DbResult result = logs->append(1, LogLevel::info, JobId{999}, "orphan");
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::constraint);
    EXPECT_EQ(raw_event_count(repository->connection()), 0);
}

TEST(LogRepository, AppendAfterJobInsertKeepsTheJobLink) {
    TempDir directory;
    const auto repository = flowget::test::open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const auto logs = open_logs(repository->connection());
    ASSERT_NE(logs, nullptr);

    flowget::NewJob job;
    job.url = "https://example.test/file.bin";
    job.output_path = db_to_utf8(directory.path() / "file.bin");
    const JobId id = flowget::test::enqueue_job(*repository, 10, job);
    ASSERT_TRUE(logs->append(20, LogLevel::info, id, "linked").ok());
    const auto stored = require_job(*repository, id);

    const std::vector<LogEvent> events = list_all(*logs);
    ASSERT_EQ(events.size(), std::size_t{1});
    ASSERT_TRUE(events[0].download_id.has_value());
    EXPECT_EQ(*events[0].download_id, id);
    EXPECT_EQ(stored.state, flowget::DownloadState::queued);
}

} // namespace
