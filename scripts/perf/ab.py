#!/usr/bin/env python3
"""Matched-pair A/B and scaling benchmark for the FlowGet CLI.

Runs the CLI (usually as two sides A/B, or at several connection counts) against a loopback range
server. The order of each pair alternates at random with a fixed seed. For every run the harness
records the wall clock, the client process CPU metric and the number of data requests the server
served for that run.

CPU metric: Windows `QueryProcessCycleTime` (cycles). `GetProcessTimes` has a 15.625 ms quantum,
which was too coarse for a ~300 ms client CPU time (S6e). On POSIX the rusage user+kernel seconds
are recorded instead and the unit is printed.

Memory metric (S8e): the last two CSV columns are `peak_ws_mib` (PeakWorkingSetSize) and
`peak_commit_mib` (PeakPagefileUsage, i.e. peak commit) read with `K32GetProcessMemoryInfo` and
`PROCESS_MEMORY_COUNTERS_EX`. The read happens **after** the child exited, on the still-open Popen
handle: Windows keeps the process object alive while a handle is open, so the lifetime peak counters
are final and readable (`WorkingSetSize` is already 0, the peaks are not). This was verified on this
machine before the harness used it, so no sampling loop is needed and no last-millisecond allocation
is missed. On POSIX the memory columns are left empty (the measurement target is Windows); pool.py
still reads the older CSVs that lack these columns.

Raw rows go to build/perf/out/<scenario>.csv (not committed). Run this on a quiet machine, with no
builds or other WSL work in parallel. Every run verifies exit code 0, the exact byte size and the
source SHA-256; a mismatch aborts the scenario (a wrong hash never becomes a data point).

Examples:

    py scripts\\perf\\ab.py --selftest
    py scripts\\perf\\ab.py --levels 1,2,4,8,16 --runs 30 --size-mib 64 --rates 2M \\
        --criterion scaling --scenario HA --a <cli> --b <cli>
    py scripts\\perf\\ab.py --a <cli> --b <cli> --a-args "--no-dynamic-split" --size-mib 32 \\
        --rates 400K,4M,4M,4M,4M,4M,4M,4M --criterion split-gain --check-split --scenario HB
    py scripts\\perf\\ab.py --a <cli> --b <cli> --b-args "--sha256 {SHA256}" --size-mib 512 \\
        --pairs 20 --criterion rss --scenario RSS3
    py scripts\\perf\\ab.py --b <cli> --levels 1,8,16,64 --runs 7 --size-mib 256 \\
        --criterion rss --scenario RSS2

The pre-registered criteria for S7d live in tasks/measurements/M1.md. `--rates` is applied to data
requests in arrival order: a single value throttles every request, a list is consumed in order and
exhausted entries fall back to unlimited. Probe requests (HEAD or `Range: bytes=0-0`) are never
throttled and are not counted as data requests.

`--drop-b-after N` closes the B side's first data response after N bytes (one drop per URL) so the
retry path can be timed against an A side that is served without a drop; the resumed request is
served in full and every row is still SHA-256 verified.
"""

from __future__ import annotations

import argparse
import csv
import ctypes
import hashlib
import http.client
import http.server
import os
import random
import re
import shlex
import statistics
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import urllib.request
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parents[1]
PERF_DIR = REPO_ROOT / "build" / "perf"
OUT_DIR = PERF_DIR / "out"
WARMUP = 2
HOT_PATH_LOW = 0.95
HOT_PATH_HIGH = 1.05
LIMITER_TARGET = 1.02
SPLIT_RATIO_TARGET = 0.70
SPLIT_RATIO_CI_HIGH = 0.75
NO_HARM_LOW = 0.95
NO_HARM_HIGH = 1.05
SCALING_TARGET = 4.0
RSS_RATIO_TARGET = 1.10
RSS_SLOPE_LIMIT = 4.0
BOOTSTRAP_ITERATIONS = 10_000
MIB = 1024 * 1024
CSV_FIELDS = [
    "scenario",
    "round",
    "pair",
    "order",
    "side",
    "connections",
    "split",
    "wall_ms",
    "cpu",
    "cpu_unit",
    "bytes",
    "requests",
    "sha256_ok",
    "peak_ws_mib",
    "peak_commit_mib",
]


class PerfServer(http.server.ThreadingHTTPServer):
    """Threaded loopback server that ignores client-side aborts (the splitter truncates a donor)."""

    daemon_threads = True

    def handle_error(self, request, client_address) -> None:  # noqa: ARG002 - stdlib signature
        error = sys.exc_info()[1]
        if isinstance(error, (BrokenPipeError, ConnectionResetError, ConnectionAbortedError)):
            return
        if isinstance(error, OSError) and getattr(error, "winerror", None) in (10053, 10054):
            return
        super().handle_error(request, client_address)


