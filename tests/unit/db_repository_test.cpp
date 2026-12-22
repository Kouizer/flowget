#include <flowget/db/download_repository.h>
#include <flowget/download.h>
#include <flowget/error.h>

#include "db_repository_support.h"
#include "support/temp_dir.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {

using namespace std::chrono_literals;
using flowget::DownloadJob;
using flowget::DownloadState;
using flowget::DownloadSummary;
using flowget::ErrorCode;
using flowget::HttpError;
using flowget::JobOptions;
using flowget::JobUpdate;
using flowget::NewJob;
using flowget::db::Database;
using flowget::db::DbErrorCode;
using flowget::db::DbResult;
using flowget::db::DownloadBatch;
using flowget::db::DownloadRepository;
using flowget::db::JobId;
using flowget::db::OpenOptions;
using flowget::db::Statement;
using flowget::db::StepOutcome;
using flowget::db::Transaction;
using flowget::test::db_to_utf8;
using flowget::test::enqueue_job;
using flowget::test::open_repository;
using flowget::test::require_job;

NewJob make_job(const std::string& name, int priority = 0) {
    return NewJob{"https://example.test/" + name, "out/" + name + ".bin", priority};
}

std::int64_t scalar_int(Database& database, std::string_view sql) {
    Statement statement;
    const DbResult prepared = database.prepare(sql, statement);
    EXPECT_TRUE(prepared.ok()) << prepared.error().message;
    if (!prepared.ok() || statement.step() != StepOutcome::row) {
        return -1;
    }
    return statement.column_int64(0);
}

JobUpdate ok_update(JobId id, DownloadState state, std::int64_t now_ms) {
    JobUpdate update;
    update.id = id;
    update.state = state;
    update.updated_at_ms = now_ms;
    return update;
}

TEST(DownloadRepository, EnqueuePersistsAndListsInPriorityOrder) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    std::vector<NewJob> jobs = {make_job("low", 0), make_job("high-a", 5), make_job("high-b", 5)};
    std::vector<JobId> ids;
    const DbResult result = repository->enqueue_many(100, jobs, ids);
    ASSERT_TRUE(result.ok()) << result.error().message;
    ASSERT_EQ(ids.size(), std::size_t{3});
    EXPECT_EQ(ids[0], 1);
    EXPECT_EQ(ids[1], 2);
    EXPECT_EQ(ids[2], 3);

    const DownloadJob high_a = require_job(*repository, ids[1]);
    EXPECT_EQ(high_a.id, ids[1]);
    EXPECT_EQ(high_a.url, jobs[1].url);
    EXPECT_EQ(high_a.output_path, jobs[1].output_path);
    EXPECT_EQ(high_a.state, DownloadState::queued);
    EXPECT_EQ(high_a.priority, 5);
    EXPECT_EQ(high_a.created_at_ms, 100);
    EXPECT_EQ(high_a.updated_at_ms, 100);
    EXPECT_EQ(high_a.error_code, ErrorCode::ok);
    EXPECT_TRUE(high_a.error_message.empty());

    std::vector<DownloadJob> listed;
    ASSERT_TRUE(repository->list(listed).ok());
    ASSERT_EQ(listed.size(), std::size_t{3});
    // Same priority and timestamp: id breaks the tie, so high-a precedes high-b.
    EXPECT_EQ(listed[0].id, ids[1]);
    EXPECT_EQ(listed[1].id, ids[2]);
    EXPECT_EQ(listed[2].id, ids[0]);

    std::vector<DownloadJob> queued;
    ASSERT_TRUE(repository->list_by_state(DownloadState::queued, queued).ok());
    EXPECT_EQ(queued.size(), std::size_t{3});
    std::vector<DownloadJob> running;
    ASSERT_TRUE(repository->list_by_state(DownloadState::running, running).ok());
    EXPECT_TRUE(running.empty());

    std::optional<DownloadJob> missing;
    const DbResult missing_result = repository->load(999, missing);
    EXPECT_TRUE(missing_result.ok());
    EXPECT_FALSE(missing.has_value());
}

TEST(DownloadRepository, BatchIsAllOrNothingWhenAnOperationFails) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const JobId existing = enqueue_job(*repository, 100, make_job("existing"));

    DownloadBatch batch;
    ASSERT_TRUE(repository->begin_batch(batch).ok());
    JobId added = 0;
    ASSERT_TRUE(batch.enqueue(200, make_job("added"), added).ok());
    ASSERT_TRUE(batch.update(ok_update(existing, DownloadState::running, 200)).ok());

    // failed with an ok error code violates the error invariant; the batch must poison and roll
    // back the earlier enqueue + transition.
    JobUpdate invalid = ok_update(existing, DownloadState::failed, 200);
    invalid.error_code = ErrorCode::ok;
    const DbResult invalid_result = batch.update(invalid);
    ASSERT_FALSE(invalid_result.ok());
    EXPECT_EQ(invalid_result.error().code, DbErrorCode::invalid_argument);

    const DbResult committed = batch.commit();
    ASSERT_FALSE(committed.ok());
    EXPECT_EQ(committed.error().code, DbErrorCode::invalid_argument);
    EXPECT_FALSE(batch.active());

    std::vector<DownloadJob> jobs;
    ASSERT_TRUE(repository->list(jobs).ok());
    ASSERT_EQ(jobs.size(), std::size_t{1});
    EXPECT_EQ(jobs[0].id, existing);
    EXPECT_EQ(jobs[0].state, DownloadState::queued);
    EXPECT_EQ(jobs[0].updated_at_ms, 100);

    // A new batch after the poisoned one still works.
    DownloadBatch second;
    ASSERT_TRUE(repository->begin_batch(second).ok());
    ASSERT_TRUE(second.update(ok_update(existing, DownloadState::running, 300)).ok());
    ASSERT_TRUE(second.commit().ok());
    EXPECT_EQ(require_job(*repository, existing).state, DownloadState::running);
}

