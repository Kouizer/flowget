#include <flowget/db/download_repository.h>
#include <flowget/download.h>
#include <flowget/error.h>
#include <flowget/resume_state.h>

#include "db_repository_support.h"
#include "support/temp_dir.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadJob;
using flowget::DownloadState;
using flowget::ErrorCode;
using flowget::JobUpdate;
using flowget::NewJob;
using flowget::ResumeSegment;
using flowget::ResumeState;
using flowget::db::DbResult;
using flowget::db::DownloadRepository;
using flowget::db::JobId;
using flowget::db::RecoveryReport;
using flowget::test::db_from_utf8;
using flowget::test::db_to_utf8;
using flowget::test::enqueue_job;
using flowget::test::open_repository;
using flowget::test::require_job;

JobUpdate make_update(JobId id,
                      DownloadState state,
                      std::int64_t now_ms,
                      ErrorCode code = ErrorCode::ok,
                      std::string message = {}) {
    JobUpdate update;
    update.id = id;
    update.state = state;
    update.error_code = code;
    update.error_message = std::move(message);
    update.updated_at_ms = now_ms;
    return update;
}

std::string write_valid_sidecar(const std::string& output_path, const std::string& url) {
    ResumeState state;
    state.url = url;
    state.total_bytes = 100;
    state.etag = "\"strong-etag\"";
    state.segments.push_back(ResumeSegment{0, 100, 40});
    const std::string json = flowget::serialize_resume_state(state);
    const std::string sidecar_path = flowget::resume_sidecar_path(output_path);
    std::ofstream file{db_from_utf8(sidecar_path), std::ios::binary | std::ios::trunc};
    EXPECT_TRUE(file.good());
    file << json;
    return sidecar_path;
}

std::string write_broken_sidecar(const std::string& output_path) {
    const std::string sidecar_path = flowget::resume_sidecar_path(output_path);
    std::ofstream file{db_from_utf8(sidecar_path), std::ios::binary | std::ios::trunc};
    EXPECT_TRUE(file.good());
    file << "{not valid json";
    return sidecar_path;
}

