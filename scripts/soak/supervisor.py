"""S9g soak supervisor: starts the soak server + harness, runs steady/chaos phases, restarts after
hard kills in chaos, measures restart lock time from the harness samples, scans for the fake
credential secret, runs scripts/soak/analyze.py and writes run.json + report.md.

Standard library only. POSIX and Windows.
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
import platform
import random
import re
import shutil
import sqlite3
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent.parent
ANALYZE = HERE / "analyze.py"
SECRET = b"S3CR3T-xyz"
RESTART_LOCK_LIMIT_MS = 2000
MIN_RESTART_SECONDS = 30.0
SUPERVISOR_VERSION = "S9g1-1"
MIN_PHASES = ("steady", "chaos")
SKIP_SCAN_SUFFIXES = (".db", ".db-wal", ".db-shm", ".db-journal", "-wal", "-shm", "-journal", ".lock")


class SupervisorError(RuntimeError):
    pass


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat().replace("+00:00", "Z")


def parse_phase_plan(text: str, unit: str) -> list[tuple[str, float]]:
    """Parses 'steady:6,chaos:2'. Unit is 'hours' or 'min'; returns durations in seconds."""
    if not text.strip():
        raise SupervisorError("--phase-plan cannot be empty")
    scale = 3600.0 if unit == "hours" else 60.0
    phases: list[tuple[str, float]] = []
    seen: set[str] = set()
    for raw in text.split(","):
        item = raw.strip()
        if not item:
            raise SupervisorError(f"empty phase item in --phase-plan: {text!r}")
        if ":" not in item:
            raise SupervisorError(f"phase item must be name:duration: {item!r}")
        name, value_text = (part.strip() for part in item.split(":", 1))
        if name not in MIN_PHASES:
            raise SupervisorError(f"unknown phase {name!r} (expected steady or chaos)")
        if name in seen:
            raise SupervisorError(f"duplicate phase {name!r}")
        try:
            value = float(value_text)
        except ValueError as exc:
            raise SupervisorError(f"invalid duration for phase {name!r}: {value_text!r}") from exc
        if value <= 0.0:
            raise SupervisorError(f"phase {name!r} duration must be positive")
        seen.add(name)
        phases.append((name, value * scale))
    return phases


def pick_kill_delay(
    rng: random.Random,
    lo: float,
    hi: float,
    remaining: float,
    min_restart: float = MIN_RESTART_SECONDS,
) -> float | None:
    """Random delay in [lo, hi] leaving at least min_restart seconds before phase end."""
    if remaining < lo + min_restart:
        return None
    latest = min(hi, remaining - min_restart)
    if latest < lo:
        return None
    return rng.uniform(lo, latest)


def find_binary(explicit: str | None, env_name: str, name: str, build_dirs: list[str]) -> Path:
    if explicit:
        candidate = Path(explicit)
        if not candidate.is_file():
            raise SupervisorError(f"binary not found: {candidate}")
        return candidate.resolve()
    env_value = os.environ.get(env_name)
    if env_value:
        candidate = Path(env_value)
        if candidate.is_file():
            return candidate.resolve()
    candidates: list[Path] = []
    for build_dir in build_dirs:
        candidates.append(REPO_ROOT / "build" / build_dir / "tests" / name)
    if os.name == "nt":
        candidates += [c.with_suffix(".exe") for c in candidates]
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    raise SupervisorError(f"{name} not found; pass --harness/--server-bin or build first")


def relative_or_str(path: Path) -> str:
    try:
        return str(path.resolve().relative_to(REPO_ROOT))
    except ValueError:
        return str(path)


def detect_build_type(binary: Path) -> str:
    text = str(binary).replace("\\", "/").lower()
    for token in ("asan", "tsan", "ubsan"):
        if token in text:
            return token
    for parent in binary.parents:
        cache = parent / "CMakeCache.txt"
        if cache.is_file():
            try:
                lines = cache.read_text(encoding="utf-8", errors="replace").splitlines()
            except OSError:
                break
            for line in lines:
                if line.startswith("CMAKE_BUILD_TYPE:"):
                    return line.split("=", 1)[-1].strip() or "unknown"
            break
    if "debug" in text:
        return "Debug"
    if "release" in text:
        return "Release"
    return "unknown"


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def git_info() -> dict[str, object]:
    def run(args: list[str]) -> str | None:
        try:
            completed = subprocess.run(
                args,
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                timeout=10,
                check=False,
            )
        except (OSError, subprocess.SubprocessError):
            return None
        if completed.returncode != 0:
            return None
        return completed.stdout.strip()

    commit = run(["git", "rev-parse", "HEAD"])
    status = run(["git", "status", "--porcelain"])
    return {
        "commit": commit,
        "dirty": bool(status) if status is not None else None,
        "branch": run(["git", "rev-parse", "--abbrev-ref", "HEAD"]),
    }


def windows_power_plan() -> str | None:
    if os.name != "nt":
        return None
    try:
        completed = subprocess.run(
            ["powercfg", "/getactivescheme"],
            capture_output=True,
            text=True,
            timeout=10,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if completed.returncode != 0:
        return None
    return completed.stdout.strip() or None


def machine_info(out_path: Path) -> dict[str, object]:
    disk_free = None
    try:
        disk_free = shutil.disk_usage(out_path).free
    except OSError:
        pass
    info: dict[str, object] = {
        "node": platform.node(),
        "system": platform.system(),
        "release": platform.release(),
        "version": platform.version(),
        "machine": platform.machine(),
        "processor": platform.processor(),
        "cpu_count": os.cpu_count(),
        "disk_free_bytes": disk_free,
        "power_plan": windows_power_plan(),
    }
    try:
        import ctypes

        class MemoryStatus(ctypes.Structure):
            _fields_ = [
                ("dwLength", ctypes.c_ulong),
                ("dwMemoryLoad", ctypes.c_ulong),
                ("ullTotalPhys", ctypes.c_ulonglong),
                ("ullAvailPhys", ctypes.c_ulonglong),
                ("ullTotalPageFile", ctypes.c_ulonglong),
                ("ullAvailPageFile", ctypes.c_ulonglong),
                ("ullTotalVirtual", ctypes.c_ulonglong),
                ("ullAvailVirtual", ctypes.c_ulonglong),
                ("ullAvailExtendedVirtual", ctypes.c_ulonglong),
            ]

        status = MemoryStatus()
        status.dwLength = ctypes.sizeof(MemoryStatus)
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):  # type: ignore[attr-defined]
            info["total_ram_bytes"] = int(status.ullTotalPhys)
    except (AttributeError, OSError):
        pass
    return info


def format_number(value: float) -> str:
    text = f"{value:.6f}".rstrip("0").rstrip(".")
    return text or "0"


def wait_for_server(out_dir: Path, proc: subprocess.Popen[bytes], timeout: float = 30.0) -> int:
    port_file = out_dir / "server_port.txt"
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise SupervisorError(f"soak server exited early with code {proc.returncode}")
        try:
            text = port_file.read_text(encoding="utf-8").strip()
        except OSError:
            text = ""
        if text.isdigit():
            port = int(text)
            if 0 < port < 65536:
                return port
        time.sleep(0.02)
    raise SupervisorError("timed out waiting for soak server port file")


def stop_process(proc: subprocess.Popen[bytes] | None, timeout: float = 5.0) -> int | None:
    if proc is None:
        return None
    if proc.poll() is None:
        try:
            proc.terminate()
        except OSError:
            pass
        try:
            proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            try:
                proc.kill()
            except OSError:
                pass
            try:
                proc.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                pass
    return proc.poll()


def read_start_rows(samples_path: Path) -> dict[int, dict[str, object]]:
    """Returns incarnation -> {lock_ms, phase} from 'start' rows in samples.csv."""
    result: dict[int, dict[str, object]] = {}
    try:
        with samples_path.open("r", encoding="utf-8", errors="replace", newline="") as handle:
            reader = csv.DictReader(handle)
            for row in reader:
                if row.get("kind") != "start":
                    continue
                try:
                    incarnation = int(row.get("incarnation", ""))
                    lock_ms = int(row.get("lock_ms", ""))
                except (TypeError, ValueError):
                    continue
                result[incarnation] = {"lock_ms": lock_ms, "phase": row.get("phase", "")}
    except OSError:
        return result
    return result


def scan_text_hits(path: Path, locations: list[str]) -> int:
    try:
        data = path.read_bytes()
    except OSError:
        return 0
    count = data.count(SECRET)
    if count:
        locations.append(str(path))
    return count


def scan_secret(roots: list[Path], db_path: Path) -> tuple[int, list[str], str | None]:
    hits = 0
    locations: list[str] = []
    seen: set[Path] = set()
    for root in roots:
        if not root.exists():
            continue
        candidates = [root] if root.is_file() else sorted(root.rglob("*"))
        for candidate in candidates:
            if not candidate.is_file():
                continue
            resolved = candidate.resolve()
            if resolved in seen:
                continue
            seen.add(resolved)
            name = candidate.name.lower()
            if any(name.endswith(suffix) for suffix in SKIP_SCAN_SUFFIXES):
                continue
            hits += scan_text_hits(candidate, locations)
    db_error: str | None = None
    if db_path.is_file():
        try:
            uri = db_path.resolve().as_uri() + "?mode=ro"
            connection = sqlite3.connect(uri, uri=True, timeout=5.0)
            try:
                for (message,) in connection.execute("SELECT message FROM log_events"):
                    if message is not None and SECRET.decode() in str(message):
                        hits += str(message).count(SECRET.decode())
                        location = f"{db_path}:log_events.message"
                        if location not in locations:
                            locations.append(location)
            finally:
                connection.close()
        except sqlite3.Error as exc:
            db_error = str(exc)
    return hits, locations, db_error


class Supervisor:
    def __init__(self, args: argparse.Namespace) -> None:
        self.args = args
        self.out_dir = Path(args.out)
        self.server_dir = self.out_dir / "server"
        self.db_path = self.out_dir / "soak.db"
        self.samples_path = self.out_dir / "samples.csv"
        self.jobs_path = self.out_dir / "jobs.csv"
        self.server_proc: subprocess.Popen[bytes] | None = None
        self.harness_proc: subprocess.Popen[bytes] | None = None
        self.next_incarnation = 1
        self.kills: list[dict[str, object]] = []
        self.incarnations: list[dict[str, object]] = []
        self.phase_events: list[dict[str, object]] = []

        if args.jobs is not None:
            self.phases: list[tuple[str, float]] = [("steady", 0.0)]
        else:
            self.phases = parse_phase_plan(args.phase_plan, args.plan_unit)
            total = sum(duration for _, duration in self.phases)
            if args.hours is not None:
                expected = args.hours * 3600.0
                if abs(total - expected) > max(1.0, expected * 0.01):
                    raise SupervisorError(
                        f"phase plan total {total:.1f} s does not match --hours {args.hours} "
                        f"({expected:.1f} s)"
                    )

    def harness_command(self, phase: str, duration_s: float | None) -> list[str]:
        args = self.args
        command = [
            str(args.harness_bin),
            "--db",
            str(self.db_path),
            "--out",
            str(self.out_dir),
            "--server",
            self.server_url,
            "--seed",
            str(args.seed),
            "--phase",
            phase,
            "--sample-sec",
            format_number(args.sample_sec),
            "--drain-every-min",
            format_number(args.drain_every_min),
            "--max-concurrent",
            str(args.max_concurrent),
        ]
        if args.jobs is not None:
            command += ["--jobs", str(args.jobs)]
        else:
            assert duration_s is not None
            command += ["--duration-min", format_number(max(duration_s, 0.6) / 60.0)]
            command += ["--jobs-per-min", format_number(args.jobs_per_min)]
        if args.size_min_kib is not None:
            command += ["--size-min-kib", str(args.size_min_kib)]
        if args.size_max_kib is not None:
            command += ["--size-max-kib", str(args.size_max_kib)]
        if args.inject_leak_kib_per_job:
            command += ["--inject-leak-kib-per-job", str(args.inject_leak_kib_per_job)]
        if args.inject_corrupt_every:
            command += ["--inject-corrupt-every", str(args.inject_corrupt_every)]
        return command

    def start_server(self) -> None:
        server_out = self.server_dir
        server_out.mkdir(parents=True, exist_ok=True)
        command = [
            str(self.args.server_bin),
            "--out",
            str(server_out),
            "--sample-sec",
            format_number(self.args.sample_sec),
        ]
        stdout_path = self.server_dir.parent / "server.out.log"
        stderr_path = self.server_dir.parent / "server.err.log"
        with stdout_path.open("wb") as stdout_file, stderr_path.open("wb") as stderr_file:
            self.server_proc = subprocess.Popen(
                command,
                stdin=subprocess.DEVNULL,
                stdout=stdout_file,
                stderr=stderr_file,
                cwd=str(out_cwd()),
            )
        port = wait_for_server(server_out, self.server_proc)
        self.server_url = f"http://127.0.0.1:{port}"

    def spawn_harness(self, phase: str, duration_s: float | None) -> int:
        incarnation = self.next_incarnation
        self.next_incarnation += 1
        stdout_path = self.out_dir / f"harness_inc{incarnation:02d}.out.log"
        stderr_path = self.out_dir / f"harness_inc{incarnation:02d}.err.log"
        command = self.harness_command(phase, duration_s)
        with stdout_path.open("wb") as stdout_file, stderr_path.open("wb") as stderr_file:
            self.harness_proc = subprocess.Popen(
                command,
                stdin=subprocess.DEVNULL,
                stdout=stdout_file,
                stderr=stderr_file,
                cwd=str(out_cwd()),
            )
        self.incarnations.append(
            {
                "incarnation": incarnation,
                "phase": phase,
                "started_wall": utc_now(),
                "duration_s": duration_s,
                "pid": self.harness_proc.pid,
            }
        )
        return incarnation

    def run_steady(self, duration_s: float | None) -> None:
        incarnation = self.spawn_harness("steady", duration_s)
        assert self.harness_proc is not None
        started = time.monotonic()
        if self.args.jobs is not None:
            timeout = self.args.timeout_sec
        else:
            timeout = max(duration_s or 0.0, 1.0) + 300.0
        try:
            exit_code = self.harness_proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired as exc:
            self.harness_proc.kill()
            try:
                self.harness_proc.wait(timeout=15.0)
            except subprocess.TimeoutExpired:
                pass
            raise SupervisorError(f"steady harness timed out after {timeout:.0f} s") from exc
        elapsed = time.monotonic() - started
        self.incarnations[-1]["exit_code"] = exit_code
        self.incarnations[-1]["elapsed_s"] = elapsed
        self.incarnations[-1]["killed"] = False
        self.phase_events.append(
            {
                "phase": "steady",
                "incarnation": incarnation,
                "exit_code": exit_code,
                "elapsed_s": round(elapsed, 3),
            }
        )
        if exit_code != 0:
            raise SupervisorError(f"steady harness (incarnation {incarnation}) exited {exit_code}")

    def kill_harness(self, phase: str, phase_start: float, incarnation: int) -> None:
        assert self.harness_proc is not None
        killed_at = time.monotonic()
        self.harness_proc.kill()
        try:
            exit_code = self.harness_proc.wait(timeout=15.0)
        except subprocess.TimeoutExpired as exc:
            raise SupervisorError("killed harness did not exit") from exc
        elapsed = killed_at - phase_start
        self.kills.append(
            {
                "phase": phase,
                "killed_incarnation": incarnation,
                "at_phase_s": round(elapsed, 3),
                "restarted_incarnation": incarnation + 1,
                "wall": utc_now(),
            }
        )
        self.incarnations[-1]["exit_code"] = exit_code
        self.incarnations[-1]["elapsed_s"] = elapsed
        self.incarnations[-1]["killed"] = True

    def run_chaos(self, duration_s: float, rng: random.Random) -> None:
        if self.args.plan_unit == "min":
            lo, hi = 180.0, 300.0
        else:
            lo, hi = 1200.0, 3600.0
        if self.args.kill_min_sec is not None:
            lo = self.args.kill_min_sec
        if self.args.kill_max_sec is not None:
            hi = self.args.kill_max_sec
        if lo <= 0.0 or hi < lo:
            raise SupervisorError("invalid chaos kill interval bounds")

        phase_start = time.monotonic()
        phase_end = phase_start + duration_s
        incarnation = self.spawn_harness("chaos", duration_s)
        kills_before = len(self.kills)
        started = False
        next_kill_at: float | None = None
        try:
            while True:
                assert self.harness_proc is not None
                exit_code = self.harness_proc.poll()
                if exit_code is not None:
                    self.incarnations[-1]["exit_code"] = exit_code
                    self.incarnations[-1]["killed"] = False
                    if exit_code != 0:
                        raise SupervisorError(
                            f"chaos harness (incarnation {incarnation}) exited {exit_code}"
                        )
                    break
                now = time.monotonic()
                if now >= phase_end:
                    try:
                        exit_code = self.harness_proc.wait(timeout=90.0)
                    except subprocess.TimeoutExpired as exc:
                        raise SupervisorError(
                            f"chaos harness (incarnation {incarnation}) did not finish after phase end"
                        ) from exc
                    self.incarnations[-1]["exit_code"] = exit_code
                    self.incarnations[-1]["killed"] = False
                    if exit_code != 0:
                        raise SupervisorError(
                            f"chaos harness (incarnation {incarnation}) exited {exit_code}"
                        )
                    break
                if not started and incarnation in read_start_rows(self.samples_path):
                    started = True
                    remaining = phase_end - time.monotonic()
                    delay = pick_kill_delay(rng, lo, hi, remaining, self.args.min_restart_sec)
                    next_kill_at = time.monotonic() + delay if delay is not None else None
                if next_kill_at is not None and now >= next_kill_at:
                    if phase_end - now < 1.0:
                        next_kill_at = None
                        continue
                    self.kill_harness("chaos", phase_start, incarnation)
                    remaining = phase_end - time.monotonic()
                    incarnation = self.spawn_harness("chaos", remaining)
                    started = False
                    next_kill_at = None
                    continue
                if next_kill_at is None:
                    wake_at = phase_end
                    if not started:
                        wake_at = min(phase_end, now + 0.02)
                else:
                    wake_at = min(phase_end, next_kill_at)
                wait_for = max(0.02, wake_at - time.monotonic())
                try:
                    exit_code = self.harness_proc.wait(timeout=wait_for)
                    self.incarnations[-1]["exit_code"] = exit_code
                    self.incarnations[-1]["killed"] = False
                    if exit_code != 0:
                        raise SupervisorError(
                            f"chaos harness (incarnation {incarnation}) exited {exit_code}"
                        )
                    break
                except subprocess.TimeoutExpired:
                    continue
        finally:
            self.phase_events.append(
                {
                    "phase": "chaos",
                    "duration_s": duration_s,
                    "kills": len(self.kills) - kills_before,
                    "elapsed_s": round(time.monotonic() - phase_start, 3),
                }
            )

    def run_phases(self) -> None:
        rng = random.Random(self.args.seed ^ 0x5A0C)
        for phase, duration_s in self.phases:
            if phase == "steady":
                if self.args.jobs is not None:
                    self.run_steady(None)
                else:
                    self.run_steady(duration_s)
            else:
                self.run_chaos(duration_s, rng)

    def stop_server(self) -> None:
        if self.server_proc is not None:
            self.server_exit_code = stop_process(self.server_proc, timeout=5.0)
            self.server_proc = None

    def build_manifest(self, status: str, error: str | None) -> dict[str, object]:
        harness_bin = self.args.harness_bin
        server_bin = self.args.server_bin
        return {
            "supervisor_version": SUPERVISOR_VERSION,
            "status": status,
            "error": error,
            "started_wall": self.started_wall,
            "finished_wall": utc_now(),
            "seed": self.args.seed,
            "mode": self.args.mode,
            "plan_unit": self.args.plan_unit,
            "phase_plan": [
                {"phase": phase, "duration_s": duration_s} for phase, duration_s in self.phases
            ],
            "jobs": self.args.jobs,
            "sample_sec": self.args.sample_sec,
            "drain_every_min": self.args.drain_every_min,
            "max_concurrent": self.args.max_concurrent,
            "jobs_per_min": None if self.args.jobs is not None else self.args.jobs_per_min,
            "inject_leak_kib_per_job": self.args.inject_leak_kib_per_job,
            "inject_corrupt_every": self.args.inject_corrupt_every,
            "size_min_kib": self.args.size_min_kib,
            "size_max_kib": self.args.size_max_kib,
            "git": git_info(),
            "versions": {
                "python": platform.python_version(),
                "python_executable": sys.executable,
                "platform": platform.platform(),
            },
            "build": {
                "type": detect_build_type(harness_bin),
                "harness": relative_or_str(harness_bin),
                "harness_sha256": file_sha256(harness_bin),
                "server": relative_or_str(server_bin),
                "server_sha256": file_sha256(server_bin),
            },
            "machine": machine_info(self.out_dir),
            "environment": {
                "power_plan": windows_power_plan(),
                "notes": self.args.notes or "",
            },
            "incarnations": self.incarnations,
            "kills": self.kills,
            "restart_locks": self.restart_locks,
            "phase_events": self.phase_events,
            "server_exit_code": getattr(self, "server_exit_code", None),
            "secret_scan": self.secret_scan,
            "analyzer": self.analyzer_result,
        }


def out_cwd() -> Path:
    return REPO_ROOT if REPO_ROOT.is_dir() else Path.cwd()


def run_analyzer(samples: Path, jobs: Path, out_report: Path, mode: str, secret_hits: int) -> dict[str, object]:
    log_path = out_report.parent / "analyzer.log"
    command = [
        sys.executable,
        str(ANALYZE),
        "--samples",
        str(samples),
        "--jobs",
        str(jobs),
        "--out",
        str(out_report),
        "--mode",
        mode,
        "--secret-hits",
        str(secret_hits),
    ]
    try:
        with log_path.open("w", encoding="utf-8", newline="\n") as log_file:
            completed = subprocess.run(
                command,
                stdout=log_file,
                stderr=subprocess.STDOUT,
                timeout=120,
                check=False,
            )
        exit_code = completed.returncode
    except (OSError, subprocess.SubprocessError) as exc:
        return {"exit_code": None, "report": str(out_report), "error": str(exc), "reasons": []}
    overall = None
    reasons: list[str] = []
    if out_report.is_file():
        text = out_report.read_text(encoding="utf-8", errors="replace")
        match = re.search(r"Genel hüküm: (\w+)", text)
        if match:
            overall = match.group(1)
        problems = re.search(r"^- Sorunlu ölçütler: (.+)$", text, re.MULTILINE)
        if problems:
            reasons = [part.strip() for part in problems.group(1).split(" | ") if part.strip()]
    return {
        "exit_code": exit_code,
        "report": str(out_report),
        "overall": overall,
        "reasons": reasons,
        "log": str(log_path),
    }


def format_summary(
    status: str,
    analyzer_result: dict[str, object],
    secret_hits: int,
    kills: int,
    out_dir: Path,
    error: str | None,
) -> str:
    reasons: list[str] = []
    if error:
        reasons.append(f"supervisor={error}")
    raw_reasons = analyzer_result.get("reasons")
    if isinstance(raw_reasons, list):
        reasons.extend(f"analyzer={reason}" for reason in raw_reasons)
    reason_text = f" reasons={'; '.join(reasons)}" if reasons else ""
    return (
        f"supervisor: status={status} verdict={analyzer_result.get('overall')} "
        f"secret_hits={secret_hits} kills={kills}{reason_text} out={out_dir}"
    )


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="S9g soak supervisor (stdlib only)")
    parser.add_argument("--hours", type=float, default=None, help="total planned duration in hours")
    parser.add_argument(
        "--phase-plan",
        default="steady:6,chaos:2",
        help='phase durations, e.g. "steady:6,chaos:2"',
    )
    parser.add_argument(
        "--plan-unit",
        choices=["hours", "min"],
        default="hours",
        help="unit of --phase-plan durations (trial uses min)",
    )
    parser.add_argument("--out", required=True, help="output directory")
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--jobs", type=int, default=None, help="dry-run: single steady --jobs run")
    parser.add_argument("--mode", choices=["full", "trial"], default="full")
    parser.add_argument("--sample-sec", type=float, default=30.0)
    parser.add_argument("--drain-every-min", type=float, default=20.0)
    parser.add_argument("--max-concurrent", type=int, default=4)
    parser.add_argument(
        "--jobs-per-min",
        type=float,
        default=30.0,
        help="feed pacing for duration runs (target load ~30 jobs/min); --jobs dry-runs ignore it",
    )
    parser.add_argument("--size-min-kib", type=int, default=None)
    parser.add_argument("--size-max-kib", type=int, default=None)
    parser.add_argument("--inject-leak-kib-per-job", type=int, default=0)
    parser.add_argument("--inject-corrupt-every", type=int, default=0)
    parser.add_argument("--kill-min-sec", type=float, default=None)
    parser.add_argument("--kill-max-sec", type=float, default=None)
    parser.add_argument("--min-restart-sec", type=float, default=MIN_RESTART_SECONDS)
    parser.add_argument("--timeout-sec", type=float, default=600.0, help="--jobs dry-run watchdog")
    parser.add_argument("--harness", default=None)
    parser.add_argument("--server-bin", default=None)
    parser.add_argument("--notes", default=None)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    if args.sample_sec <= 0.0 or args.drain_every_min <= 0.0:
        print("supervisor: sample/drain values must be positive", file=sys.stderr)
        return 2
    if args.max_concurrent < 1 or args.max_concurrent > 64:
        print("supervisor: --max-concurrent must be 1..64", file=sys.stderr)
        return 2
    if args.jobs_per_min <= 0.0:
        print("supervisor: --jobs-per-min must be positive", file=sys.stderr)
        return 2
    if args.jobs is not None and args.jobs <= 0:
        print("supervisor: --jobs must be positive", file=sys.stderr)
        return 2
    if args.min_restart_sec <= 0.0:
        print("supervisor: --min-restart-sec must be positive", file=sys.stderr)
        return 2

    default_dirs = (
        ["windows-x64", "windows-x64-release", "windows-x64-debug"]
        if os.name == "nt"
        else ["linux-x64", "linux-x64-asan", "linux-x64-tsan", "linux-x64-debug"]
    )
    try:
        args.harness_bin = find_binary(
            args.harness,
            "FLOWGET_SOAK_PATH",
            "flowget_soak" + (".exe" if os.name == "nt" else ""),
            default_dirs,
        )
        args.server_bin = find_binary(
            args.server_bin,
            "FLOWGET_SOAK_SERVER_PATH",
            "flowget_soak_server" + (".exe" if os.name == "nt" else ""),
            default_dirs,
        )
    except SupervisorError as exc:
        print(f"supervisor: {exc}", file=sys.stderr)
        return 2

    out_dir = Path(args.out)
    if out_dir.exists() and (out_dir / "samples.csv").exists():
        print(
            f"supervisor: output directory already has samples.csv, use a fresh --out: {out_dir}",
            file=sys.stderr,
        )
        return 2
    out_dir.mkdir(parents=True, exist_ok=True)
    try:
        supervisor = Supervisor(args)
    except SupervisorError as exc:
        print(f"supervisor: {exc}", file=sys.stderr)
        return 2

    supervisor.started_wall = utc_now()
    supervisor.server_exit_code = None
    supervisor.secret_scan = {"hits": None, "locations": [], "db_error": None}
    supervisor.analyzer_result = {"exit_code": None, "report": str(out_dir / "report.md")}
    supervisor.restart_locks = []
    status = "ok"
    error: str | None = None
    exit_code = 0

    try:
        supervisor.start_server()
        supervisor.run_phases()
    except KeyboardInterrupt:
        status = "INVALID"
        error = "interrupted"
        exit_code = 130
        print("supervisor: interrupted, shutting down", file=sys.stderr)
    except SupervisorError as exc:
        status = "INVALID"
        error = str(exc)
        exit_code = 1
        print(f"supervisor: {exc}", file=sys.stderr)
    finally:
        stop_process(supervisor.harness_proc, timeout=5.0)
        supervisor.stop_server()
        if error == "interrupted":
            exit_code = 130

    # Attach lock measurements to kill restarts (harness writes lock_ms into the start row).
    starts = read_start_rows(supervisor.samples_path)
    for kill in supervisor.kills:
        restarted = int(kill["restarted_incarnation"])
        info = starts.get(restarted)
        lock_ms = info["lock_ms"] if info is not None else None
        kill["lock_ms"] = lock_ms
        kill["lock_ok"] = lock_ms is not None and int(lock_ms) <= RESTART_LOCK_LIMIT_MS
        supervisor.restart_locks.append(
            {
                "incarnation": restarted,
                "lock_ms": lock_ms,
                "limit_ms": RESTART_LOCK_LIMIT_MS,
                "ok": kill["lock_ok"],
            }
        )
        if status == "ok" and not kill["lock_ok"]:
            status = "INVALID"
            error = (
                f"restart lock acquisition exceeded {RESTART_LOCK_LIMIT_MS} ms or missing "
                f"(incarnation {restarted}, lock_ms={lock_ms})"
            )
            exit_code = 1

    # Secret scan over harness/server logs, outputs and DB log_events (not the DB file itself).
    hits, locations, db_error = scan_secret(
        [out_dir, supervisor.server_dir], supervisor.out_dir / "soak.db"
    )
    supervisor.secret_scan = {"hits": hits, "locations": locations, "db_error": db_error}

    # Run analyzer when there is something to analyze (even on INVALID, for diagnostics).
    if supervisor.samples_path.is_file() and supervisor.jobs_path.is_file():
        supervisor.analyzer_result = run_analyzer(
            supervisor.samples_path,
            supervisor.jobs_path,
            out_dir / "report.md",
            args.mode,
            hits,
        )
        if supervisor.analyzer_result.get("exit_code") not in (0, None) and status == "ok":
            status = "INVALID"
            error = f"analyzer exited {supervisor.analyzer_result.get('exit_code')}"
            exit_code = 1
    elif status == "ok":
        status = "INVALID"
        error = "analyzer inputs missing (samples.csv/jobs.csv)"
        exit_code = 1

    manifest = supervisor.build_manifest(status, error)
    manifest_path = out_dir / "run.json"
    manifest_path.write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    print(
        format_summary(
            status,
            supervisor.analyzer_result,
            hits,
            len(supervisor.kills),
            out_dir,
            error,
        )
    )
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