class RangeHandler(http.server.BaseHTTPRequestHandler):
    payload = b""
    rates: list[int] = []
    counts: dict[str, int] = {}
    profiles: dict[str, int] = {}
    dropped: set[str] = set()
    lock = threading.Lock()

    @classmethod
    def data_request_count(cls, path: str) -> int:
        with cls.lock:
            return cls.counts.get(path, 0)

    @classmethod
    def _next_rate(cls, path: str) -> int:
        with cls.lock:
            index = cls.profiles.get(path, 0)
            cls.profiles[path] = index + 1
            if not cls.rates:
                return 0
            if len(cls.rates) == 1:
                return cls.rates[0]
            if index < len(cls.rates):
                return cls.rates[index]
            return 0

    def _is_probe(self) -> bool:
        return self.command == "HEAD" or self.headers.get("Range") == "bytes=0-0"

    def _drop_after(self) -> int:
        """Per URL `?drop=N`: the first data response sends N bytes and closes early (retry test)."""
        if self._is_probe():
            return 0
        query = urllib.parse.urlsplit(self.path).query
        values = urllib.parse.parse_qs(query).get("drop") if query else None
        if not values:
            return 0
        with self.lock:
            if self.path in self.dropped:
                return 0
            self.dropped.add(self.path)
        try:
            return max(0, int(values[0]))
        except ValueError:
            return 0

    def _serve(self) -> None:
        data = self.payload
        path = self.path
        range_header = self.headers.get("Range")
        status = 200
        body = memoryview(data)
        if range_header:
            match = re.match(r"bytes=(\d+)-(\d*)", range_header)
            if match:
                start = int(match.group(1))
                end = int(match.group(2)) if match.group(2) else len(data) - 1
                end = min(end, len(data) - 1)
                # Zero copy: the server must not clone a 64 MiB body for every range request.
                body = memoryview(data)[start : end + 1]
                status = 206
                self.send_response(status)
                self.send_header("Content-Range", f"bytes {start}-{end}/{len(data)}")
            else:
                self.send_response(status)
        else:
            self.send_response(status)
        rate = 0
        if not self._is_probe():
            with self.lock:
                self.counts[path] = self.counts.get(path, 0) + 1
            rate = self._next_rate(path)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("ETag", '"flowget-perf-v1"')
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            self._write_body(body, rate, self._drop_after())
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            return
        except OSError as error:
            if getattr(error, "winerror", None) in (10053, 10054):
                return
            raise

    def _write_body(self, body: memoryview, rate: int, drop_after: int = 0) -> None:
        if drop_after > 0 and len(body) > drop_after:
            # Promise the full Content-Length but close after `drop_after` bytes: the client sees
            # CURLE_PARTIAL_FILE, retries with Range and the resumed request is served in full.
            body = body[:drop_after]
            self.close_connection = True
        if rate <= 0:
            piece = 256 * 1024
        else:
            # One pacing sleep must carry at least a few milliseconds: Windows' sleep granularity
            # is ~15.6 ms, so a 64 KiB piece at 2 MiB/s (31 ms) is fine, but a 4 ms piece is not.
            piece = max(64 * 1024, rate // 64)
        # Deadline pacing: the sleep after each piece waits only for the cumulative schedule, so a
        # late wake-up does not add up over the body (tasks/lessons.md, 2026-12-06).
        started = time.perf_counter()
        sent = 0
        for offset in range(0, len(body), piece):
            chunk = body[offset : offset + piece]
            # The client may be gone (aborted donor); writing raises and _serve ignores it.
            self.wfile.write(chunk)
            sent += len(chunk)
            if rate > 0:
                target = started + sent / rate
                now = time.perf_counter()
                if now < target:
                    time.sleep(target - now)

    def do_GET(self) -> None:
        self._serve()

    def do_HEAD(self) -> None:
        self._serve()

    def log_message(self, *_args) -> None:
        pass


def parse_rate(text: str) -> int:
    """Parses `729K`, `4M`, `2m`, `1G` or a plain byte count (0 = unlimited)."""
    match = re.fullmatch(r"(\d+)([KkMmGg]?)", text.strip())
    if not match:
        raise ValueError(f"invalid rate {text!r}")
    value = int(match.group(1))
    suffix = match.group(2).lower()
    multiplier = {"": 1, "k": 1024, "m": 1024 * 1024, "g": 1024 * 1024 * 1024}[suffix]
    return value * multiplier


def _windows_cpu_cycles(process: subprocess.Popen[bytes]) -> float:
    from ctypes import wintypes

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.QueryProcessCycleTime.argtypes = [
        wintypes.HANDLE,
        ctypes.POINTER(ctypes.c_ulonglong),
    ]
    kernel32.QueryProcessCycleTime.restype = wintypes.BOOL
    cycles = ctypes.c_ulonglong()
    if not kernel32.QueryProcessCycleTime(
        wintypes.HANDLE(process._handle),  # noqa: SLF001 - the handle is still open after wait()
        ctypes.byref(cycles),
    ):
        raise ctypes.WinError(ctypes.get_last_error())
    if cycles.value == 0:
        raise RuntimeError("QueryProcessCycleTime returned 0 cycles")
    return float(cycles.value)


class PROCESS_MEMORY_COUNTERS_EX(ctypes.Structure):
    """psapi.h `PROCESS_MEMORY_COUNTERS_EX`; the EX addition is `PrivateUsage`."""

    _fields_ = [
        ("cb", ctypes.c_ulong),
        ("PageFaultCount", ctypes.c_ulong),
        ("PeakWorkingSetSize", ctypes.c_size_t),
        ("WorkingSetSize", ctypes.c_size_t),
        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
        ("PagefileUsage", ctypes.c_size_t),
        ("PeakPagefileUsage", ctypes.c_size_t),
        ("PrivateUsage", ctypes.c_size_t),
    ]


def _windows_peak_memory(process: subprocess.Popen[bytes]) -> tuple[float, float]:
    """Peak working set and peak commit (pagefile) of the exited child, in MiB.

    The Popen handle keeps the Windows process object alive after `wait()`, so the kernel's
    lifetime peak counters stay readable once the child has exited. Verified on this machine
    before the harness relied on it: `K32GetProcessMemoryInfo` returned 1 after exit,
    `PeakWorkingSetSize` 138.7 MiB for a helper that touched 128 MiB, while `WorkingSetSize`
    was already 0. Because the peaks are cumulative and final after exit, no sampling loop is
    needed and no last-millisecond allocation can be missed.
    """
    from ctypes import wintypes

    psapi = ctypes.WinDLL("psapi", use_last_error=True)
    get_info = getattr(psapi, "K32GetProcessMemoryInfo", None)
    if get_info is None:  # pre-Windows 7 export name; kept for completeness
        get_info = psapi.GetProcessMemoryInfo
    get_info.argtypes = [
        wintypes.HANDLE,
        ctypes.POINTER(PROCESS_MEMORY_COUNTERS_EX),
        wintypes.DWORD,
    ]
    get_info.restype = wintypes.BOOL
    counters = PROCESS_MEMORY_COUNTERS_EX()
    counters.cb = ctypes.sizeof(PROCESS_MEMORY_COUNTERS_EX)
    if not get_info(
        wintypes.HANDLE(process._handle),  # noqa: SLF001 - handle stays open after wait()
        ctypes.byref(counters),
        counters.cb,
    ):
        raise ctypes.WinError(ctypes.get_last_error())
    return counters.PeakWorkingSetSize / MIB, counters.PeakPagefileUsage / MIB


def _cpu_unit() -> str:
    return "cycles" if os.name == "nt" else "cpu_us"


def _run_and_measure(
    command: list[str], timeout: float | None, stderr_path: Path
) -> tuple[int, float, float, float | None, float | None]:
    """Returns (exit code, wall ms, client CPU, peak WS MiB, peak commit MiB)."""
    usage_before = None
    if os.name != "nt":
        import resource

        usage_before = resource.getrusage(resource.RUSAGE_CHILDREN)
    # The CLI prints live progress to stderr; keep it out of the console but available on failure.
    with stderr_path.open("wb") as stderr_file:
        process = subprocess.Popen(
            command,
            stdout=subprocess.DEVNULL,
            stderr=stderr_file,
        )
        started = time.perf_counter()
        try:
            process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise RuntimeError(f"run timed out after {timeout} s: {' '.join(command)}") from None
        wall_ms = (time.perf_counter() - started) * 1000.0
    if os.name == "nt":
        peak_ws, peak_commit = _windows_peak_memory(process)
        return process.returncode, wall_ms, _windows_cpu_cycles(process), peak_ws, peak_commit

    import resource

    usage_after = resource.getrusage(resource.RUSAGE_CHILDREN)
    cpu_us = (
        (usage_after.ru_utime - usage_before.ru_utime)
        + (usage_after.ru_stime - usage_before.ru_stime)
    ) * 1_000_000.0
    return process.returncode, wall_ms, cpu_us, None, None


def _file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for chunk in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _run_path(url: str) -> str:
    parts = urllib.parse.urlsplit(url)
    return parts.path + (f"?{parts.query}" if parts.query else "")


def _with_run(url: str, run_id: str) -> str:
    separator = "&" if "?" in url else "?"
    return f"{url}{separator}run={run_id}"


def verify_output(path: Path, expected_size: int, expected_sha256: str) -> None:
    """Raises when the CLI produced the wrong file; the caller treats that as a red run."""
    size = path.stat().st_size
    if size != expected_size:
        raise RuntimeError(f"produced {size} bytes, expected {expected_size}")
    actual = _file_sha256(path)
    if actual != expected_sha256:
        raise RuntimeError(f"produced SHA-256 {actual}, expected {expected_sha256}")


def run_once(
    cli: str,
    extra_args: list[str],
    url: str,
    output: Path,
    expected_size: int,
    expected_sha256: str,
    connections: int,
    timeout: float | None,
    drop_after: int = 0,
) -> tuple[float, float, int, float | None, float | None]:
    """Returns (wall ms, client CPU, data requests, peak WS MiB, peak commit MiB)."""
    if drop_after > 0:
        separator = "&" if "?" in url else "?"
        url = f"{url}{separator}drop={drop_after}"
    # A sidecar makes the next run skip the download, so every measurement starts clean.
    stderr_path = output.with_name(output.name + ".stderr.txt")
    for path in (
        output,
        output.with_name(output.name + ".flowget"),
        output.with_name(output.name + ".flowget.tmp"),
        stderr_path,
    ):
        try:
            path.unlink()
        except FileNotFoundError:
            pass
    command = [cli, "get", url, "-o", str(output), "--connections", str(connections)]
    command.extend(extra_args)
    exit_code, wall_ms, cpu, peak_ws, peak_commit = _run_and_measure(
        command, timeout, stderr_path
    )
    if exit_code != 0:
        tail = stderr_path.read_text("utf-8", errors="replace")[-2000:].replace("\r", "\n")
        raise RuntimeError(
            f"command {' '.join(command)} exited with {exit_code}; stderr tail:\n{tail}"
        )
    verify_output(output, expected_size, expected_sha256)
    requests = RangeHandler.data_request_count(_run_path(url))
    if requests <= 0:
        raise RuntimeError(f"the server counted no data requests for {url}")
    return wall_ms, cpu, requests, peak_ws, peak_commit


def bootstrap_ratio_ci(
    ratios: list[float], iterations: int = BOOTSTRAP_ITERATIONS
) -> tuple[float, float]:
    rng = random.Random(0x5E6E)
    medians = []
    for _ in range(iterations):
        sample = [ratios[rng.randrange(len(ratios))] for _ in ratios]
        medians.append(statistics.median(sample))
    medians.sort()
    return medians[int(0.025 * len(medians))], medians[int(0.975 * len(medians)) - 1]


def median_ci(values: list[float], iterations: int = BOOTSTRAP_ITERATIONS) -> tuple[float, float]:
    """95 % bootstrap CI of the median of one independent sample."""
    rng = random.Random(0x5E6F)
    medians = []
    for _ in range(iterations):
        sample = [values[rng.randrange(len(values))] for _ in values]
        medians.append(statistics.median(sample))
    medians.sort()
    return medians[int(0.025 * len(medians))], medians[int(0.975 * len(medians)) - 1]


def ratio_of_medians_ci(
    numerator: list[float], denominator: list[float], iterations: int = BOOTSTRAP_ITERATIONS
) -> tuple[float, float, float]:
    """Median(numerator)/median(denominator) and its 95 % bootstrap CI (independent samples)."""
    rng = random.Random(0x5E70)
    ratios = []
    for _ in range(iterations):
        top = statistics.median([numerator[rng.randrange(len(numerator))] for _ in numerator])
        bottom = statistics.median(
            [denominator[rng.randrange(len(denominator))] for _ in denominator]
        )
        if bottom > 0.0:
            ratios.append(top / bottom)
    ratios.sort()
    median = statistics.median(numerator) / statistics.median(denominator)
    return median, ratios[int(0.025 * len(ratios))], ratios[int(0.975 * len(ratios)) - 1]


def write_raw_rows(
    scenario: str,
    round_index: int,
    pair_index: int,
    order: str,
    side: str,
    connections: int,
    split: bool,
    measurement: tuple[float, float, int, float | None, float | None],
    byte_count: int,
) -> None:
    wall_ms, cpu, requests, peak_ws_mib, peak_commit_mib = measurement
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / f"{scenario}.csv"
    new_file = not path.exists()
    with path.open("a", newline="", encoding="utf-8") as file:
        writer = csv.writer(file)
        if new_file:
            writer.writerow(CSV_FIELDS)
        writer.writerow(
            [
                scenario,
                round_index,
                pair_index,
                order,
                side,
                connections,
                int(split),
                f"{wall_ms:.3f}",
                f"{cpu:.3f}",
                _cpu_unit(),
                byte_count,
                requests,
                1,
                "" if peak_ws_mib is None else f"{peak_ws_mib:.1f}",
                "" if peak_commit_mib is None else f"{peak_commit_mib:.1f}",
            ]
        )


def _system_times() -> tuple[int, int] | None:
    """Returns (idle, total) ticks for an idle-CPU sample, or None when unavailable."""
    if os.name == "nt":
        from ctypes import wintypes

        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.GetSystemTimes.argtypes = [
            ctypes.POINTER(wintypes.FILETIME),
            ctypes.POINTER(wintypes.FILETIME),
            ctypes.POINTER(wintypes.FILETIME),
        ]
        kernel32.GetSystemTimes.restype = wintypes.BOOL
        idle = wintypes.FILETIME()
        kernel = wintypes.FILETIME()
        user = wintypes.FILETIME()
        if not kernel32.GetSystemTimes(
            ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)
        ):
            return None

        def value(t: wintypes.FILETIME) -> int:
            return (t.dwHighDateTime << 32) | t.dwLowDateTime

        # Kernel time includes idle time, so the total workload is kernel+user.
        return value(idle), value(kernel) + value(user)
    try:
        with open("/proc/stat", encoding="utf-8") as file:
            fields = file.readline().split()[1:]
        numbers = [int(field) for field in fields]
        idle = numbers[3] + numbers[4]
        return idle, sum(numbers[:8])
    except (OSError, ValueError, IndexError):
        return None