TEST(DownloadRepository, StateTransitionsAndErrorInvariantsAreEnforced) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    const JobId id = enqueue_job(*repository, 100, make_job("job"));

    // queued -> completed is not in the transition table.
    JobUpdate skip = ok_update(id, DownloadState::completed, 110);
    const DbResult skipped = repository->update(skip);
    ASSERT_FALSE(skipped.ok());
    EXPECT_EQ(skipped.error().code, DbErrorCode::invalid_argument);
    EXPECT_EQ(require_job(*repository, id).state, DownloadState::queued);

    // failed needs a real failure code.
    JobUpdate failed_ok = ok_update(id, DownloadState::failed, 110);
    EXPECT_EQ(repository->update(failed_ok).error().code, DbErrorCode::invalid_argument);

    ASSERT_TRUE(repository->update(ok_update(id, DownloadState::running, 120)).ok());
    // Non-error states cannot carry a failure code or message.
    JobUpdate running_error = ok_update(id, DownloadState::paused, 130);
    running_error.error_code = ErrorCode::network;
    EXPECT_EQ(repository->update(running_error).error().code, DbErrorCode::invalid_argument);
    JobUpdate running_message = ok_update(id, DownloadState::paused, 130);
    running_message.error_message = "stale";
    EXPECT_EQ(repository->update(running_message).error().code, DbErrorCode::invalid_argument);

    ASSERT_TRUE(repository->update(ok_update(id, DownloadState::paused, 135)).ok());
    ASSERT_TRUE(repository->update(ok_update(id, DownloadState::queued, 140)).ok());
    ASSERT_TRUE(repository->update(ok_update(id, DownloadState::running, 150)).ok());

    JobUpdate failed_cancelled = ok_update(id, DownloadState::failed, 160);
    failed_cancelled.error_code = ErrorCode::cancelled;
    EXPECT_EQ(repository->update(failed_cancelled).error().code, DbErrorCode::invalid_argument);

    JobUpdate failed = ok_update(id, DownloadState::failed, 160);
    failed.error_code = ErrorCode::network;
    failed.error_message = "connect failed at http://kullanici:parola@host/file";
    ASSERT_TRUE(repository->update(failed).ok());
    const DownloadJob stored = require_job(*repository, id);
    EXPECT_EQ(stored.state, DownloadState::failed);
    EXPECT_EQ(stored.error_code, ErrorCode::network);
    EXPECT_NE(stored.error_message.find("http://***@host/file"), std::string::npos);
    EXPECT_EQ(stored.error_message.find("parola"), std::string::npos);

    // A failed job can be retried through queued or cancelled directly.
    ASSERT_TRUE(repository->update(ok_update(id, DownloadState::queued, 170)).ok());
    const DownloadJob retried = require_job(*repository, id);
    EXPECT_EQ(retried.state, DownloadState::queued);
    EXPECT_EQ(retried.error_code, ErrorCode::ok);
    EXPECT_TRUE(retried.error_message.empty());

    JobUpdate cancel = ok_update(id, DownloadState::cancelled, 180);
    cancel.error_code = ErrorCode::ok;
    EXPECT_EQ(repository->update(cancel).error().code, DbErrorCode::invalid_argument);
    cancel.error_code = ErrorCode::cancelled;
    ASSERT_TRUE(repository->update(cancel).ok());
    const DbResult from_terminal = repository->update(ok_update(id, DownloadState::queued, 190));
    EXPECT_EQ(from_terminal.error().code, DbErrorCode::invalid_argument);

    JobUpdate missing = ok_update(999, DownloadState::running, 200);
    EXPECT_EQ(repository->update(missing).error().code, DbErrorCode::not_found);
    JobId unused = 0;
    EXPECT_EQ(repository->enqueue(200, NewJob{"", "out.bin", 0}, unused).error().code,
              DbErrorCode::invalid_argument);
    EXPECT_EQ(
        repository->enqueue(200, NewJob{"https://example.test/x", "", 0}, unused).error().code,
        DbErrorCode::invalid_argument);
}

TEST(DownloadRepository, ReadersMaskStoredErrorMessages) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);

    const JobId id = enqueue_job(*repository, 100, make_job("masked"));
    ASSERT_TRUE(repository->update(ok_update(id, DownloadState::running, 110)).ok());

    // Simulate an error message written without the repository's write-side gate (for example by a
    // future migration tool): the read path still has to mask before the value surfaces.
    std::unique_ptr<Database> raw;
    ASSERT_TRUE(Database::open(db_to_utf8(path), raw).ok());
    Statement update;
    ASSERT_TRUE(raw->prepare("UPDATE downloads SET state = 4, error_code = 'network', "
                             "error_message = ? WHERE id = ?",
                             update)
                    .ok());
    ASSERT_TRUE(update.bind_text(1, "failed at http://kullanici:parola@host/file").ok());
    ASSERT_TRUE(update.bind_int64(2, id).ok());
    ASSERT_EQ(update.step(), StepOutcome::done);

    std::vector<DownloadJob> jobs;
    ASSERT_TRUE(flowget::db::list_jobs(*raw, jobs).ok());
    ASSERT_EQ(jobs.size(), std::size_t{1});
    EXPECT_NE(jobs[0].error_message.find("http://***@host/file"), std::string::npos);
    EXPECT_EQ(jobs[0].error_message.find("parola"), std::string::npos);
}

TEST(DownloadRepository, WritesMaskSensitiveHeadersInErrorMessages) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);

    const JobId id = enqueue_job(*repository, 100, make_job("header-write"));
    ASSERT_TRUE(repository->update(ok_update(id, DownloadState::running, 110)).ok());

    JobUpdate failed = ok_update(id, DownloadState::failed, 120);
    failed.error_code = ErrorCode::network;
    failed.error_message = "GET https://host.test/p failed (Authorization: Bearer S3CR3T-xyz)";
    ASSERT_TRUE(repository->update(failed).ok());

    const DownloadJob loaded = require_job(*repository, id);
    EXPECT_EQ(loaded.error_message.find("S3CR3T-xyz"), std::string::npos) << loaded.error_message;
    EXPECT_EQ(loaded.error_message.find("Bearer"), std::string::npos) << loaded.error_message;
    EXPECT_NE(loaded.error_message.find("Authorization: ***"), std::string::npos)
        << loaded.error_message;

    Statement select;
    const DbResult prepared = repository->connection().prepare(
        "SELECT error_message FROM downloads WHERE id = ?", select);
    ASSERT_TRUE(prepared.ok()) << prepared.error().message;
    ASSERT_TRUE(select.bind_int64(1, id).ok());
    ASSERT_EQ(select.step(), StepOutcome::row);
    const std::string stored = select.column_text(0);
    EXPECT_EQ(stored.find("S3CR3T-xyz"), std::string::npos) << stored;
    EXPECT_EQ(stored.find("Bearer"), std::string::npos) << stored;
    EXPECT_NE(stored.find("Authorization: ***"), std::string::npos) << stored;
}

