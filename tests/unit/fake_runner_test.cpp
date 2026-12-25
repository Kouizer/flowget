// S9f3: seeded deterministic fake runner (tests/support/fake_runner.h): per-job plan derived from
// seed + job key, deterministic content digest, event log, named injection points and file/sidecar
// resume behaviour used by the 500-job simulation and the crash-recovery property tests.

#include <flowget/download_job.h>
#include <flowget/resume_state.h>
#include <flowget/sha256.h>

#include "support/fake_runner.h"
#include "support/temp_dir.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadOptions;
using flowget::DownloadSummary;
using flowget::ErrorCode;
using flowget::HttpError;
using flowget::resume_sidecar_path;
using flowget::resume_sidecar_temp_path;
using flowget::test::FakeInjectionContext;
using flowget::test::FakeOutcome;
using flowget::test::FakeRunner;
using flowget::test::FakeRunnerEvent;
using flowget::test::FakeRunnerEventKind;
using flowget::test::FakeRunnerLog;
using flowget::test::FakeRunnerOptions;
using flowget::test::InjectionPoint;
using flowget::test::TempDir;
using flowget::test::fake_content;
using flowget::test::fake_content_digest;
using flowget::test::fake_job_plan;
using flowget::test::injection_point_name;
using flowget::test::make_fake_job;
using flowget::test::utf8_path;

std::string read_bytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

std::filesystem::path directory_path(const TempDir& directory, std::uint64_t key) {
    return directory.path() / ("job-" + std::to_string(key) + ".bin");
}

std::string options_for(const TempDir& directory, std::uint64_t key) {
    const flowget::NewJob job =
        make_fake_job(key, directory.path(), /*priority=*/0, /*rate_limit_bps=*/0);
    // make_fake_job derives the output path from the job key; tests use one directory per run.
    return job.output_path;
}

DownloadOptions make_options(const TempDir& directory, std::uint64_t key) {
    const flowget::NewJob job =
        make_fake_job(key, directory.path(), /*priority=*/0, /*rate_limit_bps=*/0);
    DownloadOptions options;
    options.url = job.url;
    options.output_path = job.output_path;
    return options;
}

FakeRunnerOptions base_options(std::uint64_t seed) {
    FakeRunnerOptions options;
    options.seed = seed;
    return options;
}

FakeRunnerEventKind last_kind(const std::vector<FakeRunnerEvent>& events) {
    EXPECT_FALSE(events.empty());
    return events.empty() ? FakeRunnerEventKind::cancelled : events.back().kind;
}

// Runs one job to completion with a fresh runner/log, returning summary + log.
struct RunResult {
    DownloadSummary summary;
    std::shared_ptr<FakeRunnerLog> log;
    std::vector<FakeRunnerEvent> events;
};

RunResult run_once(std::uint64_t /*seed*/,
                   std::uint64_t key,
                   FakeRunnerOptions options,
                   const TempDir& directory) {
    auto log = std::make_shared<FakeRunnerLog>();
    FakeRunner runner(options, log);
    const DownloadOptions request = make_options(directory, key);
    RunResult result;
    result.summary = runner(request, flowget::ProgressCallback{}, nullptr);
    result.log = log;
    result.events = log->events();
    return result;
}

TEST(FakeRunnerTest, InjectionPointNamesAreStable) {
    EXPECT_STREQ(injection_point_name(InjectionPoint::before_start), "before_start");
    EXPECT_STREQ(injection_point_name(InjectionPoint::mid_download), "mid_download");
    EXPECT_STREQ(injection_point_name(InjectionPoint::after_complete_before_db_update),
                 "after_complete_before_db_update");
    EXPECT_STREQ(injection_point_name(InjectionPoint::during_db_update), "during_db_update");
}

