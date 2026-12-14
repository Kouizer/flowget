# ADR-0003 — SQLite is owned exclusively by the C++ core

- **Status:** Accepted
- **Date:** 2026-11-14
- **Deciders:** project owner, engineering

## Context

Both the Flutter side (list, settings) and the engine (segment bitmaps, checkpoints) need persistent
state. Two SQLite writers with two schemas is a classic source of `SQLITE_BUSY`, divergent
migrations, and resume bugs that only appear after a crash.

## Decision

The core owns the database file. Dart never opens it.

- Schema lives in `core/db/` with forward-only migrations tracked by `PRAGMA user_version`.
- WAL journal, `busy_timeout = 5000`, one writer (the engine thread).
- The engine checkpoints segment state every 250 ms and on pause/cancel/shutdown, with `fsync`
  before reporting success.
- The UI receives snapshots and events through the C ABI; it does not query SQL.
- Small UI-only preferences (theme, language, window geometry) use the platform preference store,
  not the download database.

## Consequences

- Crash recovery loses at most 250 ms of progress and can never leave a half-written bitmap.
- Query changes never require a Dart migration; the ABI is the contract.
- The UI cannot run ad-hoc queries. If a new view is needed, it becomes a snapshot field — a
  deliberate cost that keeps one source of truth.

## Rejected alternatives

| Option | Why rejected |
|---|---|
| Dart owns the DB (drift), engine asks via FFI | Chatty during checkpoints; engine cannot recover alone |
| Both write, different tables | Two migrations, two writers, no clear owner of invariants |
| Flat files per download | No queue queries, no atomic multi-field updates |

## Update 2026-12-14 (M2)

The queue database stores **job-level state only**: URL, output path, state, priority, settings,
failure reason and log events. Segment progress stays where M1 put it — in the `.flowget` sidecar
next to the output file, with the M1 checkpoint rhythm (worst-case loss is one checkpoint interval,
measured in S5a-2a/S5b). A job that is found in `running` on startup is resumed from its sidecar.

Two clarifications to the decision above:

- "One writer" means a **dedicated database writer thread**, not the engine thread. Each thread opens
  its own connection; the writer owns the write connection, readers own read connections (WAL).
- The "250 ms + fsync" rule applies to **database state transitions** (commit with `fsync`/WAL
  `synchronous=FULL` when a job changes state), not to the segment sidecar. The sidecar keeps the M1
  rhythm.
- `PRAGMA user_version` remains the migration rule; migrations are forward-only.

Concurrent download execution itself is ADR-0008. Secret storage is ADR-0009.