TEST(DownloadRepository, ReadersMaskSensitiveHeadersStoredInRawRows) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);

    const JobId id = enqueue_job(*repository, 100, make_job("header-read"));
    ASSERT_TRUE(repository->update(ok_update(id, DownloadState::running, 110)).ok());

    std::unique_ptr<Database> raw;
    ASSERT_TRUE(Database::open(db_to_utf8(path), raw).ok());
    Statement update;
    ASSERT_TRUE(raw->prepare("UPDATE downloads SET state = 4, error_code = 'network', "
                             "error_message = ? WHERE id = ?",
                             update)
                    .ok());
    ASSERT_TRUE(
        update.bind_text(1, "GET https://host.test/p failed (Authorization: Bearer S3CR3T-xyz)")
            .ok());
    ASSERT_TRUE(update.bind_int64(2, id).ok());
    ASSERT_EQ(update.step(), StepOutcome::done);

    std::vector<DownloadJob> jobs;
    ASSERT_TRUE(flowget::db::list_jobs(*raw, jobs).ok());
    ASSERT_EQ(jobs.size(), std::size_t{1});
    EXPECT_EQ(jobs[0].error_message.find("S3CR3T-xyz"), std::string::npos) << jobs[0].error_message;
    EXPECT_EQ(jobs[0].error_message.find("Bearer"), std::string::npos) << jobs[0].error_message;
    EXPECT_NE(jobs[0].error_message.find("Authorization: ***"), std::string::npos)
        << jobs[0].error_message;

    std::optional<DownloadJob> loaded;
    ASSERT_TRUE(repository->load(id, loaded).ok());
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->error_message.find("S3CR3T-xyz"), std::string::npos) << loaded->error_message;
    EXPECT_NE(loaded->error_message.find("Authorization: ***"), std::string::npos)
        << loaded->error_message;
}

TEST(DownloadRepository, ReadersRejectStoredStateAndErrorFieldMismatchAsCorrupt) {
    struct RowCase {
        std::int64_t state = 0;
        const char* code = "";
        const char* message = "";
        const char* label = "";
    };

    const std::vector<RowCase> inconsistent = {
        RowCase{0, "network", "", "queued with an error code"},
        RowCase{1, "cancelled", "", "running with an error code"},
        RowCase{2, "network", "", "paused with an error code"},
        RowCase{3, "network", "", "completed with an error code"},
        RowCase{0, "", "stale", "queued with an error message"},
        RowCase{4, "", "", "failed without a failure code"},
        RowCase{4, "ok", "", "failed with the ok code"},
        RowCase{4, "cancelled", "", "failed with the cancelled code"},
        RowCase{5, "network", "", "cancelled with another code"},
        RowCase{5, "", "", "cancelled without the cancelled code"},
    };
    const std::vector<RowCase> consistent = {
        RowCase{0, "", "", "queued with empty error fields"},
        RowCase{1, "", "", "running with empty error fields"},
        RowCase{2, "", "", "paused with empty error fields"},
        RowCase{3, "", "", "completed with empty error fields"},
        RowCase{4, "network", "connect failed", "failed with a failure code and message"},
        RowCase{5, "cancelled", "download cancelled", "cancelled with the cancelled code"},
    };
    const auto insert_row = [](const std::filesystem::path& path, const RowCase& row) {
        std::unique_ptr<Database> raw;
        EXPECT_TRUE(Database::open(db_to_utf8(path), raw).ok());
        if (raw == nullptr) {
            return;
        }
        Statement insert;
        const DbResult prepared = raw->prepare(
            "INSERT INTO downloads (url, output_path, state, priority, created_at, updated_at, "
            "error_code, error_message) VALUES (?, ?, ?, 0, 1, 1, ?, ?)",
            insert);
        EXPECT_TRUE(prepared.ok()) << prepared.error().message;
        if (!prepared.ok()) {
            return;
        }
        EXPECT_TRUE(insert.bind_text(1, "https://example.test/raw").ok());
        EXPECT_TRUE(insert.bind_text(2, "raw.bin").ok());
        EXPECT_TRUE(insert.bind_int64(3, row.state).ok());
        EXPECT_TRUE(insert.bind_text(4, row.code).ok());
        EXPECT_TRUE(insert.bind_text(5, row.message).ok());
        EXPECT_EQ(insert.step(), StepOutcome::done);
    };

    for (const RowCase& row : inconsistent) {
        SCOPED_TRACE(row.label);
        flowget::test::TempDir directory;
        const std::filesystem::path path = directory.path() / "queue.db";
        const auto repository = open_repository(path);
        ASSERT_NE(repository, nullptr);
        insert_row(path, row);

        std::optional<DownloadJob> job;
        const DbResult loaded = repository->load(1, job);
        EXPECT_FALSE(loaded.ok());
        EXPECT_EQ(loaded.error().code, DbErrorCode::corrupt);
        EXPECT_FALSE(job.has_value());

        std::vector<DownloadJob> listed;
        const DbResult list_result = repository->list(listed);
        EXPECT_FALSE(list_result.ok());
        EXPECT_EQ(list_result.error().code, DbErrorCode::corrupt);
        EXPECT_TRUE(listed.empty());

        std::vector<DownloadJob> by_state;
        const DbResult state_result =
            repository->list_by_state(static_cast<DownloadState>(row.state), by_state);
        EXPECT_FALSE(state_result.ok());
        EXPECT_EQ(state_result.error().code, DbErrorCode::corrupt);
        EXPECT_TRUE(by_state.empty());
    }

    for (const RowCase& row : consistent) {
        SCOPED_TRACE(row.label);
        flowget::test::TempDir directory;
        const std::filesystem::path path = directory.path() / "queue.db";
        const auto repository = open_repository(path);
        ASSERT_NE(repository, nullptr);
        insert_row(path, row);

        const DownloadJob job = require_job(*repository, 1);
        EXPECT_EQ(static_cast<std::int64_t>(job.state), row.state);
        std::vector<DownloadJob> listed;
        const DbResult list_result = repository->list(listed);
        ASSERT_TRUE(list_result.ok()) << list_result.error().message;
        EXPECT_EQ(listed.size(), std::size_t{1});
    }
}

