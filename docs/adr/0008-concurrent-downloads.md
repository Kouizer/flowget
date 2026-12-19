# ADR-0008 — Concurrent downloads run one thread per active job

- **Status:** Accepted
- **Date:** 2026-12-14
- **Deciders:** project owner, engineering

## Context

The M1 engine is synchronous: `Downloader::download` runs one download to completion and drives its
own `curl_multi` event loop, with up to 16 segment transfers inside it. ADR-0001 says the multi
handle is "driven from a single engine thread", which was exactly right for one download and says
nothing about several downloads at once.

M2 introduces a queue. Two ways to get concurrency:

1. Keep the synchronous downloader and give each active job its own thread.
2. Rewrite the engine as a state machine over one shared `curl_multi`, with all jobs multiplexed in a
   single loop.

Option 2 replaces roughly 1,400 lines of engine, resume, retry and dynamic-split logic whose M1
behaviour is backed by measurements (S5–S8). Option 1 reuses that logic unchanged, at the price of
one thread per active download.

## Decision

Each active download runs the existing synchronous `Downloader` in **its own thread**, with its own
`curl_multi` handle. A download manager above the queue owns a thread pool whose size is the global
concurrent-download limit; it starts, pauses, resumes and cancels jobs, and it is the only component
that decides how many run at once.

Shared resources are explicit, thread-safe objects:

- **Global rate limit** — one shared `RateLimiter` handed to every job (S9d). Per-download limits are
  composed on top of it.
- **Global connection budget** — a shared budget that caps total concurrent transfers across jobs
  (S9c), on top of the per-job `ConnectionBudget` from S6b2.
- **Database access** — a dedicated database writer thread; no engine thread touches the connection
  (see the ADR-0003 update).
- **Log events** — an event sink that serialises writes per database connection.

Hash verification stays inside the job that produced the file, so it blocks only that job's thread
(S8e measured ≈0.4 s wall for 512 MiB).

## S9d note — shared hierarchical global rate limiter (2026-12-19)

The global rate limit is one `RateLimiter` parent owned by `DownloadManager` and kept alive by
`shared_ptr` in every child. Each started job gets its own child limiter (persisted per-job
`rate_limit_bps`, 0 = unlimited) under that shared parent. If an `OptionsProvider` supplies its own
limiter it is used as-is and is not re-parented or retuned (S9e seam).

`try_consume` is atomic across child and parent: both limited buckets must have a positive balance
and only then are both charged; a refusal charges neither. `time_until_available` is the maximum of
the two waits. Lock order is child → parent (a parent never calls a child) and every limiter mutex
is a leaf lock: manager locks are never held while calling a limiter. `set_rate` changes rate and
capacity under the mutex and clamps the balance to the new capacity, so `set_global_rate` affects
all running jobs immediately and persists `rate.global_bps` (0 is a valid persisted value meaning
unlimited; only `queue.max_concurrent` rejects 0). `unlimited()` and `effective_capacity()` scan
the parent chain iteratively so receive-buffer sizing uses `min(child, parent)` and an unlimited
child under a limited parent still sees the parent's pace.

## Consequences

- The number of runtime threads is bounded by the global concurrent-download limit, not by the queue
  length. Idle jobs hold a row in the database, not a thread.
- Every shared object must be either immutable or synchronised, and the thread-sanitizer preset is a
  hard gate on any change to them (S9c/S9d).
- curl easy/multi handles are never shared between threads. One download keeps its transfers inside
  one `curl_multi`, so the existing HTTP/1.1 pin and `CURLMOPT_MAX_HOST_CONNECTIONS` behaviour is
  unchanged.
- Cancellation must be per job (`DownloadOptions` cancel token today) and must not be global; a
  paused or cancelled job releases its thread.
- Memory per active job grows by one thread stack plus one multi handle; the S9g soak measures RSS
  with 200 queued jobs.
- Failure isolation: a crash in one job's thread must not take down the manager. Job entry points
  keep the existing exception boundary (`detail::guard_entry`).

## Rejected alternatives

| Option | Why rejected |
|---|---|
| Single `curl_multi` state machine for all jobs | ~1,400-line rewrite of engine/resume/retry/split; M1 measurements would have to be re-earned; no functional gain at this scale |
| One process per download | No shared rate limit/connection budget, IPC for every state change, duplicate DB writer |
| `std::async` fire-and-forget per job | No bounded pool, no back-pressure, lifetime of the shared limits unclear |