TEST(FakeRunnerTest, SameSeedProducesIdenticalEventSequenceAndContent) {
    const std::uint64_t keys[] = {1, 7, 123};
    const std::uint64_t seeds[] = {1, 42};

    for (const std::uint64_t seed : seeds) {
        for (const std::uint64_t key : keys) {
            TempDir first_dir;
            TempDir second_dir;
            FakeRunnerOptions options = base_options(seed);
            options.force_outcome = FakeOutcome::success;

            const RunResult first = run_once(seed, key, options, first_dir);
            const RunResult second = run_once(seed, key, options, second_dir);

            ASSERT_FALSE(first.events.empty());
            ASSERT_EQ(first.events.size(), second.events.size())
                << "seed=" << seed << " key=" << key;
            for (std::size_t index = 0; index < first.events.size(); ++index) {
                const FakeRunnerEvent& left = first.events[index];
                const FakeRunnerEvent& right = second.events[index];
                EXPECT_EQ(left.kind, right.kind) << "seed=" << seed << " key=" << key;
                EXPECT_EQ(left.job_key, right.job_key);
                EXPECT_EQ(left.chunk_index, right.chunk_index);
                EXPECT_EQ(left.chunk_count, right.chunk_count);
                EXPECT_EQ(left.bytes_written, right.bytes_written);
                EXPECT_EQ(left.total_bytes, right.total_bytes);
                EXPECT_EQ(left.detail, right.detail);
            }
            EXPECT_EQ(first.events.front().kind, FakeRunnerEventKind::started);
            EXPECT_EQ(last_kind(first.events), FakeRunnerEventKind::completed);
            EXPECT_TRUE(first.summary.ok());
            EXPECT_EQ(first.summary.actual_sha256, fake_content_digest(key));

            const std::string first_content =
                read_bytes(directory_path(first_dir, key));
            const std::string second_content =
                read_bytes(directory_path(second_dir, key));
            EXPECT_EQ(first_content, second_content);
            EXPECT_EQ(first_content, fake_content(key));
            EXPECT_EQ(flowget::Sha256::hex_digest(first_content.data(), first_content.size()),
                      fake_content_digest(key));
            EXPECT_FALSE(std::filesystem::exists(
                resume_sidecar_path(utf8_path(directory_path(first_dir, key)))));
        }
    }
}

TEST(FakeRunnerTest, DifferentSeedsCanChangePlanAndOutcome) {
    bool saw_change = false;
    const FakeRunnerOptions first_options = base_options(11);
    for (std::uint64_t seed = 12; seed < 40; ++seed) {
        const auto first = fake_job_plan(11, 5, first_options);
        const auto other = fake_job_plan(seed, 5, base_options(seed));
        if (first.chunk_count != other.chunk_count || first.outcome != other.outcome) {
            saw_change = true;
            break;
        }
    }
    EXPECT_TRUE(saw_change);
    // Same seed and key always yield the same plan.
    const auto a = fake_job_plan(11, 5, first_options);
    const auto b = fake_job_plan(11, 5, first_options);
    EXPECT_EQ(a.chunk_count, b.chunk_count);
    EXPECT_EQ(a.outcome, b.outcome);
    EXPECT_EQ(a.total_bytes, b.total_bytes);
}

TEST(FakeRunnerTest, HooksFireInOrderAndMidDownloadCanAbort) {
    TempDir directory;
    std::vector<std::string> points;
    FakeRunnerOptions options = base_options(9);
    options.force_outcome = FakeOutcome::success;
    options.min_chunks = 4;
    options.max_chunks = 4;
    options.on_injection = [&points](const FakeInjectionContext& context) {
        points.push_back(injection_point_name(context.point));
        EXPECT_EQ(context.job_key, 3U);
        if (context.point == InjectionPoint::mid_download) {
            ASSERT_NE(context.abort, nullptr);
            context.abort->store(true);
        }
    };

    const RunResult aborted = run_once(9, 3, options, directory);
    ASSERT_EQ(points.size(), 2U);
    EXPECT_EQ(points[0], "before_start");
    EXPECT_EQ(points[1], "mid_download");
    EXPECT_EQ(last_kind(aborted.events), FakeRunnerEventKind::cancelled);
    EXPECT_EQ(aborted.summary.http.error, HttpError::aborted);
    EXPECT_NE(aborted.summary.http.error, HttpError::none);

    const std::string output_path = options_for(directory, 3);
    const std::filesystem::path output = flowget::test::path_from_utf8(output_path);
    const std::uintmax_t partial_size = std::filesystem::file_size(output);
    EXPECT_GT(partial_size, 0U);
    EXPECT_LT(partial_size, fake_content(3).size());
    const std::filesystem::path sidecar =
        flowget::test::path_from_utf8(resume_sidecar_path(output_path));
    EXPECT_TRUE(std::filesystem::exists(sidecar));
    const std::filesystem::path sidecar_temp =
        flowget::test::path_from_utf8(resume_sidecar_temp_path(output_path));
    EXPECT_FALSE(std::filesystem::exists(sidecar_temp));

    // Second attempt resumes from the durable sidecar and completes the same content.
    FakeRunnerOptions resume_options = base_options(9);
    resume_options.force_outcome = FakeOutcome::success;
    resume_options.min_chunks = 4;
    resume_options.max_chunks = 4;
    FakeRunnerLog resume_log;
    FakeRunner runner(resume_options, nullptr);
    const DownloadSummary resumed = runner(make_options(directory, 3),
                                           flowget::ProgressCallback{},
                                           nullptr);
    EXPECT_TRUE(resumed.ok());
    EXPECT_TRUE(resumed.resumed);
    EXPECT_EQ(resumed.resumed_from_bytes, static_cast<std::int64_t>(partial_size));
    EXPECT_EQ(resumed.actual_sha256, fake_content_digest(3));
    EXPECT_EQ(read_bytes(output), fake_content(3));
    EXPECT_FALSE(std::filesystem::exists(sidecar));
}