TEST(DownloadRepository, RecordResultMapsS8bAndMasksStoredMessages) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    const JobId secret_id = enqueue_job(*repository, 100, make_job("secret"));
    ASSERT_TRUE(repository->update(ok_update(secret_id, DownloadState::running, 110)).ok());

    DownloadSummary failure;
    failure.http.error = HttpError::connect;
    failure.message = "cannot reach http://kullanici:parola@host/file";
    ASSERT_TRUE(repository->record_result(secret_id, failure, 120).ok());
    DownloadJob stored = require_job(*repository, secret_id);
    EXPECT_EQ(stored.state, DownloadState::failed);
    EXPECT_EQ(stored.error_code, ErrorCode::network);
    EXPECT_NE(stored.error_message.find("http://***@host"), std::string::npos);
    EXPECT_EQ(stored.error_message.find("parola"), std::string::npos);
    EXPECT_EQ(stored.updated_at_ms, 120);

    const JobId checksum_id = enqueue_job(*repository, 100, make_job("checksum"));
    ASSERT_TRUE(repository->update(ok_update(checksum_id, DownloadState::running, 110)).ok());
    DownloadSummary mismatch;
    mismatch.checksum_mismatch = true;
    mismatch.message = "checksum mismatch";
    ASSERT_TRUE(repository->record_result(checksum_id, mismatch, 120).ok());
    stored = require_job(*repository, checksum_id);
    EXPECT_EQ(stored.state, DownloadState::failed);
    EXPECT_EQ(stored.error_code, ErrorCode::checksum_mismatch);

    const JobId cancel_id = enqueue_job(*repository, 100, make_job("cancel"));
    ASSERT_TRUE(repository->update(ok_update(cancel_id, DownloadState::running, 110)).ok());
    DownloadSummary cancelled;
    cancelled.http.error = HttpError::aborted;
    ASSERT_TRUE(repository->record_result(cancel_id, cancelled, 120).ok());
    stored = require_job(*repository, cancel_id);
    EXPECT_EQ(stored.state, DownloadState::cancelled);
    EXPECT_EQ(stored.error_code, ErrorCode::cancelled);
    EXPECT_FALSE(stored.error_message.empty());

    const JobId done_id = enqueue_job(*repository, 100, make_job("done"));
    ASSERT_TRUE(repository->update(ok_update(done_id, DownloadState::running, 110)).ok());
    ASSERT_TRUE(repository->record_result(done_id, DownloadSummary{}, 120).ok());
    stored = require_job(*repository, done_id);
    EXPECT_EQ(stored.state, DownloadState::completed);
    EXPECT_EQ(stored.error_code, ErrorCode::ok);
    EXPECT_TRUE(stored.error_message.empty());
}

TEST(DownloadRepository, SingleWriterBatchIsInvisibleUntilCommitAndBlocksAnotherWriter) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);
    const JobId id = enqueue_job(*repository, 100, make_job("job"));

    std::unique_ptr<Database> reader;
    ASSERT_TRUE(Database::open(db_to_utf8(path), reader).ok());

    DownloadBatch batch;
    ASSERT_TRUE(repository->begin_batch(batch).ok());
    ASSERT_TRUE(batch.update(ok_update(id, DownloadState::running, 200)).ok());

    // WAL reader sees the committed snapshot, not the uncommitted batch.
    std::vector<DownloadJob> before;
    ASSERT_TRUE(flowget::db::list_jobs(*reader, before).ok());
    ASSERT_EQ(before.size(), std::size_t{1});
    EXPECT_EQ(before[0].state, DownloadState::queued);

    OpenOptions short_timeout;
    short_timeout.busy_timeout = 150ms;
    std::unique_ptr<Database> second_writer;
    ASSERT_TRUE(Database::open(db_to_utf8(path), second_writer, short_timeout).ok());
    Transaction blocked;
    const auto started = std::chrono::steady_clock::now();
    const DbResult busy = second_writer->begin(blocked);
    const auto waited = std::chrono::steady_clock::now() - started;
    ASSERT_FALSE(busy.ok());
    EXPECT_EQ(busy.error().code, DbErrorCode::busy);
    EXPECT_FALSE(blocked.active());
    EXPECT_GE(waited, 100ms);

    ASSERT_TRUE(batch.commit().ok());

    std::vector<DownloadJob> after;
    ASSERT_TRUE(flowget::db::list_jobs(*reader, after).ok());
    ASSERT_EQ(after.size(), std::size_t{1});
    EXPECT_EQ(after[0].state, DownloadState::running);
    EXPECT_EQ(after[0].updated_at_ms, 200);
}

TEST(DownloadRepository, ConcurrentReaderNeverSeesAHalfAppliedBatch) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);

    constexpr int kJobs = 20;
    std::vector<NewJob> initial;
    initial.reserve(kJobs);
    for (int index = 0; index < kJobs; ++index) {
        initial.push_back(make_job("job-" + std::to_string(index), 0));
    }
    std::vector<JobId> ids;
    // Initial generation 0: every job starts queued with updated_at 0.
    ASSERT_TRUE(repository->enqueue_many(0, initial, ids).ok());
    ASSERT_EQ(ids.size(), std::size_t{kJobs});

    std::unique_ptr<Database> reader;
    ASSERT_TRUE(Database::open(db_to_utf8(path), reader).ok());

    constexpr int kGenerations = 120;
    std::atomic<bool> writer_done{false};
    std::atomic<bool> failed{false};
    std::string writer_error;
    std::string reader_error;
    int reader_snapshots = 0;

    std::thread writer{[&] {
        for (int generation = 1; generation <= kGenerations && !failed.load(); ++generation) {
            const DownloadState target =
                (generation % 2 == 0) ? DownloadState::queued : DownloadState::running;
            DownloadBatch batch;
            DbResult result = repository->begin_batch(batch);
            if (!result.ok()) {
                writer_error = "begin_batch: " + result.error().message;
                failed = true;
                break;
            }
            for (const JobId id : ids) {
                result = batch.update(ok_update(id, target, generation));
                if (!result.ok()) {
                    writer_error = "update: " + result.error().message;
                    failed = true;
                    break;
                }
            }
            if (!failed.load()) {
                result = batch.commit();
                if (!result.ok()) {
                    writer_error = "commit: " + result.error().message;
                    failed = true;
                }
            }
        }
        writer_done = true;
    }};

    std::thread reader_thread{[&] {
        int previous_generation = 0;
        while (!writer_done.load()) {
            std::vector<DownloadJob> snapshot;
            const DbResult listed = flowget::db::list_jobs(*reader, snapshot);
            if (!listed.ok()) {
                reader_error = "list_jobs: " + listed.error().message;
                failed = true;
                return;
            }
            if (static_cast<int>(snapshot.size()) != kJobs) {
                reader_error = "partial job set: " + std::to_string(snapshot.size());
                failed = true;
                return;
            }
            const int generation = static_cast<int>(snapshot.front().updated_at_ms);
            const DownloadState state = snapshot.front().state;
            for (const DownloadJob& job : snapshot) {
                if (job.priority != 0 || job.state != state || job.updated_at_ms != generation) {
                    reader_error =
                        "half-applied batch visible at generation " + std::to_string(generation);
                    failed = true;
                    return;
                }
            }
            if (generation % 2 == 0 && state != DownloadState::queued) {
                reader_error = "generation/state mismatch";
                failed = true;
                return;
            }
            if (generation % 2 != 0 && state != DownloadState::running) {
                reader_error = "generation/state mismatch";
                failed = true;
                return;
            }
            if (generation < previous_generation) {
                reader_error = "non-monotonic generation";
                failed = true;
                return;
            }
            previous_generation = generation;
            ++reader_snapshots;
            std::this_thread::yield();
        }
        std::vector<DownloadJob> final_snapshot;
        const DbResult listed = flowget::db::list_jobs(*reader, final_snapshot);
        if (!listed.ok() || static_cast<int>(final_snapshot.size()) != kJobs ||
            final_snapshot.front().updated_at_ms != kGenerations ||
            final_snapshot.front().state != DownloadState::queued) {
            reader_error = "final snapshot is not generation " + std::to_string(kGenerations);
            failed = true;
        }
    }};

    writer.join();
    reader_thread.join();

    EXPECT_FALSE(failed.load()) << "writer: " << writer_error << " reader: " << reader_error;
    EXPECT_EQ(writer_error, "");
    EXPECT_EQ(reader_error, "");
    EXPECT_GT(reader_snapshots, 0);
}

