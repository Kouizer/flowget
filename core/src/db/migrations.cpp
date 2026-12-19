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

// Schema v2 (S9b): the remaining job columns and the scheduler's queue index. The defaults keep
// every v1 row valid: an empty error_code reads as ErrorCode::ok and an empty error_message as no
// message. `priority DESC, created_at ASC, id ASC` matches list_jobs()/the scheduler order.
constexpr std::string_view kSchemaV2 = R"sql(
ALTER TABLE downloads ADD COLUMN error_code TEXT NOT NULL DEFAULT '';
ALTER TABLE downloads ADD COLUMN error_message TEXT NOT NULL DEFAULT '';
CREATE INDEX downloads_by_state_priority ON downloads(state, priority DESC, created_at, id);
)sql";

// Schema v3 (S9d): per-download throttle in bytes per second. Existing rows get 0 (unlimited).
// Negative values are rejected on every read as corrupt instead of a CHECK, matching the existing
// state/error validation style.
constexpr std::string_view kSchemaV3 = R"sql(
ALTER TABLE downloads ADD COLUMN rate_limit_bps INTEGER NOT NULL DEFAULT 0;
)sql";

// Schema v4 (S9e): persistent per-job options. `proxy` NULL means "no per-job choice" (fall back
// to the global setting/environment), '' means "explicitly disabled" and any other value is the
// proxy URL (DownloadOptions::proxy semantics). Header names are stored lowercase; both tables
// cascade with the owning job row so a removed job leaves no option data behind.
constexpr std::string_view kSchemaV4 = R"sql(
CREATE TABLE job_options (
    download_id INTEGER PRIMARY KEY REFERENCES downloads(id) ON DELETE CASCADE,
    user_agent TEXT NOT NULL DEFAULT '',
    proxy TEXT,
    connections INTEGER NOT NULL DEFAULT 0 CHECK (connections BETWEEN 0 AND 64),
    expected_sha256 TEXT NOT NULL DEFAULT ''
);

CREATE TABLE job_headers (
    download_id INTEGER NOT NULL REFERENCES downloads(id) ON DELETE CASCADE,
    name TEXT NOT NULL,
    value TEXT NOT NULL,
    PRIMARY KEY (download_id, name)
);
)sql";

} // namespace

std::span<const Migration> default_migrations() noexcept {
    static constexpr std::array<Migration, 4> kMigrations{
        Migration{1, kSchemaV1},
        Migration{2, kSchemaV2},
        Migration{3, kSchemaV3},
        Migration{4, kSchemaV4},
    };
    return kMigrations;
}

} // namespace flowget::db
