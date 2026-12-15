#ifndef FLOWGET_TEST_DB_REPOSITORY_SUPPORT_H
#define FLOWGET_TEST_DB_REPOSITORY_SUPPORT_H

#include <flowget/db/download_repository.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace flowget::test {

inline std::string db_to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

inline std::filesystem::path db_from_utf8(std::string_view utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

inline std::unique_ptr<db::DownloadRepository>
open_repository(const std::filesystem::path& path, const db::OpenOptions& options = {}) {
    std::unique_ptr<db::DownloadRepository> repository;
    const db::DbResult result = db::DownloadRepository::open(db_to_utf8(path), repository, options);
    EXPECT_TRUE(result.ok()) << db::db_error_code_name(result.error().code) << ": "
                             << result.error().message;
    return repository;
}

inline db::JobId
enqueue_job(db::DownloadRepository& repository, std::int64_t now_ms, const NewJob& job) {
    db::JobId id = 0;
    const db::DbResult result = repository.enqueue(now_ms, job, id);
    EXPECT_TRUE(result.ok()) << db::db_error_code_name(result.error().code) << ": "
                             << result.error().message;
    return id;
}

inline DownloadJob require_job(db::DownloadRepository& repository, db::JobId id) {
    std::optional<DownloadJob> job;
    const db::DbResult result = repository.load(id, job);
    EXPECT_TRUE(result.ok()) << db::db_error_code_name(result.error().code) << ": "
                             << result.error().message;
    EXPECT_TRUE(job.has_value());
    return job.value_or(DownloadJob{});
}

} // namespace flowget::test

#endif /* FLOWGET_TEST_DB_REPOSITORY_SUPPORT_H */