class EnvironmentGuard {
public:
    explicit EnvironmentGuard(const char* name) : name_(name) {
#ifdef _WIN32
        char* current = nullptr;
        std::size_t size = 0;
        if (::_dupenv_s(&current, &size, name_.c_str()) == 0 && current != nullptr) {
            had_value_ = true;
            value_ = current;
            std::free(current);
        }
#else
        const char* current = std::getenv(name_.c_str());
        if (current != nullptr) {
            had_value_ = true;
            value_ = current;
        }
#endif
    }

    ~EnvironmentGuard() {
        if (had_value_) {
            set(value_);
        } else {
            clear();
        }
    }

    EnvironmentGuard(const EnvironmentGuard&) = delete;
    EnvironmentGuard& operator=(const EnvironmentGuard&) = delete;

    void set(const std::string& value) const {
#ifdef _WIN32
        static_cast<void>(_putenv_s(name_.c_str(), value.c_str()));
#else
        static_cast<void>(::setenv(name_.c_str(), value.c_str(), 1));
#endif
    }

    void clear() const {
#ifdef _WIN32
        static_cast<void>(_putenv_s(name_.c_str(), ""));
#else
        static_cast<void>(::unsetenv(name_.c_str()));
#endif
    }

private:
    std::string name_;
    std::string value_;
    bool had_value_ = false;
};

TEST(DownloadRepository, DefaultPathUsesProfileAndPosixFileIsOwnerOnly) {
    flowget::test::TempDir directory;
    const std::string root = db_to_utf8(directory.path());
#ifdef _WIN32
    const EnvironmentGuard guard{"LOCALAPPDATA"};
    guard.set(root);
    const std::string expected_suffix = "FlowGet\\flowget.db";
#else
    const EnvironmentGuard guard{"XDG_DATA_HOME"};
    guard.set(root);
    const std::string expected_suffix = "/flowget/flowget.db";
#endif

    const std::string path = flowget::db::default_queue_database_path();
    ASSERT_FALSE(path.empty());
    EXPECT_EQ(path.size() >= expected_suffix.size() &&
                  path.compare(path.size() - expected_suffix.size(),
                               expected_suffix.size(),
                               expected_suffix) == 0,
              true)
        << path;

    std::unique_ptr<DownloadRepository> repository;
    const DbResult opened = DownloadRepository::open_default(repository);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    ASSERT_NE(repository, nullptr);
    ASSERT_TRUE(repository->is_open());
    EXPECT_TRUE(std::filesystem::exists(flowget::test::db_from_utf8(path)));

#ifndef _WIN32
    struct stat info{};
    ASSERT_EQ(::stat(flowget::test::db_from_utf8(path).c_str(), &info), 0);
    EXPECT_EQ(static_cast<unsigned>(info.st_mode) & 0777U, 0600U);
    const std::filesystem::path profile_dir = flowget::test::db_from_utf8(path).parent_path();
    ASSERT_EQ(::stat(profile_dir.c_str(), &info), 0);
    EXPECT_EQ(static_cast<unsigned>(info.st_mode) & 0777U, 0700U);
#endif
}

// D-026: every branch of default_queue_database_path() is pinned with an environment guard that
// restores the process environment; prepare_default_queue_database_path() creates the profile
// directory owner-only on POSIX.
TEST(DownloadRepository, DefaultPathFallsBackToHomeAndEmptyEnvironment) {
    flowget::test::TempDir directory;
    const std::string root = db_to_utf8(directory.path());
#ifdef _WIN32
    const EnvironmentGuard local_app_data{"LOCALAPPDATA"};
    local_app_data.clear();
    EXPECT_TRUE(flowget::db::default_queue_database_path().empty());
    std::string error;
    EXPECT_TRUE(flowget::db::prepare_default_queue_database_path(error).empty());
    EXPECT_FALSE(error.empty());
#else
    const EnvironmentGuard xdg{"XDG_DATA_HOME"};
    const EnvironmentGuard home{"HOME"};
    xdg.clear();
    home.set(root + "/home");
    const std::string home_path = flowget::db::default_queue_database_path();
    EXPECT_EQ(home_path, root + "/home/.local/share/flowget/flowget.db");
    std::string home_error;
    EXPECT_EQ(flowget::db::prepare_default_queue_database_path(home_error), home_path)
        << home_error;
    EXPECT_TRUE(home_error.empty());
    struct stat info{};
    const std::filesystem::path home_dir = flowget::test::db_from_utf8(home_path).parent_path();
    ASSERT_EQ(::stat(home_dir.c_str(), &info), 0);
    EXPECT_EQ(static_cast<unsigned>(info.st_mode) & 0777U, 0700U);

    xdg.set(root + "/xdg");
    const std::string xdg_path = flowget::db::default_queue_database_path();
    EXPECT_EQ(xdg_path, root + "/xdg/flowget/flowget.db");
    std::string xdg_error;
    EXPECT_EQ(flowget::db::prepare_default_queue_database_path(xdg_error), xdg_path) << xdg_error;
    EXPECT_TRUE(xdg_error.empty());
    const std::filesystem::path xdg_dir = flowget::test::db_from_utf8(xdg_path).parent_path();
    ASSERT_EQ(::stat(xdg_dir.c_str(), &info), 0);
    EXPECT_EQ(static_cast<unsigned>(info.st_mode) & 0777U, 0700U);

    xdg.clear();
    home.clear();
    EXPECT_TRUE(flowget::db::default_queue_database_path().empty());
    std::string missing_error;
    EXPECT_TRUE(flowget::db::prepare_default_queue_database_path(missing_error).empty());
    EXPECT_FALSE(missing_error.empty());
#endif
}

