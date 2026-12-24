# FlowGet

A fast, open-source download manager for **Windows** and **Android**.

FlowGet uses multiple parallel HTTP range requests, dynamically rebalances segments, and resumes
downloads across restarts. A browser extension sends links and media streams straight to the app,
and the desktop build can hand supported sites to [yt-dlp](https://github.com/yt-dlp/yt-dlp).

> **Status: M1 complete (2026-12-13).** Dependencies are pinned in `vcpkg.json`. Segmented
> downloads, single-stream resume, retry/backoff, client-side rate limiting, the dynamic splitter,
> SHA-256 verification and the documented error model are implemented. The queue/UI work starts with
> M2; see [`tasks/todo.md`](tasks/todo.md) for the live milestone plan.
>
> **Resume is on by default.** A download stores its durable progress in `<file>.flowget` next to
> the output and continues from there after a crash, Ctrl+C or a restart; `--no-resume` discards that
> file and starts over. The sidecar stays a small JSON file until M2 moves it into SQLite.

## What it is / what it is not

| Planned | Explicitly out of scope |
|---|---|
| Segmented HTTP/HTTPS downloads with resume | DRM circumvention (Widevine, FairPlay, PlayReady) |
| Queueing, speed limits, scheduling | Live stream recording |
| Torrents / magnet links (planned, ADR-0007; after M2) | Bypassing paywalls or access controls |
| HLS and DASH via yt-dlp and native segment downloaders | Cloud sync, accounts, telemetry |
| FFmpeg-based conversion (desktop) | |
| Browser integration (Chrome, Edge, Firefox) | |

FlowGet does **not** claim to download "every video". Media support is bounded by what yt-dlp
supports, and by the formats we can fetch without breaking encryption.

## Repository layout

```
core/          C++20 download engine, platform independent, exposes a C ABI
cli/           flowget-cli — used by tests and as the M1 reference client
bindings/      dart:ffi bindings (M3)
app/           Flutter application for Windows and Android (M3+)
extension/     Manifest V3 browser extension (M4)
native_host/   Native Messaging host + installer (M4)
tests/         unit and integration tests, local HTTP/media fixtures
docs/          architecture notes and ADRs
tasks/         roadmap, lessons learned
```

## Build (Windows)

Prerequisites:

- Visual Studio 2022/2026 with the **Desktop development with C++** workload
- CMake ≥ 3.25 and Ninja on `PATH` (both ship with Visual Studio)
- A *Developer PowerShell* (so the MSVC environment is initialized)
- [vcpkg](https://github.com/microsoft/vcpkg) with `VCPKG_ROOT` pointing at it. Dependencies are
  declared in `vcpkg.json` and installed automatically on the first configure
  (`x64-windows-static-md`, so no DLLs have to be deployed next to the binaries):

  ```powershell
  git clone https://github.com/microsoft/vcpkg "$env:USERPROFILE\vcpkg"
  & "$env:USERPROFILE\vcpkg\bootstrap-vcpkg.bat" -disableMetrics
  setx VCPKG_ROOT "$env:USERPROFILE\vcpkg"   # once, then reopen the shell
  ```

  <details>
  <summary>Visual Studio's bundled CMake rewrites <code>VCPKG_ROOT</code></summary>

  The `cmake.exe` shipped with Visual Studio sets `VCPKG_ROOT` to VS's own vcpkg copy in the
  environment its configure step sees (`cmake -E environment` shows it, even when the shell reports
  your path). Set `FLOWGET_VCPKG_ROOT` instead — the build prefers it over `VCPKG_ROOT`:

  ```powershell
  setx FLOWGET_VCPKG_ROOT "$env:USERPROFILE\vcpkg"
  ```

  </details>

  A checkout below a non-ASCII path also works: vcpkg writes absolute paths into its generated
  `*Config.cmake` files, which Windows parses in the ANSI code page, so CMake relocates the vcpkg
  install tree to `%LOCALAPPDATA%\FlowGet\vcpkg-installed` in that case.

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64
ctest --preset windows-x64
./build/windows-x64/cli/flowget-cli.exe --version

# One download, eight connections, capped at 2 MiB/s across all of them.
./build/windows-x64/cli/flowget-cli.exe get https://example.com/file.bin -o file.bin --connections 8 --rate-limit 2M
```

`--rate-limit` takes bytes per second with an optional `K`, `M` or `G` suffix (1024-based, so `512K`
is 512 KiB/s); `0` means unlimited, which is the default.

Network flags: `--referer <url>`, `--cookie <text>`, `--proxy <url>` (`--proxy ""` disables proxying,
environment included) and `--verbose`; sensitive header values and URL credentials are printed as
`***`.

Other `get` options (see `flowget-cli get --help`):

| Flag | Meaning |
|---|---|
| `--connections <n>` | Concurrent connections, 1–64 (default 8); 1 skips probing and downloads over a single stream |
| `--no-resume` | Ignore a `.flowget` sidecar and download from zero |
| `--no-dynamic-split` | Disable dynamic segment splitting (debugging/A-B only) |
| `--sha256 <hex>` | Verify the finished file against this SHA-256; a mismatch exits with code 3 and keeps the file for inspection |
| `-h, --help` | Print the full option list and exit 0 |

Exit codes: `0` success, `1` download failed (network, HTTP, disk or internal), `2` usage error,
`3` checksum mismatch (file kept), `130` interrupted (Ctrl+C; rerun the same command to continue).

Offline queue commands edit the per-user queue database, or the file given with `--db`:

```powershell
./build/windows-x64/cli/flowget-cli.exe queue add "https://example.com/file.bin?token=SECRET" -o file.bin --db queue.db
./build/windows-x64/cli/flowget-cli.exe queue list --db queue.db
# added job 1
# ID  STATE  PRIO  URL  OUTPUT  ERROR
# 1  queued  0  https://example.com/file.bin?token=***  <absolute path to file.bin>
```

`queue list` and `queue show <id>` mask URL userinfo/query values and sensitive headers; the other
subcommands are `pause`, `resume`, `cancel`, `remove` and `run` (see `flowget-cli queue --help`). A
second queue command against a database in use exits with `4`. Covered by `QueueCli.*` tests.

`queue run` downloads the queued jobs with the real `DownloadManager`, prints progress and a summary
to stderr, and exits with `0` on success, `1` when a new job fails or the queue is blocked
(paused/outside schedule), or `130` when interrupted with unfinished jobs:

```powershell
./build/windows-x64/cli/flowget-cli.exe queue add http://127.0.0.1:8765/file.bin -o file.out --db queue.db
./build/windows-x64/cli/flowget-cli.exe queue run --db queue.db
# kuyruk: tamamlanan 0, başarısız 0, çalışan 1, bekleyen 0 | toplam 1 | iş %0  0.0 MiB/s
# özet: tamamlanan 1, başarısız 0, çalışan 0, bekleyen 0, duraklatılmış 0 | toplam 1
# önceki başarısız: 0
```

Ctrl+C stops running jobs (`stop()`), returns them to `queued` and keeps their `.flowget` sidecars so
the next `queue run` resumes them; `--no-progress` silences periodic lines, `--keep-running` keeps
waiting for new jobs. Covered by `QueueRunCli.*` tests.

Formatting and hygiene checks use the pinned versions in `.pre-commit-config.yaml`:

```powershell
pipx install pre-commit   # once
pre-commit run --all-files
```

## Build (Linux)

`VCPKG_ROOT` must be set here too (same manifest, `x64-linux` triplet):

```bash
git clone https://github.com/microsoft/vcpkg "$HOME/vcpkg"
"$HOME/vcpkg/bootstrap-vcpkg.sh" -disableMetrics
export VCPKG_ROOT="$HOME/vcpkg"
```

```bash
cmake --preset linux-x64
cmake --build --preset linux-x64
ctest --preset linux-x64
```

## Performance

**Release build** (`windows-x64-release`, MSVC 19.52), Windows, local loopback benchmark with
synthetic per-connection throttling (every connection capped at 2 MiB/s, so only the number of
parallel requests is measured). 64 MiB payload, 30 runs per level, measured on one machine:

| Connections | Median wall time | Median speed | Speedup vs 1 connection |
|---|---|---|---|
| 1 | 31.98 s | 2.00 MiB/s | — |
| 8 | 4.00 s | 16.01 MiB/s | **8.00×** |

The 2/4/16-connection levels and the first split A/B were measured in a Debug build
([`tasks/archive/S7d.md`](tasks/archive/S7d.md)); they were not remeasured in Release.

Dynamic splitting A/B (32 MiB, 8 connections, one straggler request 10× slower): 10.10 s with
splitting off vs 5.62 s with the default, a matched-pair ratio of **0.556** over 30 pairs. In the
homogeneous case (all connections equal) the ratio was 1.0005, so splitting showed no measurable
cost.

**Memory.** Peak working set was **8.7 MiB**, and it did not grow with the payload: 8.7 / 8.6 /
8.7 MiB for 64 / 256 / 1024 MiB files. Across 1 → 64 connections it stayed at 8.3–8.8 MiB (fitted
slope +0.01 MiB per connection). `--sha256` adds **1.4 MiB** (8.7 → 10.1 MiB) for its fixed 1 MiB
read buffer. These are process working-set numbers, so the system file cache is not included.

**Hash verification cost.** `--sha256` re-reads the finished file once. In the loopback test it
added roughly **0.4 s of wall time for a 512 MiB file** (median of 60 pairs; the interval is wide,
76-1340 ms) and about **48% more client CPU** (ratio 1.48, 95% CI 1.47-1.52).

**Cumulative overhead.** Checkpointing, retry and the rate limiter together measured about **+3%
CPU** on loopback (checkpoint comparison: 1.0266 [1.0053; 1.0529] over 180 pairs). The source was
not isolated and the stack has not been measured on a real network.

> All rows are **local loopback with synthetic per-connection throttling**, not a real network, and
> they come from a single machine; absolute times are machine-specific. A WAN comparison must be run
> at home with `scripts/perf/wan.ps1` (see [`docs/perf-wan.md`](docs/perf-wan.md)); no real-network
> speedup is claimed before that.

## Known limits

- Secret values are masked in logs, log events and error messages: URL userinfo, every query-string
  value, and sensitive header values (`Authorization`, `Proxy-Authorization`, `Cookie`,
  `Set-Cookie`, `X-API-Key`, `X-Auth-Token`). The queue database, job options and resume sidecar
  still store request values in plain text; encryption is out of M2 (ADR-0009).
- Proxy support is verified only against local **fake proxies**: plain HTTP (absolute-form request
  line and `Proxy-Authorization`), SOCKS5 (greeting, user/pass negotiation, CONNECT with `socks5h://`
  and `socks5://`), and HTTPS-CONNECT only at the request level (`CONNECT` line, `Host`,
  `Proxy-Authorization`). The **TLS handshake inside the CONNECT tunnel is not verified** in CI;
  `https://` proxies and `socks4` are acceptance-only, and real corporate proxies are not verified.
- The resume sidecar stores the request URL with the userinfo masked, but query-string tokens are
  still stored as-is; moving them into a decided, encrypted form is an M2 item (see
  [`tasks/todo.md`](tasks/todo.md)).
- Two processes writing the same output file concurrently (`get` and `queue run`) can corrupt it.
  `queue` commands are serialized by a lock among themselves; `get` does not use that lock (D-019).

## Documentation

- [Architecture review and technology decisions](docs/architecture-review.md)
- [Architecture Decision Records](docs/adr/)
- [Roadmap](tasks/todo.md)

## License

FlowGet is released under the [MIT License](LICENSE).

Bundled third-party components keep their own licenses (FFmpeg is LGPL-2.1-or-later and is linked
dynamically; yt-dlp is invoked as a separate process). See `THIRD_PARTY_LICENSES.md` (added in M7).

## Legal notice

Downloading copyrighted material without permission may be illegal in your jurisdiction. FlowGet is
a general-purpose download tool; you are responsible for how you use it and for complying with the
terms of service of the sites you visit. The maintainers do not support or enable DRM circumvention.