def sample_busy_percent(seconds: float = 1.0) -> float | None:
    before = _system_times()
    if before is None:
        return None
    time.sleep(seconds)
    after = _system_times()
    if after is None:
        return None
    idle = after[0] - before[0]
    total = after[1] - before[1]
    if total <= 0:
        return None
    busy = 100.0 * (total - idle) / total
    return round(max(0.0, min(100.0, busy)), 1)


def log_meta(scenario: str, line: str) -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    with (OUT_DIR / f"{scenario}.meta.txt").open("a", encoding="utf-8") as file:
        file.write(line + "\n")
    print(f"  noise: {line}", file=sys.stderr, flush=True)


def verdict(ratios: list[float], criterion: str) -> tuple[float, float, str]:
    median = statistics.median(ratios)
    low, high = bootstrap_ratio_ci(ratios)
    if criterion == "hot-path":
        if low >= HOT_PATH_LOW and high <= HOT_PATH_HIGH:
            return median, low, high, "fark dışlandı"
        return median, low, high, "belirsiz"
    if criterion == "limiter-load":
        if low > LIMITER_TARGET:
            return median, low, high, "hedef AŞILDI"
        if high <= LIMITER_TARGET:
            return median, low, high, "hedef karşılandı"
        return median, low, high, "belirsiz"
    if criterion == "split-gain":
        if median > SPLIT_RATIO_TARGET:
            return median, low, high, "karşılanmadı"
        if high <= SPLIT_RATIO_CI_HIGH:
            return median, low, high, "karşılandı"
        return median, low, high, "belirsiz"
    if criterion == "split-no-harm":
        if low >= NO_HARM_LOW and high <= NO_HARM_HIGH:
            return median, low, high, "fark dışlandı"
        direction = "bölme açık daha yavaş" if median > 1.0 else "bölme açık daha hızlı"
        return median, low, high, f"fark var ({direction})"
    raise AssertionError(f"unhandled criterion {criterion}")


