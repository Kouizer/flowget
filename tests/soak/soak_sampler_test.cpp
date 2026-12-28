#include "soak/soak_sampler.h"
#include "support/temp_dir.h"

#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace flowget::soak {
namespace {

std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> cells;
    std::string cell;
    std::istringstream stream(line);
    while (std::getline(stream, cell, ',')) {
        cells.push_back(cell);
    }
    if (!line.empty() && line.back() == ',') {
        cells.emplace_back();
    }
    return cells;
}

std::vector<std::vector<std::string>> read_csv(const std::filesystem::path& path) {
    std::ifstream input(path);
    std::vector<std::vector<std::string>> rows;
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        rows.push_back(split_csv_line(line));
    }
    return rows;
}

struct FakeTime {
    std::int64_t wall = 1'700'000'000'000;
    std::int64_t mono = 100'000;
};

SampleClock fake_clock(FakeTime& time) {
    return SampleClock{[&time] { return time.wall; }, [&time] { return time.mono; }};
}

TEST(SoakSampler, ProcessMetricsAreReasonable) {
    const ProcessMetrics metrics = read_process_metrics();
    EXPECT_GT(metrics.mem_bytes, 0);
    EXPECT_GT(metrics.handle_count, 0);
    EXPECT_GE(metrics.threads_raw, 1);
    EXPECT_GE(metrics.threads_filtered, 1);
    EXPECT_GE(metrics.threads_raw, metrics.threads_filtered);
#ifdef _WIN32
    EXPECT_GT(metrics.working_set_bytes, 0);
#else
    EXPECT_GT(metrics.rss_anon_bytes, 0);
#endif
}

TEST(SoakSampler, WritesHeaderAndRowWithAllColumns) {
    test::TempDir temp_dir;
    FakeTime time;
    const std::filesystem::path samples = temp_dir.path() / "samples.csv";
    const std::filesystem::path db = temp_dir.path() / "soak.db";
    SoakSampler sampler(samples, db, 1000, fake_clock(time));
    sampler.set_incarnation(3);
    sampler.set_phase("steady");
    SampleExtra extra;
    extra.queued = 4;
    extra.running = 2;
    extra.paused = 1;
    extra.completed_total = 11;
    extra.failed_total = 2;
    extra.cancelled_total = 1;
    extra.tracked_jobs = 7;
    extra.max_concurrent = 4;
    ASSERT_TRUE(sampler.sample_now("start", extra));
    EXPECT_EQ(sampler.rows_written(), 1);

    const auto rows = read_csv(samples);
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(rows[0].size(), 29U);
    EXPECT_EQ(rows[1].size(), 29U);
    const auto& header = rows[1];
    // Column order is the analyzer contract (scripts/soak/test_analyze.py SAMPLE_COLUMNS).
    EXPECT_EQ(header[0], "1700000000000");
    EXPECT_EQ(header[1], "100000");
    EXPECT_EQ(header[2], "1000");
    EXPECT_EQ(header[3], "steady");
    EXPECT_EQ(header[4], "start");
    EXPECT_EQ(header[5], "3");
    EXPECT_EQ(header[6], "0");
    EXPECT_GT(std::stoll(header[7]), 0);  // mem_bytes
    EXPECT_GT(std::stoll(header[10]), 0); // handle_count
    EXPECT_GE(std::stoll(header[11]), 1); // threads_raw
    EXPECT_GE(std::stoll(header[12]), 1); // threads_filtered
    EXPECT_EQ(header[13], "0");           // db_bytes (missing file)
    EXPECT_EQ(header[14], "0");           // wal_bytes
    EXPECT_EQ(header[15], "4");           // queued
    EXPECT_EQ(header[16], "2");
    EXPECT_EQ(header[17], "1");
    EXPECT_EQ(header[18], "11");
    EXPECT_EQ(header[19], "2");
    EXPECT_EQ(header[20], "1");
    EXPECT_EQ(header[21], "7");
    EXPECT_EQ(header[22], "4");
    EXPECT_EQ(header[23], "");  // integrity
    EXPECT_EQ(header[24], "0"); // gap
    EXPECT_EQ(header[25], "0"); // suspend
    EXPECT_EQ(header[26], "");  // lock_ms
    EXPECT_EQ(header[27], "");  // lock_free
    EXPECT_EQ(header[28], "");  // orphans

    const std::string expected_header = kSamplesHeader;
    std::ifstream raw(samples);
    std::string first_line;
    std::getline(raw, first_line);
    if (!first_line.empty() && first_line.back() == '\r') {
        first_line.pop_back();
    }
    EXPECT_EQ(first_line, expected_header);
}

