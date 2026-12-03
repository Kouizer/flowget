#!/usr/bin/env python3
"""Matched-pair A/B benchmark for the FlowGet CLI.

Runs two CLI binaries (or the same binary with different arguments) against a loopback range
server. The order of each pair alternates at random with a fixed seed. For every run it records the
wall clock and the client process CPU time (user + kernel); the report is the median of the matched
B/A ratios and a 95 % bootstrap CI over 10,000 resamples of the pairs.

Raw rows go to build/perf/out/<scenario>.csv (not committed). Run this on a quiet machine, with no
builds or other WSL work in parallel:

    .\\scripts\\perf\\ab.ps1 -Scenario H8

The CLI is fixed to `get <url> -o <file> --connections <n>`; extra arguments can be passed per side
with `--a-args` / `--b-args`, for example `--b-args "--rate-limit 4G"`. The pre-registered criterion
is selected with `--criterion` (hot-path or limiter-load); the primary metric is client CPU time.
"""

from __future__ import annotations

import argparse
import csv
import ctypes
import hashlib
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
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parents[1]
PERF_DIR = REPO_ROOT / "build" / "perf"
OUT_DIR = PERF_DIR / "out"
WARMUP = 2
HOT_PATH_LOW = 0.95
HOT_PATH_HIGH = 1.05
LIMITER_TARGET = 1.02
BOOTSTRAP_ITERATIONS = 10_000


class RangeHandler(http.server.BaseHTTPRequestHandler):
    payload = b""

    def _serve(self) -> None:
        data = self.payload
        range_header = self.headers.get("Range")
        status = 200
        body = memoryview(data)
        if range_header:
            match = re.match(r"bytes=(\d+)-(\d*)", range_header)
            if match:
                start = int(match.group(1))
                end = int(match.group(2)) if match.group(2) else len(data) - 1
                end = min(end, len(data) - 1)
                # Zero copy: the server must not clone a 256 MiB body for every range request.
                body = memoryview(data)[start : end + 1]
                status = 206
                self.send_response(status)
                self.send_header("Content-Range", f"bytes {start}-{end}/{len(data)}")
            else:
                self.send_response(status)
        else:
            self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("ETag", '"flowget-perf-v1"')
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    do_GET = _serve
    do_HEAD = _serve

    def log_message(self, *_args) -> None:
        pass


def _process_cpu_ms_windows(process: subprocess.Popen[bytes]) -> float:
    from ctypes import wintypes

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    file_time = ctypes.POINTER(wintypes.FILETIME)
    kernel32.GetProcessTimes.argtypes = [
        wintypes.HANDLE,
        file_time,
        file_time,
        file_time,
        file_time,
    ]
    kernel32.GetProcessTimes.restype = wintypes.BOOL
    times = [wintypes.FILETIME() for _ in range(4)]
    if not kernel32.GetProcessTimes(
        wintypes.HANDLE(process._handle),  # noqa: SLF001 - the handle is still open after wait()
        *[ctypes.byref(value) for value in times],
    ):
        raise ctypes.WinError(ctypes.get_last_error())
    kernel = (times[2].dwHighDateTime << 32) | times[2].dwLowDateTime
    user = (times[3].dwHighDateTime << 32) | times[3].dwLowDateTime
    return (kernel + user) / 10_000.0