def scaling_verdict(
    level_speeds: dict[int, list[float]], reference: int, target: int
) -> tuple[float, float, float, str] | None:
    if reference not in level_speeds or target not in level_speeds:
        return None
    median, low, high = ratio_of_medians_ci(level_speeds[target], level_speeds[reference])
    if low >= SCALING_TARGET:
        label = f"karşılandı ({target}/{reference} >= {SCALING_TARGET:g}x)"
    elif high < SCALING_TARGET:
        label = f"karşılanmadı ({target}/{reference} < {SCALING_TARGET:g}x)"
    else:
        label = "belirsiz"
    return median, low, high, label


def rss_ratio_verdict(ratios: list[float]) -> tuple[float, float, float, str]:
    """RSS-3: B/A peak working set ratio; the pre-registered upper bound is 1.10."""
    median = statistics.median(ratios)
    low, high = bootstrap_ratio_ci(ratios)
    if high <= RSS_RATIO_TARGET:
        return median, low, high, "hash doğrulaması ek tepe bellek getirmiyor"
    return median, low, high, f"ek bellek var (+{(median - 1.0) * 100.0:.1f}% oran)"


def rss_level_verdict(level_medians: dict[int, float]) -> tuple[float | None, str]:
    """RSS-2: least-squares slope of the peak WS median over the connection count (MiB/connection)."""
    if len(level_medians) < 2:
        return None, "tek seviye (eğim hesaplanmaz)"
    xs = list(level_medians)
    ys = [level_medians[level] for level in xs]
    mean_x = statistics.fmean(xs)
    mean_y = statistics.fmean(ys)
    variance = sum((x - mean_x) ** 2 for x in xs)
    if variance == 0.0:
        return None, "seviyeler aynı (eğim hesaplanmaz)"
    slope = sum((x - mean_x) * (y - mean_y) for x, y in zip(xs, ys)) / variance
    if slope > RSS_SLOPE_LIMIT:
        return slope, f"araştır (eğim > {RSS_SLOPE_LIMIT:g} MiB/bağlantı)"
    return slope, "bilgi (eğim sınırın altında)"