TEST(SoakSampler, FlagsGapAndSuspendFromConsecutiveSamples) {
    test::TempDir temp_dir;
    FakeTime time;
    const std::filesystem::path samples = temp_dir.path() / "samples.csv";
    SoakSampler sampler(samples, temp_dir.path() / "soak.db", 1000, fake_clock(time));
    SampleExtra extra;
    extra.integrity = "";

    ASSERT_TRUE(sampler.sample_now("start", extra)); // t0: no previous
    time.wall += 1000;
    time.mono += 1000;
    ASSERT_TRUE(sampler.sample_now("periodic", extra)); // normal
    time.wall += 4000;
    time.mono += 4000;
    ASSERT_TRUE(sampler.sample_now("periodic", extra)); // gap only (> 3x period)
    time.wall += 5000;
    time.mono += 1000;
    ASSERT_TRUE(sampler.sample_now("periodic", extra)); // gap + suspend (drift 4000)
    time.wall += 1000;
    time.mono += 1000;
    ASSERT_TRUE(sampler.sample_now("quiescent", extra)); // recovered

    const auto rows = read_csv(samples);
    ASSERT_EQ(rows.size(), 6U);
    EXPECT_EQ(rows[1][24], "0");
    EXPECT_EQ(rows[1][25], "0");
    EXPECT_EQ(rows[2][24], "0");
    EXPECT_EQ(rows[2][25], "0");
    EXPECT_EQ(rows[3][24], "1");
    EXPECT_EQ(rows[3][25], "0");
    EXPECT_EQ(rows[4][24], "1");
    EXPECT_EQ(rows[4][25], "1");
    EXPECT_EQ(rows[5][24], "0");
    EXPECT_EQ(rows[5][25], "0");
}

TEST(SoakSampler, AppendsAcrossRestartWithoutDuplicatingTheHeader) {
    test::TempDir temp_dir;
    FakeTime time;
    const std::filesystem::path samples = temp_dir.path() / "samples.csv";
    const std::filesystem::path db = temp_dir.path() / "soak.db";
    SampleExtra extra;
    {
        SoakSampler first(samples, db, 1000, fake_clock(time));
        first.set_incarnation(1);
        first.set_phase("steady");
        ASSERT_TRUE(first.sample_now("final", extra));
    }
    time.wall += 5'000;
    time.mono += 5'000;
    {
        SoakSampler second(samples, db, 1000, fake_clock(time));
        second.set_incarnation(2);
        second.set_phase("chaos");
        ASSERT_TRUE(second.sample_now("start", extra));
    }
    const auto rows = read_csv(samples);
    ASSERT_EQ(rows.size(), 3U);
    EXPECT_EQ(rows[1][5], "1");
    EXPECT_EQ(rows[1][3], "steady");
    EXPECT_EQ(rows[2][5], "2");
    EXPECT_EQ(rows[2][3], "chaos");
    EXPECT_EQ(rows[2][24], "0"); // first row of a new process has no in-process previous
}

TEST(SoakSampler, DropsUnterminatedTrailingRowBeforeAppending) {
    test::TempDir temp_dir;
    FakeTime time;
    const std::filesystem::path samples = temp_dir.path() / "samples.csv";
    const std::filesystem::path db = temp_dir.path() / "soak.db";
    SampleExtra extra;
    {
        SoakSampler first(samples, db, 1000, fake_clock(time));
        ASSERT_TRUE(first.sample_now("start", extra));
    }
    {
        // Simulate a kill in the middle of a row: no trailing newline, partial columns.
        std::ofstream append(samples, std::ios::app | std::ios::binary);
        append << "1700000005000,105000,1000,steady,perio";
    }
    {
        SoakSampler second(samples, db, 1000, fake_clock(time));
        ASSERT_TRUE(second.sample_now("periodic", extra));
    }
    const auto rows = read_csv(samples);
    ASSERT_EQ(rows.size(), 3U);
    EXPECT_EQ(rows[0].size(), 29U); // header
    EXPECT_EQ(rows[1].size(), 29U); // start row kept
    EXPECT_EQ(rows[2].size(), 29U); // fresh row, not glued to the fragment
    EXPECT_EQ(rows[2][4], "periodic");

    // A non-terminated header (crash before the first newline) is replaced, not kept as garbage.
    const std::filesystem::path empty_header = temp_dir.path() / "partial_header.csv";
    {
        std::ofstream write(empty_header, std::ios::binary);
        write << "wall_ms,mono_ms";
    }
    {
        SoakSampler third(empty_header, db, 1000, fake_clock(time));
        ASSERT_TRUE(third.sample_now("start", extra));
    }
    const auto repaired = read_csv(empty_header);
    ASSERT_EQ(repaired.size(), 2U);
    EXPECT_EQ(repaired[0].size(), 29U);
    EXPECT_EQ(repaired[1].size(), 29U);
}

TEST(SoakSampler, FileSizeBytesHandlesMissingAndExistingFiles) {
    test::TempDir temp_dir;
    const std::filesystem::path path = temp_dir.path() / "data.bin";
    EXPECT_EQ(file_size_bytes(path), 0);
    {
        std::ofstream output(path, std::ios::binary);
        output << "1234567";
    }
    EXPECT_EQ(file_size_bytes(path), 7);
}

} // namespace
} // namespace flowget::soak
