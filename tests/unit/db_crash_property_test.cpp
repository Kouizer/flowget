#include <flowget/db/download_repository.h>
#include <flowget/download.h>
#include <flowget/secret_mask.h>

#include "db_repository_support.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadJob;
using flowget::DownloadState;
using flowget::ErrorCode;
using flowget::JobUpdate;
using flowget::NewJob;
using flowget::db::DbResult;
using flowget::db::DownloadBatch;
using flowget::db::DownloadRepository;
using flowget::db::JobId;
using flowget::db::RecoveryReport;
using flowget::test::db_from_utf8;
using flowget::test::db_to_utf8;
using flowget::test::open_repository;

// Deterministic xorshift64: a failing seed can be replayed exactly.
class Rng {
public:
    explicit Rng(std::uint64_t seed) : state_(seed == 0 ? 0x9e3779b97f4a7c15ULL : seed) {}

    std::uint64_t next() {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 7;
        state_ ^= state_ << 17;
        return state_;
    }

    // Inclusive bounds.
    int range(int low, int high) {
        const auto span = static_cast<std::uint64_t>(high - low + 1);
        return low + static_cast<int>(next() % span);
    }

private:
    std::uint64_t state_;
};

std::vector<DownloadState> valid_targets(DownloadState from) {
    switch (from) {
    case DownloadState::queued:
        return {DownloadState::running, DownloadState::paused, DownloadState::cancelled};
    case DownloadState::running:
        return {DownloadState::queued,
                DownloadState::paused,
                DownloadState::completed,
                DownloadState::failed,
                DownloadState::cancelled};
    case DownloadState::paused:
        return {DownloadState::queued, DownloadState::cancelled};
    case DownloadState::failed:
        return {DownloadState::queued, DownloadState::cancelled};
    case DownloadState::completed:
        return {};
    case DownloadState::cancelled:
        return {};
    }
    return {};
}

constexpr std::array<ErrorCode, 9> kFailureCodes = {
    ErrorCode::invalid_argument,
    ErrorCode::out_of_memory,
    ErrorCode::not_found,
    ErrorCode::unsupported,
    ErrorCode::io,
    ErrorCode::network,
    ErrorCode::range_not_supported,
    ErrorCode::checksum_mismatch,
    ErrorCode::internal,
};

void apply_random_op(DownloadBatch& batch,
                     Rng& rng,
                     std::vector<DownloadJob>& model,
                     std::int64_t now_ms,
                     const std::string& output_prefix,
                     int& next_index) {
    std::vector<std::size_t> candidates;
    for (std::size_t index = 0; index < model.size(); ++index) {
        if (!valid_targets(model[index].state).empty()) {
            candidates.push_back(index);
        }
    }

    if (candidates.empty() || rng.range(0, 2) == 0) {
        const std::string name = "job-" + std::to_string(next_index++);
        NewJob job;
        job.url = "https://user:secret@example.test/" + name;
        job.output_path = output_prefix + "/" + name + ".bin";
        job.priority = rng.range(-3, 5);
        JobId id = 0;
        const DbResult result = batch.enqueue(now_ms, job, id);
        ASSERT_TRUE(result.ok()) << result.error().message;

        DownloadJob stored;
        stored.id = id;
        stored.url = job.url;
        stored.output_path = job.output_path;
        stored.state = DownloadState::queued;
        stored.priority = job.priority;
        stored.created_at_ms = now_ms;
        stored.updated_at_ms = now_ms;
        model.push_back(std::move(stored));
        return;
    }

    const std::size_t candidate_index =
        candidates[static_cast<std::size_t>(rng.range(0, static_cast<int>(candidates.size()) - 1))];
    DownloadJob& job = model[candidate_index];
    const std::vector<DownloadState> targets = valid_targets(job.state);
    const DownloadState target =
        targets[static_cast<std::size_t>(rng.range(0, static_cast<int>(targets.size()) - 1))];

    JobUpdate update;
    update.id = job.id;
    update.state = target;
    update.updated_at_ms = now_ms;
    if (target == DownloadState::failed) {
        update.error_code = kFailureCodes[static_cast<std::size_t>(
            rng.range(0, static_cast<int>(kFailureCodes.size()) - 1))];
        update.error_message =
            "failed at http://user:secret@example.test/file?token=raw-" + std::to_string(job.id);
    } else if (target == DownloadState::cancelled) {
        update.error_code = ErrorCode::cancelled;
        update.error_message = "cancelled while fetching http://user:secret@example.test/x";
    }

    const DbResult result = batch.update(update);
    ASSERT_TRUE(result.ok()) << result.error().message;
    job.state = target;
    job.error_code = update.error_code;
    job.error_message = update.error_message.empty()
                            ? std::string{}
                            : flowget::mask_urls_in_text(update.error_message);
    job.updated_at_ms = now_ms;
}