def run_ab_round(
    args: argparse.Namespace,
    base_url: str,
    work: Path,
    expected_size: int,
    expected_sha256: str,
    round_index: int,
) -> tuple[
    list[tuple[float, float, int, float | None, float | None]],
    list[tuple[float, float, int, float | None, float | None]],
]:
    rng = random.Random(0x5E6E + round_index)
    a_samples: list[tuple[float, float, int, float | None, float | None]] = []
    b_samples: list[tuple[float, float, int, float | None, float | None]] = []
    for warmup_index in range(WARMUP):
        for side, cli, extra, split in (
            ("a", args.a, args.a_args, args.a_split),
            ("b", args.b, args.b_args, args.b_split),
        ):
            run_once(
                cli,
                extra,
                _with_run(base_url, f"warm{round_index}{warmup_index}{side}"),
                work / f"warm-{side}.bin",
                expected_size,
                expected_sha256,
                args.connections,
                args.timeout,
            )
    for pair in range(args.pairs):
        if rng.random() < 0.5:
            order = "AB"
            a_measurement = run_once(
                args.a,
                args.a_args,
                _with_run(base_url, f"r{round_index}p{pair}a"),
                work / "a.bin",
                expected_size,
                expected_sha256,
                args.connections,
                args.timeout,
            )
            b_measurement = run_once(
                args.b,
                args.b_args,
                _with_run(base_url, f"r{round_index}p{pair}b"),
                work / "b.bin",
                expected_size,
                expected_sha256,
                args.connections,
                args.timeout,
                args.drop_b_after,
            )
        else:
            order = "BA"
            b_measurement = run_once(
                args.b,
                args.b_args,
                _with_run(base_url, f"r{round_index}p{pair}b"),
                work / "b.bin",
                expected_size,
                expected_sha256,
                args.connections,
                args.timeout,
                args.drop_b_after,
            )
            a_measurement = run_once(
                args.a,
                args.a_args,
                _with_run(base_url, f"r{round_index}p{pair}a"),
                work / "a.bin",
                expected_size,
                expected_sha256,
                args.connections,
                args.timeout,
            )
        a_samples.append(a_measurement)
        b_samples.append(b_measurement)
        for side, split, measurement in (
            ("A", args.a_split, a_measurement),
            ("B", args.b_split, b_measurement),
        ):
            write_raw_rows(
                args.scenario,
                round_index,
                pair,
                order,
                side,
                args.connections,
                split,
                measurement,
                expected_size,
            )
        print(f"\r  pair {pair + 1}/{args.pairs}", end="", file=sys.stderr, flush=True)
    print("", file=sys.stderr)
    return a_samples, b_samples


def run_ab(args: argparse.Namespace, base_url: str, work: Path, payload_size: int, sha: str) -> int:
    wall_primary = args.criterion in ("split-gain", "split-no-harm")
    for round_index in range(args.rounds):
        busy_before = sample_busy_percent(args.noise_seconds)
        log_meta(
            args.scenario,
            f"round={round_index + 1} busy_before={busy_before}%",
        )
        a_samples, b_samples = run_ab_round(
            args, base_url, work, payload_size, sha, round_index
        )
        busy_after = sample_busy_percent(args.noise_seconds)
        log_meta(args.scenario, f"round={round_index + 1} busy_after={busy_after}%")

        a_wall = [sample[0] for sample in a_samples]
        a_cpu = [sample[1] for sample in a_samples]
        b_wall = [sample[0] for sample in b_samples]
        b_cpu = [sample[1] for sample in b_samples]
        a_requests = [float(sample[2]) for sample in a_samples]
        b_requests = [float(sample[2]) for sample in b_samples]
        a_ws = [sample[3] for sample in a_samples]
        b_ws = [sample[3] for sample in b_samples]
        wall_ratios = [b / a for a, b in zip(a_wall, b_wall)]
        cpu_ratios = [b / a for a, b in zip(a_cpu, b_cpu)]
        ws_pairs = [
            (left, right)
            for left, right in zip(a_ws, b_ws)
            if left is not None and right is not None and left > 0.0
        ]
        ws_ratios = [right / left for left, right in ws_pairs]
        print(f"\nround {round_index + 1} (pairs: {args.pairs})")
        print(f"  wall  A median: {statistics.median(a_wall):.2f} ms")
        print(f"  wall  B median: {statistics.median(b_wall):.2f} ms")
        if args.criterion == "rss":
            # Memory comparison: wall/CPU stay informational, the decision is the peak WS ratio.
            decision = "-"
            if ws_ratios:
                ws_median, ws_low, ws_high, decision = rss_ratio_verdict(ws_ratios)
                print(
                    f"  wall  matched ratio median (B/A): "
                    f"{statistics.median(wall_ratios):.4f} (info)"
                )
                print(
                    f"  cpu   matched ratio median (B/A): "
                    f"{statistics.median(cpu_ratios):.4f} (info)"
                )
                print(
                    f"  peak WS A median: {statistics.median([a for a, _ in ws_pairs]):.1f} MiB"
                )
                print(
                    f"  peak WS B median: {statistics.median([b for _, b in ws_pairs]):.1f} MiB"
                )
                print(
                    f"  peak WS matched ratio median (B/A): {ws_median:.4f}  "
                    f"95% CI [{ws_low:.4f}, {ws_high:.4f}]  -> {decision}"
                )
            else:
                print("  peak WS: ölçüm yok (bu platformda desteklenmiyor)")
        else:
            wall_median, wall_low, wall_high, wall_verdict = verdict(
                wall_ratios, args.criterion
            )
            cpu_median, cpu_low, cpu_high, cpu_verdict = verdict(cpu_ratios, args.criterion)
            print(
                f"  wall  matched ratio median (B/A): {wall_median:.4f}  "
                f"95% CI [{wall_low:.4f}, {wall_high:.4f}]  -> {wall_verdict}"
            )
            print(f"  cpu   A median: {statistics.median(a_cpu):.2f} {_cpu_unit()}")
            print(f"  cpu   B median: {statistics.median(b_cpu):.2f} {_cpu_unit()}")
            print(
                f"  cpu   matched ratio median (B/A): {cpu_median:.4f}  "
                f"95% CI [{cpu_low:.4f}, {cpu_high:.4f}]  -> {cpu_verdict}"
            )
            decision = wall_verdict if wall_primary else cpu_verdict
        print(
            f"  requests median A: {statistics.median(a_requests):.0f}, "
            f"B: {statistics.median(b_requests):.0f}, planned: {args.planned_requests}"
        )
        print(
            f"  decision (primary: "
            f"{'peak WS' if args.criterion == 'rss' else ('wall' if wall_primary else 'cpu')}): "
            f"{decision}"
        )

        if args.check_split:
            planned = (
                args.planned_requests if args.planned_requests is not None else args.connections
            )
            a_median = statistics.median(a_requests)
            b_median = statistics.median(b_requests)
            if a_median != planned or b_median <= planned:
                print(
                    f"\nH-B GEÇERSİZ (bölme tetiklenmedi): requests A={a_median:.0f} "
                    f"B={b_median:.0f}, planned={planned}"
                )
                return 1
            print(f"  split check: A={a_median:.0f} = planned, B={b_median:.0f} > planned -> OK")

        if args.criterion == "hot-path":
            resolved = cpu_low >= HOT_PATH_LOW and cpu_high <= HOT_PATH_HIGH
        elif args.criterion == "limiter-load":
            resolved = cpu_high <= LIMITER_TARGET or cpu_low > LIMITER_TARGET
        elif args.criterion == "split-gain":
            resolved = decision in ("karşılandı", "karşılanmadı")
        else:  # split-no-harm and rss always reach a verdict
            resolved = True
        if resolved:
            return 0
    print("\nverdict: sonuç turlarda kesinleşmedi; 'regresyon yok' DENEMEZ")
    return 0