def _run_and_measure(command: list[str], timeout: float | None) -> tuple[int, float, float]:
    """Returns (exit code, wall ms, client CPU ms)."""
    process = subprocess.Popen(
        command,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    started = time.perf_counter()
    if os.name == "nt":
        process.wait(timeout=timeout)
        wall_ms = (time.perf_counter() - started) * 1000.0
        cpu_ms = _process_cpu_ms_windows(process)
        return process.returncode, wall_ms, cpu_ms

    import resource

    _, status, usage = os.wait4(process.pid, 0)
    wall_ms = (time.perf_counter() - started) * 1000.0
    process.returncode = os.waitstatus_to_exitcode(status)
    cpu_ms = (usage.ru_utime + usage.ru_stime) * 1000.0
    return process.returncode, wall_ms, cpu_ms


def _file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for chunk in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def run_once(
    cli: str,
    extra_args: list[str],
    url: str,
    output: Path,
    expected_size: int,
    expected_sha256: str,
    connections: int,
    timeout: float | None,
) -> tuple[float, float]:
    # A sidecar makes the next run skip the download, so every measurement starts clean.
    for path in (output, output.with_name(output.name + ".flowget"), output.with_name(output.name + ".flowget.tmp")):
        try:
            path.unlink()
        except FileNotFoundError:
            pass
    command = [cli, "get", url, "-o", str(output), "--connections", str(connections)]
    command.extend(extra_args)
    exit_code, wall_ms, cpu_ms = _run_and_measure(command, timeout)
    if exit_code != 0:
        raise RuntimeError(f"{cli} {' '.join(extra_args)} exited with {exit_code}")
    size = output.stat().st_size
    if size != expected_size:
        raise RuntimeError(f"{cli} produced {size} bytes, expected {expected_size}")
    actual_sha256 = _file_sha256(output)
    if actual_sha256 != expected_sha256:
        raise RuntimeError(f"{cli} produced SHA-256 {actual_sha256}, expected {expected_sha256}")
    cores = os.cpu_count() or 1
    if cpu_ms <= 0.0 or cpu_ms > wall_ms * cores + 1.0:
        raise RuntimeError(f"implausible CPU time {cpu_ms:.2f} ms for {wall_ms:.2f} ms wall")
    return wall_ms, cpu_ms


def bootstrap_ratio_ci(ratios: list[float], iterations: int = BOOTSTRAP_ITERATIONS) -> tuple[float, float]:
    rng = random.Random(0x5E6E)
    medians = []
    for _ in range(iterations):
        sample = [ratios[rng.randrange(len(ratios))] for _ in ratios]
        medians.append(statistics.median(sample))
    medians.sort()
    return medians[int(0.025 * len(medians))], medians[int(0.975 * len(medians)) - 1]


def write_raw_rows(
    scenario: str,
    round_index: int,
    pair_index: int,
    order: str,
    side: str,
    wall_ms: float,
    cpu_ms: float,
) -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / f"{scenario}.csv"
    new_file = not path.exists()
    with path.open("a", newline="", encoding="utf-8") as file:
        writer = csv.writer(file)
        if new_file:
            writer.writerow(
                ["scenario", "round", "pair", "order", "side", "wall_ms", "cpu_ms"]
            )
        writer.writerow(
            [scenario, round_index, pair_index, order, side, f"{wall_ms:.3f}", f"{cpu_ms:.3f}"]
        )


def run_round(
    args: argparse.Namespace,
    url: str,
    work: Path,
    expected_size: int,
    expected_sha256: str,
    round_index: int,
) -> tuple[list[float], list[float], list[float], list[float]]:
    rng = random.Random(0x5E6E + round_index)
    a_wall: list[float] = []
    a_cpu: list[float] = []
    b_wall: list[float] = []
    b_cpu: list[float] = []
    for _ in range(WARMUP):
        run_once(
            args.a, args.a_args, url, work / "warm-a.bin", expected_size, expected_sha256,
            args.connections, args.timeout,
        )
        run_once(
            args.b, args.b_args, url, work / "warm-b.bin", expected_size, expected_sha256,
            args.connections, args.timeout,
        )
    for pair in range(args.pairs):
        if rng.random() < 0.5:
            order = "AB"
            a_measurement = run_once(
                args.a, args.a_args, url, work / "a.bin", expected_size, expected_sha256,
                args.connections, args.timeout,
            )
            b_measurement = run_once(
                args.b, args.b_args, url, work / "b.bin", expected_size, expected_sha256,
                args.connections, args.timeout,
            )
        else:
            order = "BA"
            b_measurement = run_once(
                args.b, args.b_args, url, work / "b.bin", expected_size, expected_sha256,
                args.connections, args.timeout,
            )
            a_measurement = run_once(
                args.a, args.a_args, url, work / "a.bin", expected_size, expected_sha256,
                args.connections, args.timeout,
            )
        a_wall.append(a_measurement[0])
        a_cpu.append(a_measurement[1])
        b_wall.append(b_measurement[0])
        b_cpu.append(b_measurement[1])
        write_raw_rows(args.scenario, round_index, pair, order, "A", *a_measurement)
        write_raw_rows(args.scenario, round_index, pair, order, "B", *b_measurement)
        print(f"\r  pair {pair + 1}/{args.pairs}", end="", file=sys.stderr, flush=True)
    print("", file=sys.stderr)
    return a_wall, a_cpu, b_wall, b_cpu


def verdict(ratios: list[float], criterion: str) -> tuple[float, float, str]:
    median = statistics.median(ratios)
    low, high = bootstrap_ratio_ci(ratios)
    if criterion == "hot-path":
        if low >= HOT_PATH_LOW and high <= HOT_PATH_HIGH:
            return median, low, high, "fark dışlandı"
        return median, low, high, "belirsiz"
    if low > LIMITER_TARGET:
        return median, low, high, "hedef AŞILDI"
    if high <= LIMITER_TARGET:
        return median, low, high, "hedef karşılandı"
    return median, low, high, "belirsiz"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--a", required=True, help="A-side CLI")
    parser.add_argument("--b", required=True, help="B-side CLI")
    parser.add_argument("--a-args", default="", help="extra CLI arguments for A")
    parser.add_argument("--b-args", default="", help="extra CLI arguments for B")
    parser.add_argument("--connections", type=int, default=8)
    parser.add_argument("--pairs", type=int, default=30)
    parser.add_argument("--size-mib", type=int, default=256)
    parser.add_argument("--rounds", type=int, default=3, help="max rounds if the CI stays wide")
    parser.add_argument("--scenario", default="default", help="raw CSV name under build/perf/out")
    parser.add_argument("--criterion", choices=("hot-path", "limiter-load"), default="hot-path")
    parser.add_argument("--timeout", type=float, default=None, help="per-run timeout in seconds")
    args = parser.parse_args()

    if not re.fullmatch(r"[A-Za-z0-9_.-]+", args.scenario):
        print("scenario must contain only letters, digits, dots, dashes or underscores", file=sys.stderr)
        return 2
    if not os.path.isfile(args.a) or not os.path.isfile(args.b):
        print("missing binary; build windows-x64 first", file=sys.stderr)
        return 1
    if args.size_mib < 1:
        print("size-mib must be positive", file=sys.stderr)
        return 2

    args.a_args = shlex.split(args.a_args)
    args.b_args = shlex.split(args.b_args)
    payload_size = args.size_mib * 1024 * 1024
    payload = os.urandom(payload_size)
    RangeHandler.payload = payload
    expected_sha256 = hashlib.sha256(payload).hexdigest()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), RangeHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    url = f"http://127.0.0.1:{server.server_address[1]}/perf.bin"
    PERF_DIR.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="flowget-ab-", dir=PERF_DIR))

    print(f"A: {args.a} {' '.join(args.a_args)}".rstrip())
    print(f"B: {args.b} {' '.join(args.b_args)}".rstrip())
    print(
        f"payload: {args.size_mib} MiB, pairs per round: {args.pairs}, "
        f"connections: {args.connections}, criterion: {args.criterion}"
    )
    try:
        for round_index in range(args.rounds):
            a_wall, a_cpu, b_wall, b_cpu = run_round(
                args, url, work, payload_size, expected_sha256, round_index
            )
            wall_ratios = [b / a for a, b in zip(a_wall, b_wall)]
            cpu_ratios = [b / a for a, b in zip(a_cpu, b_cpu)]
            wall_median, wall_low, wall_high, wall_verdict = verdict(wall_ratios, args.criterion)
            cpu_median, cpu_low, cpu_high, cpu_verdict = verdict(cpu_ratios, args.criterion)
            print(f"\nround {round_index + 1} (pairs: {args.pairs})")
            print(f"  wall  A median: {statistics.median(a_wall):.2f} ms")
            print(f"  wall  B median: {statistics.median(b_wall):.2f} ms")
            print(f"  wall  matched ratio median (B/A): {wall_median:.4f}  "
                  f"95% CI [{wall_low:.4f}, {wall_high:.4f}]  -> {wall_verdict}")
            print(f"  cpu   A median: {statistics.median(a_cpu):.2f} ms")
            print(f"  cpu   B median: {statistics.median(b_cpu):.2f} ms")
            print(f"  cpu   matched ratio median (B/A): {cpu_median:.4f}  "
                  f"95% CI [{cpu_low:.4f}, {cpu_high:.4f}]  -> {cpu_verdict}")
            print(f"  decision (primary: cpu): {cpu_verdict}")
            if args.criterion == "hot-path":
                resolved = cpu_low >= HOT_PATH_LOW and cpu_high <= HOT_PATH_HIGH
            else:
                resolved = cpu_high <= LIMITER_TARGET or cpu_low > LIMITER_TARGET
            if resolved:
                return 0
        print("\nverdict: sonuç 3 turda kesinleşmedi; 'regresyon yok' DENEMEZ")
        return 0
    finally:
        server.shutdown()
        server.server_close()
        for name in os.listdir(work):
            try:
                (work / name).unlink()
            except OSError:
                pass
        os.rmdir(work)


if __name__ == "__main__":
    raise SystemExit(main())