bool same_job(const DownloadJob& left, const DownloadJob& right) {
    return left.id == right.id && left.url == right.url && left.output_path == right.output_path &&
           left.state == right.state && left.priority == right.priority &&
           left.created_at_ms == right.created_at_ms && left.updated_at_ms == right.updated_at_ms &&
           left.error_code == right.error_code && left.error_message == right.error_message;
}

bool same_snapshot(std::vector<DownloadJob> left, std::vector<DownloadJob> right) {
    const auto by_id = [](const DownloadJob& a, const DownloadJob& b) { return a.id < b.id; };
    std::sort(left.begin(), left.end(), by_id);
    std::sort(right.begin(), right.end(), by_id);
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (!same_job(left[index], right[index])) {
            return false;
        }
    }
    return true;
}

std::vector<DownloadJob> load_snapshot(DownloadRepository& repository) {
    std::vector<DownloadJob> jobs;
    const DbResult result = repository.list(jobs);
    EXPECT_TRUE(result.ok()) << result.error().message;
    const auto by_id = [](const DownloadJob& a, const DownloadJob& b) { return a.id < b.id; };
    std::sort(jobs.begin(), jobs.end(), by_id);
    return jobs;
}

void verify_recovery(DownloadRepository& repository, std::vector<DownloadJob> before) {
    std::sort(before.begin(), before.end(), [](const DownloadJob& a, const DownloadJob& b) {
        return a.id < b.id;
    });

    std::vector<JobId> expected_requeued;
    for (const DownloadJob& job : before) {
        if (job.state == DownloadState::running) {
            expected_requeued.push_back(job.id);
        }
    }

    constexpr std::int64_t kRecoveryNow = 10'000'000;
    RecoveryReport report;
    const DbResult recovered = repository.recover_on_startup(kRecoveryNow, report);
    ASSERT_TRUE(recovered.ok()) << recovered.error().message;
    ASSERT_EQ(report.requeued.size(), expected_requeued.size());
    for (std::size_t index = 0; index < expected_requeued.size(); ++index) {
        EXPECT_EQ(report.requeued[index].id, expected_requeued[index]);
        EXPECT_FALSE(report.requeued[index].sidecar_resumable);
    }

    const std::vector<DownloadJob> after = load_snapshot(repository);
    ASSERT_EQ(after.size(), before.size());
    for (std::size_t index = 0; index < before.size(); ++index) {
        const DownloadJob& original = before[index];
        const DownloadJob& current = after[index];
        EXPECT_EQ(current.id, original.id);
        EXPECT_EQ(current.url, original.url);
        EXPECT_EQ(current.output_path, original.output_path);
        EXPECT_EQ(current.priority, original.priority);
        EXPECT_EQ(current.created_at_ms, original.created_at_ms);
        if (original.state == DownloadState::running) {
            EXPECT_EQ(current.state, DownloadState::queued);
            EXPECT_EQ(current.error_code, ErrorCode::ok);
            EXPECT_TRUE(current.error_message.empty());
            EXPECT_EQ(current.updated_at_ms, kRecoveryNow);
        } else {
            EXPECT_TRUE(same_job(original, current));
        }
    }

    RecoveryReport second;
    const DbResult second_result = repository.recover_on_startup(kRecoveryNow + 1, second);
    ASSERT_TRUE(second_result.ok()) << second_result.error().message;
    EXPECT_TRUE(second.requeued.empty());
    EXPECT_TRUE(same_snapshot(load_snapshot(repository), after));
}

bool copy_bytes(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code error;
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, error);
    return !error;
}