def run_levels(
    args: argparse.Namespace,
    levels: list[int],
    base_url: str,
    work: Path,
    payload_size: int,
    sha: str,
) -> int:
    rng = random.Random(0x5E71)
    samples: dict[int, list[tuple[float, float, int, float | None, float | None]]] = {
        level: [] for level in levels
    }
    for level in levels:
        run_once(
            args.b,
            args.b_args,
            _with_run(base_url, f"levelwarm{level}"),
            work / f"level-warm-{level}.bin",
            payload_size,
            sha,
            level,
            args.timeout,
        )
    for repetition in range(args.runs):
        busy_before = sample_busy_percent(args.noise_seconds)
        order = list(levels)
        rng.shuffle(order)
        for position, level in enumerate(order):
            measurement = run_once(
                args.b,
                args.b_args,
                _with_run(base_url, f"L{repetition}-{level}"),
                work / f"level-{level}.bin",
                payload_size,
                sha,
                level,
                args.timeout,
            )
            samples[level].append(measurement)
            write_raw_rows(
                args.scenario,
                repetition,
                repetition,
                f"{position + 1}of{len(order)}",
                f"c{level}",
                level,
                True,
                measurement,
                payload_size,
            )
        busy_after = sample_busy_percent(args.noise_seconds)
        log_meta(
            args.scenario,
            f"repetition={repetition + 1} order={','.join(str(level) for level in order)} "
            f"busy_before={busy_before}% busy_after={busy_after}%",
        )
        print(
            f"\r  repetition {repetition + 1}/{args.runs}", end="", file=sys.stderr, flush=True
        )
    print("", file=sys.stderr)

    speeds: dict[int, list[float]] = {}
    level_peaks: dict[int, float] = {}
    print(f"\nscenario {args.scenario}: {payload_size // MIB} MiB, {args.runs} runs per level")
    print(
        f"{'level':>6} {'runs':>5} {'wall med':>10} {'MiB/s med':>10} {'95% CI':>19} "
        f"{'speedup vs ' + str(args.reference_level):>18} {'cpu med':>12} {'peak WS':>9}"
    )
    for level in levels:
        runs = samples[level]
        bytes_per_run = payload_size
        speeds[level] = [
            bytes_per_run * 1000.0 / wall for wall, _cpu, _req, _ws, _commit in runs
        ]
        low, high = median_ci(speeds[level])
        speedup_text = "-"
        if args.reference_level in speeds and level != args.reference_level:
            speedup, speed_low, speed_high = ratio_of_medians_ci(
                speeds[level], speeds[args.reference_level]
            )
            speedup_text = f"{speedup:.2f}x [{speed_low:.2f}; {speed_high:.2f}]"
        peaks = [run[3] for run in runs if run[3] is not None]
        peak_text = "-"
        if peaks:
            level_peaks[level] = statistics.median(peaks)
            peak_text = f"{level_peaks[level]:.1f}MiB"
        print(
            f"{level:>6} {len(runs):>5} "
            f"{statistics.median([run[0] for run in runs]):>9.1f}ms "
            f"{statistics.median(speeds[level]) / MIB:>10.2f} "
            f"[{low / MIB:>7.2f}; {high / MIB:>7.2f}] "
            f"{speedup_text:>18} "
            f"{statistics.median([run[1] for run in runs]):>12.0f} {peak_text:>9}"
        )
    if args.criterion == "rss":
        slope, label = rss_level_verdict(level_peaks)
        medians = ", ".join(f"{level}: {value:.1f}" for level, value in level_peaks.items())
        print(f"\npeak WS medians (MiB): {medians or 'yok'}")
        if slope is None:
            print(f"rss verdict: {label}")
        else:
            print(f"rss verdict: eğim {slope:+.2f} MiB/bağlantı -> {label}")
        return 0
    scaling = scaling_verdict(speeds, args.reference_level, args.target_level)
    if scaling is None:
        print("\nscaling verdict: YOK (reference/target level ölçülmedi)")
        return 1
    median, low, high, label = scaling
    print(
        f"\nscaling verdict: {label}; speedup medyan {median:.2f}x "
        f"95% CI [{low:.2f}; {high:.2f}] (kernel: ön kayıtlı ölçüt {SCALING_TARGET:g}x)"
    )
    return 0


