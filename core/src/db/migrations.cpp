#include <flowget/db/database.h>

#include <array>

namespace flowget::db {

namespace {

// Schema v1 (S9a). Job-level state only (ADR-0003 update); segment progress stays in the .flowget
// sidecar. S9b adds the remaining job columns with a v2 migration, which exercises the framework on
// real data instead of only in tests.
//
// * `downloads.state` is a small integer owned by the S9b job model: 0 queued, 1 running, 2 paused,
//   3 completed, 4 failed, 5 cancelled; 6-7 reserved. The CHECK keeps a typo or a future enum value
//   from being stored without a migration.
// * Timestamps are Unix milliseconds (UTC), not SQLite's text dates: they sort as integers and need
//   no locale-dependent parsing.
// * `log_events.download_id` is nullable on purpose — an event about the queue itself has no job.
//   ON DELETE SET NULL keeps history when a job is deleted.
constexpr std::string_view kSchemaV1 = R"sql(
CREATE TABLE downloads (
    id INTEGER PRIMARY KEY,
    url TEXT NOT NULL,
    output_path TEXT NOT NULL,
    state INTEGER NOT NULL CHECK (state BETWEEN 0 AND 7),
    priority INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL
);

CREATE TABLE settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE log_events (
    id INTEGER PRIMARY KEY,
    ts INTEGER NOT NULL,
    level INTEGER NOT NULL,
    download_id INTEGER REFERENCES downloads(id) ON DELETE SET NULL,
    message TEXT NOT NULL
);

CREATE INDEX log_events_by_time ON log_events(ts);
)sql";

} // namespace

std::span<const Migration> default_migrations() noexcept {
    static constexpr std::array<Migration, 1> kMigrations{
        Migration{1, kSchemaV1},
    };
    return kMigrations;
}

} // namespace flowget::db