TEST(DownloadRepository, RemoveMissingJobReturnsNotFound) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    const DbResult result = repository->remove(999);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::not_found);
}

TEST(DownloadRepository, RemoveDeletesJobAndKeepsHistoryWithNullDownloadId) {
    flowget::test::TempDir directory;
    const auto path = directory.path() / "queue.db";
    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);

    const JobId kept = enqueue_job(*repository, 100, make_job("kept"));
    const JobId removed = enqueue_job(*repository, 100, make_job("removed"));
    {
        std::unique_ptr<Database> writer;
        const DbResult opened = Database::open(db_to_utf8(path), writer);
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        Statement insert;
        const DbResult prepared =
            writer->prepare("INSERT INTO log_events (ts, level, download_id, message) "
                            "VALUES (?, ?, ?, ?)",
                            insert);
        ASSERT_TRUE(prepared.ok()) << prepared.error().message;
        ASSERT_TRUE(insert.bind_int64(1, 110).ok());
        ASSERT_TRUE(insert.bind_int64(2, 2).ok());
        ASSERT_TRUE(insert.bind_int64(3, removed).ok());
        ASSERT_TRUE(insert.bind_text(4, "job event").ok());
        EXPECT_EQ(insert.step(), StepOutcome::done);
    }

    const DbResult removed_result = repository->remove(removed);
    ASSERT_TRUE(removed_result.ok()) << removed_result.error().message;

    std::optional<DownloadJob> loaded;
    ASSERT_TRUE(repository->load(removed, loaded).ok());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_EQ(require_job(*repository, kept).id, kept);

    {
        std::unique_ptr<Database> reader;
        const DbResult opened = Database::open(db_to_utf8(path), reader);
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        Statement select;
        const DbResult prepared =
            reader->prepare("SELECT download_id, message FROM log_events ORDER BY id ASC", select);
        ASSERT_TRUE(prepared.ok()) << prepared.error().message;
        ASSERT_EQ(select.step(), StepOutcome::row);
        EXPECT_TRUE(select.column_is_null(0));
        EXPECT_EQ(select.column_text(1), "job event");
        EXPECT_EQ(select.step(), StepOutcome::done);
    }

    const DbResult missing_again = repository->remove(removed);
    ASSERT_FALSE(missing_again.ok());
    EXPECT_EQ(missing_again.error().code, DbErrorCode::not_found);
}

TEST(DownloadRepository, RateLimitIsPersistedUpdatedAndValidated) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    NewJob job = make_job("rate");
    job.rate_limit_bps = 200 * 1024;
    const JobId id = enqueue_job(*repository, 100, job);
    const DownloadJob stored = require_job(*repository, id);
    EXPECT_EQ(stored.rate_limit_bps, 200U * 1024U);

    ASSERT_TRUE(repository->set_rate_limit(id, 300 * 1024, 150).ok());
    const DownloadJob updated = require_job(*repository, id);
    EXPECT_EQ(updated.rate_limit_bps, 300U * 1024U);
    EXPECT_EQ(updated.updated_at_ms, 150);

    const DbResult missing = repository->set_rate_limit(999, 1, 200);
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, DbErrorCode::not_found);

    const std::uint64_t too_large =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1U;
    NewJob huge = make_job("huge-rate");
    huge.rate_limit_bps = too_large;
    JobId unused = 0;
    const DbResult enqueue_huge = repository->enqueue(100, huge, unused);
    ASSERT_FALSE(enqueue_huge.ok());
    EXPECT_EQ(enqueue_huge.error().code, DbErrorCode::invalid_argument);
    const DbResult update_huge = repository->set_rate_limit(id, too_large, 200);
    ASSERT_FALSE(update_huge.ok());
    EXPECT_EQ(update_huge.error().code, DbErrorCode::invalid_argument);
    EXPECT_EQ(require_job(*repository, id).rate_limit_bps, 300U * 1024U);
}

TEST(DownloadRepository, ReadersRejectNegativeStoredRateLimitAsCorrupt) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);
    const JobId id = enqueue_job(*repository, 100, make_job("negative-rate"));

    std::unique_ptr<Database> raw;
    ASSERT_TRUE(Database::open(db_to_utf8(path), raw).ok());
    Statement update;
    ASSERT_TRUE(raw->prepare("UPDATE downloads SET rate_limit_bps = -1 WHERE id = ?", update).ok());
    ASSERT_TRUE(update.bind_int64(1, id).ok());
    ASSERT_EQ(update.step(), StepOutcome::done);

    std::optional<DownloadJob> loaded;
    const DbResult load_result = repository->load(id, loaded);
    ASSERT_FALSE(load_result.ok());
    EXPECT_EQ(load_result.error().code, DbErrorCode::corrupt);
    EXPECT_FALSE(loaded.has_value());

    std::vector<DownloadJob> listed;
    const DbResult list_result = repository->list(listed);
    ASSERT_FALSE(list_result.ok());
    EXPECT_EQ(list_result.error().code, DbErrorCode::corrupt);
    EXPECT_TRUE(listed.empty());

    std::vector<DownloadJob> by_state;
    const DbResult state_result = repository->list_by_state(DownloadState::queued, by_state);
    ASSERT_FALSE(state_result.ok());
    EXPECT_EQ(state_result.error().code, DbErrorCode::corrupt);
    EXPECT_TRUE(by_state.empty());

    std::optional<DownloadJob> free_loaded;
    const DbResult free_result = flowget::db::load_job(*raw, id, free_loaded);
    ASSERT_FALSE(free_result.ok());
    EXPECT_EQ(free_result.error().code, DbErrorCode::corrupt);
    EXPECT_FALSE(free_loaded.has_value());
}

