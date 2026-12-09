# ADR-0007 — Torrent / magnet link scope

- **Status:** Accepted (conditional: license verification pending)
- **Date:** 2026-12-08
- **Deciders:** project owner, engineering

## Context

FlowGet is currently an HTTP/HTTPS download manager. Torrents and magnet links are listed as
explicitly out of scope in the README and `docs/architecture-review.md`. The project owner has asked
whether BitTorrent support should be added.

Two accepted ADRs constrain the answer:

- **ADR-0001** pins the transfer engine to libcurl's multi interface driven from **one engine
  thread**. BitTorrent needs UDP (trackers, DHT), many peer TCP sockets, per-peer state and
  random-access piece writes; none of that fits libcurl's HTTP-centric multi handle by itself.
- **ADR-0004** forbids GPL/AGPL code in the application. The most obvious BitTorrent libraries are
  therefore either unusable or need a license review before they can be considered.

This ADR records the options and the open questions. The owner decision of 2026-12-09 (below) picks
Option A, conditional on license verification. No torrent code is written before that verification
finishes.

## Decision

Postponed. The ADR is `Proposed`; the choice among the options below is pending. Until it is
accepted, torrent/magnet links stay **out of the shipped feature set** (they are moved to
"under evaluation" in the README, not to "planned and funded").

**Update 2026-12-09:** the project owner accepted Option A under the conditions in "Sahip kararı
(2026-12-09)" below. The status is now accepted (conditional); nothing is implemented until the
license verification is complete, and the work is scheduled after M2.

## Sahip kararı (2026-12-09)

The project owner **wants** torrent/magnet support and chose **Option A** (integrate a library):

- Scope stays small: magnet link + `.torrent` download, progress, pause/stop, default library
  settings, **no seeding after the download completes**, Windows first.
- Timing: after M1 and M2 are finished.
- Precondition: no code starts before the chosen library's **license and dependency tree** are
  verified (ADR-0004; if GPL/AGPL turns up, Option A is dead).
- Thread model: a separate `TorrentEngine` thread, written as an explicit amendment to ADR-0001.

## Options

| Option | What it means | License / dependency status | Cost |
|---|---|---|---|
| **A. Integrate a library** | Add a BitTorrent library and wrap it behind the core | libtorrent (Rasterbar) is reported as BSD-3-Clause; **not verified** in this ADR against the actual repository and its dependency tree. GPL implementations (Transmission, qBittorrent) are **forbidden** by ADR-0004 and are not candidates. | Lowest protocol risk, but a new native dependency for Windows **and** Android; thread model and build integration are open. |
| **B. Own implementation** | Bencode, HTTP/UDP trackers, DHT (BEP 5), metadata exchange (BEP 9/10), piece picker, choking, endgame, seeding | MIT-compatible by construction; SHA-1 hashing would come from the platform crypto already used for TLS. | Highest effort and test burden; full control and no license risk. |
| **C. Defer** | Keep torrents out of v1; revisit after M2 (storage/queue) and M6 (Android) | No change. | Zero. |

Any option also needs the pieces of Option B that no library hides: magnet → metadata, a piece
picker that cooperates with our queue and rate limiter, and a way to map random piece writes onto
`Storage`.

## License and policy consequences (ADR-0004)

1. A library may only be added after its **license and full dependency tree** are verified and a
   note is added to `docs/adr/0004-third-party-licensing.md` or its review. The status above is
   "not verified", not "approved".
2. GPL/AGPL BitTorrent libraries stay on the CI denylist. If the only practical library turns out
   to be GPL, Option A is dead and the choice is B or C.
3. `THIRD_PARTY_LICENSES.md` must include the chosen library, its version, and a pinned SHA-256.
4. Torrent support is **not** DRM circumvention and must not be described as such. It is a
   transport/protocol feature, and the README's "does not download every video" wording stays.

## Conflict with ADR-0001 (single engine thread)

BitTorrent does not map cleanly onto `curl_multi`:

- Trackers may use **UDP**; DHT is UDP-only.
- Peers are many, long-lived TCP connections with their own state machines.
- Piece verification and writes are disk-bound and random-access.

Consequences to decide before coding: either a separate `TorrentEngine` with its own thread and a
narrow interface to the core (an ADR-0001 amendment), or an extended event loop that owns the UDP
sockets as well. Hiding a second thread inside a library would contradict ADR-0001's stated
ownership model unless it is written down.

## Android impact

- `INTERNET` is the only permission normally required, but background transfers need a
  **foreground service** and a wake lock, and seeding uploads data the user may pay for.
- Piece writes need random access to the output file. The M6 `AndroidStorage`/SAF path is built for
  sequential writes; random-access support (seekable descriptor or a private staging file) is an
  open question.
- F-Droid and Play policies for BitTorrent clients were **not verified** while writing this ADR.
- Seeding (upload) raises battery, data and legal questions that v1 does not have to answer.

## Estimated scope (rough, for planning only)

- Option B core (Windows): trackers + DHT + metadata + piece picker + choking + endgame, with a
  local synthetic peer/tracker test harness: **~6–10 weeks** for one developer, plus review and
  flake-fixing. Magnet links are part of that estimate; seeding UI is not.
- Option A: integration, build and thread-model work: **~2–4 weeks**, plus unknown library
  verification time.
- Android: **~2 weeks** on top of either, plus storage and policy work.
- These numbers are estimates, not commitments; they must not be copied into a milestone until the
  option is chosen.

## Open questions (must be answered before acceptance)

1. Which option (A/B/C), and if A, which library — with a verified license and dependency tree?
2. Threading: separate engine thread (ADR-0001 amendment) or shared event loop?
3. Storage: can `Storage` accept random piece writes on Windows and Android, including resume and
   hash verification of partial pieces?
4. Test strategy: synthetic torrent + local peers/tracker as CI fixtures; how much runs on
   Windows, Linux and Android?
5. Seeding policy: upload on by default, off, or not at all in v1?
6. Legal wording: user responsibility, no bundled tracker/search index, takedown contact.
7. Does torrent support change the M1/M2 scope, or does it land after v1.0?

## Alternatives considered

| Alternative | Why not now |
|---|---|
| Ship torrents as a **separate sidecar process** | Keeps ADR-0004 and the core thread model intact, but adds a process boundary, packaging and IPC work; still needs a license-verified binary. Worth evaluating if A is chosen. |
| Use a GPL library | Forbidden by ADR-0004. |
| Treat torrents as forever out of scope | Contradicts the owner's request; recorded as Option C if the cost is judged too high for v1. |

## Consequences

- The README and architecture review now say "planned (ADR-0007, after M2)"
  (2026-12-09), not "out of scope"; nothing is promised as a working feature yet.
- The M5 media-tooling ADR moves to `0008-*.md`; ADR numbers are sequential.
- If Option B is chosen, the protocol code is MIT-licensed like the rest of the project and can be
  reused on Android; if Option A is chosen, packaging and license review become release blockers.
- Deferring (C) costs nothing and keeps the current milestones intact.