TEST(FakeRunnerTest, OutcomesMapToExpectedSummariesAndEvents) {
    {
        TempDir directory;
        FakeRunnerOptions options = base_options(5);
        options.force_outcome = FakeOutcome::transient_error;
        const RunResult result = run_once(5, 21, options, directory);
        EXPECT_EQ(result.summary.http.error, HttpError::connect);
        EXPECT_EQ(flowget::job_result_from_summary(result.summary).state,
                  flowget::DownloadState::failed);
        EXPECT_EQ(flowget::job_result_from_summary(result.summary).error_code,
                  ErrorCode::network);
        EXPECT_EQ(last_kind(result.events), FakeRunnerEventKind::failed);
    }
    {
        TempDir directory;
        FakeRunnerOptions options = base_options(5);
        options.force_outcome = FakeOutcome::permanent_error;
        const RunResult result = run_once(5, 22, options, directory);
        EXPECT_EQ(result.summary.http.error, HttpError::http_status);
        EXPECT_EQ(result.summary.http.response.status, 404L);
        const flowget::DownloadJobResult mapped =
            flowget::job_result_from_summary(result.summary);
        EXPECT_EQ(mapped.state, flowget::DownloadState::failed);
        EXPECT_EQ(mapped.error_code, ErrorCode::not_found);
        EXPECT_EQ(last_kind(result.events), FakeRunnerEventKind::failed);
        EXPECT_FALSE(std::filesystem::exists(
            flowget::test::path_from_utf8(options_for(directory, 22))));
    }
    {
        TempDir directory;
        FakeRunnerOptions options = base_options(5);
        options.force_outcome = FakeOutcome::success;
        const RunResult result = run_once(5, 23, options, directory);
        EXPECT_TRUE(result.summary.ok());
        const flowget::DownloadJobResult mapped =
            flowget::job_result_from_summary(result.summary);
        EXPECT_EQ(mapped.state, flowget::DownloadState::completed);
        EXPECT_EQ(mapped.error_code, ErrorCode::ok);
        EXPECT_EQ(result.summary.bytes_written,
                  static_cast<std::int64_t>(fake_content(23).size()));
        EXPECT_EQ(result.summary.http.response.content_length,
                  static_cast<std::int64_t>(fake_content(23).size()));
        EXPECT_EQ(last_kind(result.events), FakeRunnerEventKind::completed);
    }
}

TEST(FakeRunnerTest, CancellationStopsBeforeWritingAndAbortedSummary) {
    TempDir directory;
    std::atomic<bool> cancel{true};
    FakeRunnerOptions options = base_options(77);
    options.force_outcome = FakeOutcome::success;
    FakeRunner runner(options);
    const DownloadSummary summary = runner(make_options(directory, 99),
                                           flowget::ProgressCallback{},
                                           &cancel);
    EXPECT_EQ(summary.http.error, HttpError::aborted);
    EXPECT_FALSE(std::filesystem::exists(
        flowget::test::path_from_utf8(options_for(directory, 99))));
}

TEST(FakeRunnerTest, SeedSelectionHelpersUseFakeJobUrls) {
    TempDir directory;
    const flowget::NewJob job =
        make_fake_job(314, directory.path(), /*priority=*/2, /*rate_limit_bps=*/4096);
    EXPECT_EQ(job.priority, 2);
    EXPECT_EQ(job.rate_limit_bps, 4096U);
    EXPECT_NE(job.url.find("314"), std::string::npos);
    const std::filesystem::path output = flowget::test::path_from_utf8(job.output_path);
    EXPECT_EQ(output.filename().string().find("314") != std::string::npos, true);
}

} // namespace