TEST(DbCrashProperty, RandomCutPointsRecoverACommittedPrefix) {
    constexpr int kSeeds = 48;
    int truncated_cases = 0;

    for (int seed = 1; seed <= kSeeds; ++seed) {
        SCOPED_TRACE(testing::Message() << "seed=" << seed);
        flowget::test::TempDir directory;
        const std::filesystem::path base = directory.path() / "queue.db";
        const std::filesystem::path exact = directory.path() / "exact.db";
        const std::filesystem::path torn = directory.path() / "torn.db";
        const std::string base_text = db_to_utf8(base);
        const std::filesystem::path wal = db_from_utf8(base_text + "-wal");

        // Schema first in its own connection, then closed: the main file holds the schema and the
        // following WAL contains only job transactions.
        {
            const auto setup = open_repository(base);
            ASSERT_NE(setup, nullptr);
        }
        ASSERT_FALSE(std::filesystem::exists(wal));

        auto repository = open_repository(base);
        ASSERT_NE(repository, nullptr);

        Rng rng(static_cast<std::uint64_t>(seed) * 0x9e3779b97f4a7c15ULL + 17);
        const std::string output_prefix = db_to_utf8(directory.path() / "out");
        std::vector<DownloadJob> model;
        std::vector<std::vector<DownloadJob>> snapshots;
        snapshots.push_back(model);
        int next_index = 0;
        std::int64_t now = 1'000;

        const int batch_count = rng.range(3, 8);
        for (int batch_number = 0; batch_number < batch_count; ++batch_number) {
            DownloadBatch batch;
            const DbResult begun = repository->begin_batch(batch);
            ASSERT_TRUE(begun.ok()) << begun.error().message;
            const int operations = rng.range(1, 4);
            for (int op = 0; op < operations; ++op) {
                apply_random_op(batch, rng, model, now++, output_prefix, next_index);
            }
            const DbResult committed = batch.commit();
            ASSERT_TRUE(committed.ok()) << committed.error().message;
            snapshots.push_back(model);
        }

        bool torn_has_loss = false;
        {
            // An uncommitted batch is open when the files are copied: its changes must never show
            // up in either copy after recovery. The batch is rolled back when this scope ends.
            DownloadBatch uncommitted;
            const DbResult begun = repository->begin_batch(uncommitted);
            ASSERT_TRUE(begun.ok()) << begun.error().message;
            std::vector<DownloadJob> extra_model = model;
            int extra_next = next_index;
            const int extra_ops = rng.range(1, 3);
            for (int op = 0; op < extra_ops; ++op) {
                apply_random_op(uncommitted, rng, extra_model, now++, output_prefix, extra_next);
            }

            ASSERT_TRUE(copy_bytes(base, exact));
            const std::filesystem::path exact_wal = db_from_utf8(db_to_utf8(exact) + "-wal");
            if (std::filesystem::exists(wal)) {
                ASSERT_TRUE(copy_bytes(wal, exact_wal));
            }

            ASSERT_TRUE(copy_bytes(base, torn));
            const std::filesystem::path torn_wal_path = db_from_utf8(db_to_utf8(torn) + "-wal");
            if (std::filesystem::exists(wal)) {
                ASSERT_TRUE(copy_bytes(wal, torn_wal_path));
                const std::uintmax_t wal_size = std::filesystem::file_size(wal);
                const auto cut = static_cast<std::uintmax_t>(
                    rng.next() % (static_cast<std::uint64_t>(wal_size) + 1U));
                if (cut < 32) {
                    // Crash before the WAL header was complete: SQLite sees no usable WAL.
                    std::error_code remove_error;
                    static_cast<void>(std::filesystem::remove(torn_wal_path, remove_error));
                    ASSERT_FALSE(remove_error) << remove_error.message();
                } else {
                    std::error_code resize_error;
                    std::filesystem::resize_file(torn_wal_path, cut, resize_error);
                    ASSERT_FALSE(resize_error) << resize_error.message();
                }
                torn_has_loss = cut < wal_size;
                if (torn_has_loss) {
                    ++truncated_cases;
                }
            }
        }

        repository.reset();

        // Untruncated copy: every committed batch survives; recovery only requeues running jobs.
        {
            const auto exact_repo = open_repository(exact);
            ASSERT_NE(exact_repo, nullptr);
            const std::vector<DownloadJob> loaded = load_snapshot(*exact_repo);
            EXPECT_TRUE(same_snapshot(loaded, model));
            verify_recovery(*exact_repo, loaded);
        }

        // Torn copy: SQLite WAL recovery must land on a committed snapshot, never a partial batch.
        {
            const auto torn_repo = open_repository(torn);
            ASSERT_NE(torn_repo, nullptr);
            const std::vector<DownloadJob> loaded = load_snapshot(*torn_repo);
            int matched = -1;
            for (std::size_t index = 0; index < snapshots.size(); ++index) {
                if (same_snapshot(loaded, snapshots[index])) {
                    matched = static_cast<int>(index);
                    break;
                }
            }
            ASSERT_GE(matched, 0) << "loaded state matches no committed snapshot";
            if (!torn_has_loss) {
                EXPECT_EQ(matched, static_cast<int>(snapshots.size()) - 1);
            } else {
                EXPECT_LE(matched, static_cast<int>(snapshots.size()) - 1);
            }
            verify_recovery(*torn_repo, loaded);
        }
    }

    EXPECT_GT(truncated_cases, 0);
}

} // namespace