TEST(StartupRecovery, RequeuesOnlyRunningJobsAndReportsSidecarState) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    const auto output_path = [&directory](const std::string& name) {
        return db_to_utf8(directory.path() / (name + ".bin"));
    };

    const JobId queued = enqueue_job(
        *repository, 100, NewJob{"https://example.test/queued", output_path("queued"), 0});

    const std::string valid_path = output_path("valid");
    const JobId running_valid =
        enqueue_job(*repository, 100, NewJob{"https://example.test/valid", valid_path, 0});
    ASSERT_TRUE(repository->update(make_update(running_valid, DownloadState::running, 110)).ok());

    const std::string missing_path = output_path("missing");
    const JobId running_missing =
        enqueue_job(*repository, 100, NewJob{"https://example.test/missing", missing_path, 0});
    ASSERT_TRUE(repository->update(make_update(running_missing, DownloadState::running, 110)).ok());

    const std::string broken_path = output_path("broken");
    const JobId running_broken =
        enqueue_job(*repository, 100, NewJob{"https://example.test/broken", broken_path, 0});
    ASSERT_TRUE(repository->update(make_update(running_broken, DownloadState::running, 110)).ok());

    const std::string mismatch_path = output_path("mismatch");
    const JobId running_mismatch =
        enqueue_job(*repository, 100, NewJob{"https://example.test/requested", mismatch_path, 0});
    ASSERT_TRUE(
        repository->update(make_update(running_mismatch, DownloadState::running, 110)).ok());

    const JobId paused = enqueue_job(
        *repository, 100, NewJob{"https://example.test/paused", output_path("paused"), 0});
    ASSERT_TRUE(repository->update(make_update(paused, DownloadState::paused, 110)).ok());

    const JobId completed = enqueue_job(
        *repository, 100, NewJob{"https://example.test/completed", output_path("completed"), 0});
    ASSERT_TRUE(repository->update(make_update(completed, DownloadState::running, 110)).ok());
    ASSERT_TRUE(repository->update(make_update(completed, DownloadState::completed, 120)).ok());

    const JobId failed = enqueue_job(
        *repository, 100, NewJob{"https://example.test/failed", output_path("failed"), 0});
    ASSERT_TRUE(repository->update(make_update(failed, DownloadState::running, 110)).ok());
    ASSERT_TRUE(repository
                    ->update(make_update(
                        failed, DownloadState::failed, 120, ErrorCode::network, "connect failed"))
                    .ok());

    const JobId cancelled = enqueue_job(
        *repository, 100, NewJob{"https://example.test/cancelled", output_path("cancelled"), 0});
    ASSERT_TRUE(
        repository
            ->update(make_update(
                cancelled, DownloadState::cancelled, 120, ErrorCode::cancelled, "cancelled"))
            .ok());

    const std::string valid_sidecar = write_valid_sidecar(valid_path, "https://example.test/valid");
    const std::string broken_sidecar = write_broken_sidecar(broken_path);
    const std::string mismatch_sidecar =
        write_valid_sidecar(mismatch_path, "https://example.test/somewhere-else");

    RecoveryReport report;
    const DbResult recovered = repository->recover_on_startup(1000, report);
    ASSERT_TRUE(recovered.ok()) << recovered.error().message;

    ASSERT_EQ(report.requeued.size(), std::size_t{4});
    EXPECT_EQ(report.requeued[0].id, running_valid);
    EXPECT_TRUE(report.requeued[0].sidecar_resumable);
    EXPECT_EQ(report.requeued[1].id, running_missing);
    EXPECT_FALSE(report.requeued[1].sidecar_resumable);
    EXPECT_EQ(report.requeued[2].id, running_broken);
    EXPECT_FALSE(report.requeued[2].sidecar_resumable);
    EXPECT_EQ(report.requeued[3].id, running_mismatch);
    EXPECT_FALSE(report.requeued[3].sidecar_resumable);

    for (const JobId id : {running_valid, running_missing, running_broken, running_mismatch}) {
        const DownloadJob job = require_job(*repository, id);
        EXPECT_EQ(job.state, DownloadState::queued);
        EXPECT_EQ(job.error_code, ErrorCode::ok);
        EXPECT_TRUE(job.error_message.empty());
        EXPECT_EQ(job.updated_at_ms, 1000);
    }

    const DownloadJob queued_job = require_job(*repository, queued);
    EXPECT_EQ(queued_job.state, DownloadState::queued);
    EXPECT_EQ(queued_job.updated_at_ms, 100);
    const DownloadJob paused_job = require_job(*repository, paused);
    EXPECT_EQ(paused_job.state, DownloadState::paused);
    EXPECT_EQ(paused_job.updated_at_ms, 110);
    const DownloadJob completed_job = require_job(*repository, completed);
    EXPECT_EQ(completed_job.state, DownloadState::completed);
    EXPECT_EQ(completed_job.updated_at_ms, 120);
    const DownloadJob failed_job = require_job(*repository, failed);
    EXPECT_EQ(failed_job.state, DownloadState::failed);
    EXPECT_EQ(failed_job.error_code, ErrorCode::network);
    EXPECT_EQ(failed_job.error_message, "connect failed");
    EXPECT_EQ(failed_job.updated_at_ms, 120);
    const DownloadJob cancelled_job = require_job(*repository, cancelled);
    EXPECT_EQ(cancelled_job.state, DownloadState::cancelled);
    EXPECT_EQ(cancelled_job.error_code, ErrorCode::cancelled);
    EXPECT_EQ(cancelled_job.updated_at_ms, 120);

    // Recovery inspects the sidecars read-only and never deletes or rewrites them.
    EXPECT_TRUE(std::filesystem::exists(db_from_utf8(valid_sidecar)));
    EXPECT_TRUE(std::filesystem::exists(db_from_utf8(broken_sidecar)));
    EXPECT_TRUE(std::filesystem::exists(db_from_utf8(mismatch_sidecar)));

    // Second run: nothing is running, no row changes.
    RecoveryReport second;
    ASSERT_TRUE(repository->recover_on_startup(2000, second).ok());
    EXPECT_TRUE(second.requeued.empty());
    const DownloadJob after_second = require_job(*repository, running_valid);
    EXPECT_EQ(after_second.updated_at_ms, 1000);
    EXPECT_EQ(require_job(*repository, failed).state, DownloadState::failed);
}

TEST(StartupRecovery, MatchingSidecarIsReportedResumableEvenWhenUserinfoIsMasked) {
    flowget::test::TempDir directory;
    const auto repository = open_repository(directory.path() / "queue.db");
    ASSERT_NE(repository, nullptr);

    const std::string output_path = db_to_utf8(directory.path() / "file.bin");
    const JobId id = enqueue_job(
        *repository, 10, NewJob{"https://user:secret@example.test/file.bin", output_path, 0});
    ASSERT_TRUE(repository->update(make_update(id, DownloadState::running, 20)).ok());
    // The sidecar stores the URL with userinfo masked (S8d/S9a convention).
    const std::string sidecar =
        write_valid_sidecar(output_path, "https://***@example.test/file.bin");
    ASSERT_TRUE(std::filesystem::exists(db_from_utf8(sidecar)));

    RecoveryReport report;
    ASSERT_TRUE(repository->recover_on_startup(30, report).ok());
    ASSERT_EQ(report.requeued.size(), std::size_t{1});
    EXPECT_EQ(report.requeued[0].id, id);
    EXPECT_TRUE(report.requeued[0].sidecar_resumable);
    EXPECT_EQ(require_job(*repository, id).updated_at_ms, 30);
    EXPECT_TRUE(std::filesystem::exists(db_from_utf8(sidecar)));
}

} // namespace