TEST(DownloadRepository, EnqueuePersistsJobOptionsAndLoadsThemBack) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    NewJob job = make_job("with-options");
    job.options.user_agent = "FlowGet-Test/2.0";
    job.options.proxy = "http://proxy.test:8080";
    job.options.connections = 12;
    job.options.expected_sha256 = std::string(64, 'a');
    job.options.headers = {{"Referer", "https://ref.test/x"},
                           {"Authorization", "Bearer S3CR3T-xyz"},
                           {"cookie", "session=S3CR3T-xyz"},
                           {"X-Custom", "one"}};
    const JobId id = enqueue_job(*repository, 100, job);

    JobOptions loaded;
    const DbResult result = repository->load_job_options(id, loaded);
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(loaded.user_agent, "FlowGet-Test/2.0");
    ASSERT_TRUE(loaded.proxy.has_value());
    EXPECT_EQ(*loaded.proxy, "http://proxy.test:8080");
    EXPECT_EQ(loaded.connections, 12);
    EXPECT_EQ(loaded.expected_sha256, std::string(64, 'a'));
    ASSERT_EQ(loaded.headers.size(), std::size_t{4});
    // Header names are stored lowercase and loaded in name order; values are kept verbatim.
    EXPECT_EQ(loaded.headers[0].first, "authorization");
    EXPECT_EQ(loaded.headers[0].second, "Bearer S3CR3T-xyz");
    EXPECT_EQ(loaded.headers[1].first, "cookie");
    EXPECT_EQ(loaded.headers[1].second, "session=S3CR3T-xyz");
    EXPECT_EQ(loaded.headers[2].first, "referer");
    EXPECT_EQ(loaded.headers[2].second, "https://ref.test/x");
    EXPECT_EQ(loaded.headers[3].first, "x-custom");
    EXPECT_EQ(loaded.headers[3].second, "one");

    // A job without option rows (upgraded v3 or defaults) reads as the neutral option set.
    const JobId plain = enqueue_job(*repository, 100, make_job("plain"));
    JobOptions defaults;
    const DbResult defaults_result = repository->load_job_options(plain, defaults);
    ASSERT_TRUE(defaults_result.ok()) << defaults_result.error().message;
    EXPECT_EQ(defaults.user_agent, "");
    EXPECT_FALSE(defaults.proxy.has_value());
    EXPECT_EQ(defaults.connections, 0);
    EXPECT_EQ(defaults.expected_sha256, "");
    EXPECT_TRUE(defaults.headers.empty());

    // Header names are case-insensitive: the last spelling wins, like the CLI header map.
    NewJob duplicate = make_job("duplicate-header");
    duplicate.options.headers = {{"X-One", "first"}, {"x-one", "second"}};
    const JobId duplicate_id = enqueue_job(*repository, 100, duplicate);
    JobOptions duplicate_loaded;
    const DbResult duplicate_result = repository->load_job_options(duplicate_id, duplicate_loaded);
    ASSERT_TRUE(duplicate_result.ok()) << duplicate_result.error().message;
    ASSERT_EQ(duplicate_loaded.headers.size(), std::size_t{1});
    EXPECT_EQ(duplicate_loaded.headers[0].first, "x-one");
    EXPECT_EQ(duplicate_loaded.headers[0].second, "second");

    // An engaged empty proxy means "explicitly disabled" and differs from SQL NULL.
    NewJob disabled = make_job("proxy-disabled");
    disabled.options.proxy = std::string{};
    const JobId disabled_id = enqueue_job(*repository, 100, disabled);
    JobOptions disabled_loaded;
    const DbResult disabled_result = repository->load_job_options(disabled_id, disabled_loaded);
    ASSERT_TRUE(disabled_result.ok()) << disabled_result.error().message;
    ASSERT_TRUE(disabled_loaded.proxy.has_value());
    EXPECT_TRUE(disabled_loaded.proxy->empty());

    JobOptions missing;
    const DbResult missing_result = repository->load_job_options(999, missing);
    ASSERT_FALSE(missing_result.ok());
    EXPECT_EQ(missing_result.error().code, DbErrorCode::not_found);
}

TEST(DownloadRepository, EnqueueRejectsInvalidJobOptionsAtomically) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    struct Case {
        const char* label;
        std::function<void(JobOptions&)> mutate;
    };

    const std::string long_name(129, 'x');
    const std::string long_value(16 * 1024 + 1, 'v');
    const std::string nul_value("bad\0value", 9);
    const std::string nul_agent("bad\0agent", 9);
    std::vector<std::pair<std::string, std::string>> too_many_headers;
    for (int index = 0; index <= 64; ++index) {
        too_many_headers.emplace_back("x-h" + std::to_string(index), "v");
    }
    const std::vector<Case> cases = {
        {"connections-negative", [](JobOptions& o) { o.connections = -1; }},
        {"connections-too-high", [](JobOptions& o) { o.connections = 65; }},
        {"ua-crlf", [](JobOptions& o) { o.user_agent = "bad\r\nX-Evil: 1"; }},
        {"ua-lf", [](JobOptions& o) { o.user_agent = "bad\nvalue"; }},
        {"ua-nul", [&nul_agent](JobOptions& o) { o.user_agent = nul_agent; }},
        {"proxy-scheme", [](JobOptions& o) { o.proxy = "ftp://proxy.test:21"; }},
        {"proxy-no-scheme", [](JobOptions& o) { o.proxy = "127.0.0.1:8080"; }},
        {"proxy-empty-host", [](JobOptions& o) { o.proxy = "http:///path"; }},
        {"proxy-socks5-no-host", [](JobOptions& o) { o.proxy = "socks5://"; }},
        {"sha-short", [](JobOptions& o) { o.expected_sha256 = "abc"; }},
        {"sha-uppercase", [](JobOptions& o) { o.expected_sha256 = std::string(64, 'A'); }},
        {"sha-nonhex", [](JobOptions& o) { o.expected_sha256 = std::string(64, 'g'); }},
        {"header-empty-name", [](JobOptions& o) { o.headers = {{"", "v"}}; }},
        {"header-space-name", [](JobOptions& o) { o.headers = {{"Bad Name", "v"}}; }},
        {"header-colon-name", [](JobOptions& o) { o.headers = {{"Bad:Name", "v"}}; }},
        {"header-long-name", [&long_name](JobOptions& o) { o.headers = {{long_name, "v"}}; }},
        {"header-value-crlf", [](JobOptions& o) { o.headers = {{"X-A", "a\r\nX-Evil: 1"}}; }},
        {"header-value-lf", [](JobOptions& o) { o.headers = {{"X-A", "a\nb"}}; }},
        {"header-value-nul", [&nul_value](JobOptions& o) { o.headers = {{"X-A", nul_value}}; }},
        {"header-value-too-long",
         [&long_value](JobOptions& o) { o.headers = {{"X-A", long_value}}; }},
        {"too-many-headers", [&too_many_headers](JobOptions& o) { o.headers = too_many_headers; }},
        {"managed-host", [](JobOptions& o) { o.headers = {{"Host", "evil.test"}}; }},
        {"managed-content-length", [](JobOptions& o) { o.headers = {{"content-length", "5"}}; }},
        {"managed-transfer-encoding",
         [](JobOptions& o) { o.headers = {{"Transfer-Encoding", "chunked"}}; }},
        {"managed-range", [](JobOptions& o) { o.headers = {{"RANGE", "bytes=0-1"}}; }},
        {"managed-if-range", [](JobOptions& o) { o.headers = {{"If-Range", "etag"}}; }},
        {"managed-accept-encoding",
         [](JobOptions& o) { o.headers = {{"Accept-Encoding", "gzip"}}; }},
        {"managed-user-agent", [](JobOptions& o) { o.headers = {{"User-Agent", "x"}}; }},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        SCOPED_TRACE(cases[index].label);
        NewJob job = make_job("invalid-" + std::to_string(index));
        cases[index].mutate(job.options);
        JobId id = 42;
        const DbResult result = repository->enqueue(100, job, id);
        ASSERT_FALSE(result.ok()) << cases[index].label;
        EXPECT_EQ(result.error().code, DbErrorCode::invalid_argument)
            << cases[index].label << ": " << result.error().message;
        EXPECT_EQ(id, 0);
    }

    Database& raw = repository->connection();
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM downloads"), 0);
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM job_options"), 0);
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM job_headers"), 0);

    // The repository stays usable after rejected batches.
    const JobId valid = enqueue_job(*repository, 100, make_job("valid-after-invalid"));
    EXPECT_EQ(require_job(*repository, valid).state, DownloadState::queued);
}

