#ifndef FLOWGET_TEST_CRASH_SNAPSHOT_H
#define FLOWGET_TEST_CRASH_SNAPSHOT_H

#include <string>

namespace flowget::test {

// Copies a live SQLite WAL database (`db`, `db-wal`, `db-shm`) while the caller runs on the
// manager thread at a quiescent point (no SQLite call in progress). Missing side files in the
// source are removed in the destination so the copy is a self-contained snapshot.
struct SnapshotResult {
    bool ok = false;
    std::string error;
};

[[nodiscard]] SnapshotResult copy_database_snapshot(const std::string& source_db_utf8,
                                                    const std::string& dest_db_utf8);

} // namespace flowget::test

#endif /* FLOWGET_TEST_CRASH_SNAPSHOT_H */
