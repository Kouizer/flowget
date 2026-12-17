#include <flowget/download_manager.h>

#include <memory>
#include <utility>

namespace flowget {

struct DownloadManager::Impl {
    ManagerOptions options;
};

DownloadManager::DownloadManager(ManagerOptions options)
    : impl_(std::make_unique<Impl>(Impl{std::move(options)})) {}

DownloadManager::~DownloadManager() = default;

db::DbResult DownloadManager::start() {
    return db::DbResult{db::DbError{db::DbErrorCode::internal, 0, "not implemented"}};
}

void DownloadManager::stop() {}

bool DownloadManager::is_running() const noexcept {
    return false;
}

db::DbResult DownloadManager::enqueue(const NewJob& job, db::JobId& out_id) {
    static_cast<void>(job);
    out_id = 0;
    return db::DbResult{db::DbError{db::DbErrorCode::internal, 0, "not implemented"}};
}

db::DbResult DownloadManager::pause(db::JobId id) {
    static_cast<void>(id);
    return db::DbResult{db::DbError{db::DbErrorCode::internal, 0, "not implemented"}};
}

db::DbResult DownloadManager::resume(db::JobId id) {
    static_cast<void>(id);
    return db::DbResult{db::DbError{db::DbErrorCode::internal, 0, "not implemented"}};
}

db::DbResult DownloadManager::cancel(db::JobId id, bool delete_partial) {
    static_cast<void>(id);
    static_cast<void>(delete_partial);
    return db::DbResult{db::DbError{db::DbErrorCode::internal, 0, "not implemented"}};
}

db::DbResult DownloadManager::remove(db::JobId id, bool delete_files) {
    static_cast<void>(id);
    static_cast<void>(delete_files);
    return db::DbResult{db::DbError{db::DbErrorCode::internal, 0, "not implemented"}};
}

db::DbResult DownloadManager::set_max_concurrent(int max_concurrent) {
    static_cast<void>(max_concurrent);
    return db::DbResult{db::DbError{db::DbErrorCode::internal, 0, "not implemented"}};
}

std::optional<JobSnapshot> DownloadManager::snapshot(db::JobId id) const {
    static_cast<void>(id);
    return std::nullopt;
}

std::vector<JobSnapshot> DownloadManager::list_snapshots() const {
    return {};
}

} // namespace flowget