def _apply_sha256_placeholder(arguments: list[str], sha256: str) -> list[str]:
    """Replaces `{SHA256}` in the argv with the SHA-256 of the generated payload (S8e HASH-T)."""
    return [argument.replace("{SHA256}", sha256) for argument in arguments]


def selftest_peak_memory() -> int:
    """Runs a helper that touches 128 MiB and checks the recorded peak is within [128, 192] MiB."""
    if os.name != "nt":
        print("  rss: atlandı (bellek ölçümü yalnız Windows'ta)")
        return 0
    helper = (
        "x = bytearray(128 * 1024 * 1024)\n"
        "step = 4096\n"
        "x[::step] = b'\\x01' * (len(x) // step)\n"
    )
    PERF_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="flowget-selftest-rss-", dir=PERF_DIR) as temp:
        stderr_path = Path(temp) / "helper.stderr.txt"
        exit_code, _wall, _cpu, peak_ws, peak_commit = _run_and_measure(
            [sys.executable, "-c", helper], 120.0, stderr_path
        )
    if exit_code != 0:
        print(f"  rss: FAIL helper exited with {exit_code}")
        return 1
    if peak_ws is None or peak_commit is None:
        print("  rss: FAIL no memory measurement")
        return 1
    low, high = 128.0, 192.0
    state = "OK" if low <= peak_ws <= high else "FAIL"
    print(
        f"  rss: helper peak WS {peak_ws:.1f} MiB, peak commit {peak_commit:.1f} MiB "
        f"(expected {low:.0f}..{high:.0f} MiB) {state}"
    )
    return 0 if state == "OK" else 1