TEST(DownloadRepository, RemoveCascadesJobOptionsAndHeaders) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    NewJob job = make_job("cascade");
    job.options.user_agent = "FlowGet-Test/1";
    job.options.connections = 4;
    job.options.headers = {{"X-One", "1"}, {"Cookie", "s=1"}, {"X-Two", "2"}};
    const JobId id = enqueue_job(*repository, 100, job);

    Database& raw = repository->connection();
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM job_options"), 1);
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM job_headers"), 3);

    const DbResult removed = repository->remove(id);
    ASSERT_TRUE(removed.ok()) << removed.error().message;
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM downloads"), 0);
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM job_options"), 0);
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM job_headers"), 0);

    JobOptions options;
    const DbResult loaded = repository->load_job_options(id, options);
    ASSERT_FALSE(loaded.ok());
    EXPECT_EQ(loaded.error().code, DbErrorCode::not_found);
}

TEST(DownloadRepository, EnqueueManyRollsBackWhenALaterJobHasInvalidOptions) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    NewJob first = make_job("first");
    first.options.user_agent = "FlowGet-Test/1";
    first.options.headers = {{"X-One", "1"}};
    NewJob second = make_job("second");
    second.options.headers = {{"Host", "evil.test"}};
    const std::vector<NewJob> jobs = {first, second};
    std::vector<JobId> ids;
    const DbResult result = repository->enqueue_many(100, jobs, ids);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, DbErrorCode::invalid_argument);
    EXPECT_TRUE(ids.empty());

    Database& raw = repository->connection();
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM downloads"), 0);
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM job_options"), 0);
    EXPECT_EQ(scalar_int(raw, "SELECT count(*) FROM job_headers"), 0);
}

TEST(DownloadRepository, LoadJobOptionsRejectsCorruptStoredValues) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);
    Database& raw = repository->connection();

    const JobId bad_sha = enqueue_job(*repository, 100, make_job("bad-sha"));
    ASSERT_TRUE(raw.execute("UPDATE job_options SET expected_sha256 = 'abc' WHERE download_id = "
                            "1")
                    .ok());
    const JobId bad_proxy = enqueue_job(*repository, 100, make_job("bad-proxy"));
    ASSERT_TRUE(raw.execute("UPDATE job_options SET proxy = 'ftp://bad.test:21' WHERE download_id "
                            "= 2")
                    .ok());
    const JobId bad_header = enqueue_job(*repository, 100, make_job("bad-header"));
    {
        Statement insert;
        ASSERT_TRUE(
            raw.prepare("INSERT INTO job_headers (download_id, name, value) VALUES (?, 'x-one', "
                        "'1')",
                        insert)
                .ok());
        ASSERT_TRUE(insert.bind_int64(1, bad_header).ok());
        ASSERT_EQ(insert.step(), StepOutcome::done);
        Statement update;
        ASSERT_TRUE(
            raw.prepare("UPDATE job_headers SET value = ? WHERE download_id = ?", update).ok());
        ASSERT_TRUE(update.bind_text(1, "bad\r\nX-Evil: 1").ok());
        ASSERT_TRUE(update.bind_int64(2, bad_header).ok());
        ASSERT_EQ(update.step(), StepOutcome::done);
    }

    for (const JobId id : {bad_sha, bad_proxy, bad_header}) {
        JobOptions options;
        options.user_agent = "stale";
        const DbResult result = repository->load_job_options(id, options);
        ASSERT_FALSE(result.ok()) << id;
        EXPECT_EQ(result.error().code, DbErrorCode::corrupt) << id;
        // A failed read never surfaces partially loaded options.
        EXPECT_EQ(options.user_agent, "");
        EXPECT_TRUE(options.headers.empty());
    }
}

TEST(DownloadRepository, V3JobsLoadDefaultOptionsAfterUpgrade) {
    flowget::test::TempDir directory;
    const std::filesystem::path path = directory.path() / "queue.db";
    {
        const auto all = flowget::db::default_migrations();
        OpenOptions options;
        options.migrations = all.first(3);
        std::unique_ptr<Database> v3;
        const DbResult opened = Database::open(db_to_utf8(path), v3, options);
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        ASSERT_EQ(v3->schema_version(), 3);
        Statement insert;
        ASSERT_TRUE(v3->prepare("INSERT INTO downloads (url, output_path, state, priority, "
                                "created_at, updated_at, error_code, error_message, "
                                "rate_limit_bps) VALUES ('https://example.test/old', 'old.bin', "
                                "0, 0, 1, 1, '', '', 1234)",
                                insert)
                        .ok());
        ASSERT_EQ(insert.step(), StepOutcome::done);
    }

    const auto repository = open_repository(path);
    ASSERT_NE(repository, nullptr);
    ASSERT_EQ(repository->connection().schema_version(), 4);
    const DownloadJob old = require_job(*repository, 1);
    EXPECT_EQ(old.url, "https://example.test/old");
    EXPECT_EQ(old.rate_limit_bps, 1234U);

    JobOptions options;
    const DbResult loaded = repository->load_job_options(1, options);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(options.user_agent, "");
    EXPECT_FALSE(options.proxy.has_value());
    EXPECT_EQ(options.connections, 0);
    EXPECT_EQ(options.expected_sha256, "");
    EXPECT_TRUE(options.headers.empty());
}

} // namespace