def selftest(rate_texts: list[str]) -> int:
    print("selftest: server rate accuracy, hash verification and peak-memory capture")
    failures = 0
    payload = os.urandom(32 * MIB)
    for index, text in enumerate(rate_texts):
        rate = parse_rate(text)
        if rate <= 0:
            print(f"  {text}: skipped (unlimited)")
            continue
        size = max(1 * MIB, min(32 * MIB, rate * 2))
        body = memoryview(payload)[:size]
        RangeHandler.payload = payload
        RangeHandler.rates = [rate]
        RangeHandler.counts = {}
        RangeHandler.profiles = {}
        RangeHandler.dropped = set()
        server = PerfServer(("127.0.0.1", 0), RangeHandler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        url = f"http://127.0.0.1:{server.server_address[1]}/selftest-{index}.bin"
        request = urllib.request.Request(url, headers={"Range": f"bytes=0-{size - 1}"})
        started = time.perf_counter()
        with urllib.request.urlopen(request, timeout=60) as response:  # noqa: S310 - loopback
            received = response.read()
        elapsed = time.perf_counter() - started
        server.shutdown()
        server.server_close()
        if len(received) != size:
            print(f"  {text}: FAIL received {len(received)} of {size} bytes")
            failures += 1
            continue
        achieved = size / elapsed
        ratio = achieved / rate
        state = "OK" if abs(ratio - 1.0) <= 0.10 else "FAIL"
        if state == "FAIL":
            failures += 1
        print(
            f"  {text:>6}: {size / MIB:5.1f} MiB in {elapsed:6.2f} s -> "
            f"{achieved / MIB:6.2f} MiB/s ({ratio:.3f}x) {state}"
        )

    with tempfile.TemporaryDirectory(prefix="flowget-selftest-", dir=PERF_DIR) as temp:
        sample = Path(temp) / "hash.bin"
        sample.write_bytes(payload[:1 * MIB])
        try:
            verify_output(sample, 1 * MIB, hashlib.sha256(payload[: 1 * MIB]).hexdigest())
            print("  hash: correct digest accepted")
        except RuntimeError as error:
            print(f"  hash: FAIL correct digest rejected: {error}")
            failures += 1
        try:
            verify_output(sample, 1 * MIB, "0" * 64)
            print("  hash: FAIL wrong digest accepted")
            failures += 1
        except RuntimeError:
            print("  hash: wrong digest rejected")

    # Drop injection (S7e retry cost): the first response closes early, the retry is served in full.
    RangeHandler.payload = payload
    RangeHandler.rates = []
    RangeHandler.counts = {}
    RangeHandler.profiles = {}
    RangeHandler.dropped = set()
    server = PerfServer(("127.0.0.1", 0), RangeHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_address[1]}/drop.bin?drop={64 * 1024}"
    headers = {"Range": f"bytes=0-{1 * MIB - 1}"}
    try:
        with urllib.request.urlopen(  # noqa: S310 - loopback
            urllib.request.Request(url, headers=headers), timeout=30
        ) as response:
            first = response.read()
        print(f"  drop: FAIL first response returned {len(first)} of {1 * MIB} bytes")
        failures += 1
    except http.client.IncompleteRead:
        print("  drop: first response closed early (CURLE_PARTIAL_FILE path)")
    with urllib.request.urlopen(  # noqa: S310 - loopback
        urllib.request.Request(url, headers=headers), timeout=30
    ) as response:
        second = response.read()
    if len(second) == 1 * MIB:
        print("  drop: resumed request served the full body")
    else:
        print(f"  drop: FAIL resumed request returned {len(second)} bytes")
        failures += 1
    server.shutdown()
    server.server_close()
    failures += selftest_peak_memory()
    print(f"selftest: {'PASS' if failures == 0 else f'FAIL ({failures})'}")
    return 0 if failures == 0 else 1


def _start_server(payload: bytes, rates: list[int]) -> tuple[PerfServer, threading.Thread, str]:
    RangeHandler.payload = payload
    RangeHandler.rates = rates
    RangeHandler.counts = {}
    RangeHandler.profiles = {}
    RangeHandler.dropped = set()
    server = PerfServer(("127.0.0.1", 0), RangeHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    url = f"http://127.0.0.1:{server.server_address[1]}/perf.bin"
    return server, thread, url


def _parse_levels(text: str) -> list[int]:
    levels = []
    for part in text.split(","):
        part = part.strip()
        if not part:
            continue
        level = int(part)
        if level < 1 or level > 64:
            raise ValueError("connection levels must be between 1 and 64")
        if level not in levels:
            levels.append(level)
    if not levels:
        raise ValueError("--levels needs at least one connection count")
    return levels


def main() -> int:
    # The evidence is captured from redirected output; keep it UTF-8 instead of the console code
    # page so the Turkish verdict words survive.
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--a", default="", help="A-side CLI (required for A/B)")
    parser.add_argument("--b", default="", help="B-side CLI (required for A/B and levels)")
    parser.add_argument("--a-args", default="", help="extra CLI arguments for A")
    parser.add_argument("--b-args", default="", help="extra CLI arguments for B")
    parser.add_argument("--connections", type=int, default=8)
    parser.add_argument("--pairs", type=int, default=30)
    parser.add_argument("--runs", type=int, default=30, help="runs per level in --levels mode")
    parser.add_argument("--levels", default="", help="comma-separated connection counts (H-A)")
    parser.add_argument("--reference-level", type=int, default=1)
    parser.add_argument("--target-level", type=int, default=8)
    parser.add_argument("--size-mib", type=int, default=256)
    parser.add_argument("--rates", default="", help="per-request rate list, e.g. 400K,4M,4M")
    parser.add_argument("--rounds", type=int, default=3, help="max rounds if the CI stays wide")
    parser.add_argument("--scenario", default="default", help="raw CSV name under build/perf/out")
    parser.add_argument(
        "--criterion",
        choices=("hot-path", "limiter-load", "scaling", "split-gain", "split-no-harm", "rss"),
        default="hot-path",
    )
    parser.add_argument("--check-split", action="store_true", help="H-B request-count validity")
    parser.add_argument("--planned-requests", type=int, default=None)
    parser.add_argument(
        "--drop-b-after",
        type=int,
        default=0,
        help="B side: close the first data response after N bytes (retry-cost measurement)",
    )
    parser.add_argument("--timeout", type=float, default=None, help="per-run timeout in seconds")
    parser.add_argument(
        "--noise-seconds",
        type=float,
        default=1.0,
        help="idle-CPU sampling window before/after a round",
    )
    parser.add_argument("--selftest", action="store_true", help="verify server rates and hashing")
    args = parser.parse_args()

    if args.selftest:
        rate_texts = [part for part in args.rates.split(",") if part.strip()]
        return selftest(rate_texts or ["4M", "2M", "1M", "400K"])

    if not re.fullmatch(r"[A-Za-z0-9_.-]+", args.scenario):
        print(
            "scenario must contain only letters, digits, dots, dashes or underscores",
            file=sys.stderr,
        )
        return 2
    if args.size_mib < 1:
        print("size-mib must be positive", file=sys.stderr)
        return 2
    if args.pairs < 1 or args.runs < 1:
        print("pairs and runs must be positive", file=sys.stderr)
        return 2
    if args.drop_b_after < 0:
        print("drop-b-after must be non-negative", file=sys.stderr)
        return 2
    try:
        rates = [parse_rate(part) for part in args.rates.split(",") if part.strip()] if args.rates else []
        levels = _parse_levels(args.levels) if args.levels else []
    except ValueError as error:
        print(error, file=sys.stderr)
        return 2

    if levels:
        if args.criterion not in ("scaling", "rss"):
            print("--levels requires --criterion scaling or rss", file=sys.stderr)
            return 2
        if not os.path.isfile(args.b):
            print("missing B-side binary; build windows-x64 first", file=sys.stderr)
            return 1
        args.b_args = shlex.split(args.b_args)
        payload = os.urandom(args.size_mib * MIB)
        expected_sha256 = hashlib.sha256(payload).hexdigest()
        args.b_args = _apply_sha256_placeholder(args.b_args, expected_sha256)
        server, _thread, base_url = _start_server(payload, rates)
        PERF_DIR.mkdir(parents=True, exist_ok=True)
        work = Path(tempfile.mkdtemp(prefix="flowget-ab-", dir=PERF_DIR))
        print(f"B: {args.b} {' '.join(args.b_args)}".rstrip())
        print(
            f"payload: {args.size_mib} MiB, runs per level: {args.runs}, "
            f"levels: {levels}, rates: {rates}"
        )
        try:
            return run_levels(args, levels, base_url, work, len(payload), expected_sha256)
        finally:
            server.shutdown()
            server.server_close()
            _remove_work(work)

    if not os.path.isfile(args.a) or not os.path.isfile(args.b):
        print("missing binary; build windows-x64 first", file=sys.stderr)
        return 1
    args.a_args = shlex.split(args.a_args)
    args.b_args = shlex.split(args.b_args)
    args.a_split = "--no-dynamic-split" not in args.a_args
    args.b_split = "--no-dynamic-split" not in args.b_args
    payload = os.urandom(args.size_mib * MIB)
    expected_sha256 = hashlib.sha256(payload).hexdigest()
    args.a_args = _apply_sha256_placeholder(args.a_args, expected_sha256)
    args.b_args = _apply_sha256_placeholder(args.b_args, expected_sha256)
    server, _thread, base_url = _start_server(payload, rates)
    PERF_DIR.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="flowget-ab-", dir=PERF_DIR))

    print(f"A: {args.a} {' '.join(args.a_args)}".rstrip())
    print(f"B: {args.b} {' '.join(args.b_args)}".rstrip())
    print(
        f"payload: {args.size_mib} MiB, pairs per round: {args.pairs}, "
        f"connections: {args.connections}, criterion: {args.criterion}, rates: {rates}"
    )
    try:
        return run_ab(args, base_url, work, len(payload), expected_sha256)
    finally:
        server.shutdown()
        server.server_close()
        _remove_work(work)


def _remove_work(work: Path) -> None:
    for name in os.listdir(work):
        try:
            (work / name).unlink()
        except OSError:
            pass
    try:
        os.rmdir(work)
    except OSError:
        pass


if __name__ == "__main__":
    raise SystemExit(main())
