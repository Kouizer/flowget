#!/usr/bin/env python3
"""S9g soak analyzer (Python standard library only).

Reads samples.csv + jobs.csv produced by flowget_soak and writes a markdown report with one
PASS/FAIL/INVALID verdict per pre-registered criterion (tasks/measurements/S9g-soak-criteria.md).

Usage:
    py scripts/soak/analyze.py --samples build/soak/run/samples.csv \
        --jobs build/soak/run/jobs.csv --out build/soak/run/report.md \
        [--mode full|trial] [--secret-hits N]
"""

from __future__ import annotations

import argparse
import csv
import io
import sys
from pathlib import Path
from typing import Any

WAL_LIMIT_BYTES = 64 * 1024 * 1024
DENSE_HANDLE_FACTOR = 8  # K constant (may only be calibrated before the 8 h run)
QUIESCENT_HANDLE_INCREASE = 3
QUIESCENT_THREAD_INCREASE = 1
DENSE_THREAD_EXTRA = 4
RSS_MEDIAN_FACTOR = 1.10
RSS_STREAK_POINTS = 8
RSS_STREAK_FRACTION = 0.05
SLOPE_FRACTION = 0.10
DB_MEDIAN_FACTOR = 1.25
RATE_FACTOR = 0.75
GAP_FACTOR = 3.0
GAP_TOTAL_FRACTION = 0.05
RESTART_LOCK_LIMIT_MS = 2000

SAMPLE_NUMERIC_FIELDS = [
    "wall_ms",
    "mono_ms",
    "period_ms",
    "incarnation",
    "seq",
    "mem_bytes",
    "working_set_bytes",
    "rss_anon_bytes",
    "handle_count",
    "threads_raw",
    "threads_filtered",
    "db_bytes",
    "wal_bytes",
    "queued",
    "running",
    "paused",
    "completed_total",
    "failed_total",
    "cancelled_total",
    "tracked_jobs",
    "max_concurrent",
    "gap",
    "suspend",
]
OPTIONAL_SAMPLE_NUMERIC_FIELDS = ["lock_ms", "lock_free", "orphans"]
JOB_NUMERIC_FIELDS = ["job_id", "size_bytes", "completed_log_count", "attempts", "finished_wall_ms"]


class CsvError(Exception):
    pass


def _read_tolerant(path: Path, numeric_fields: list[str], optional_numeric: list[str]) -> list[dict[str, Any]]:
    """Read CSV rows; a malformed last row (killed mid-write) is ignored, middle errors are fatal."""
    text = path.read_text(encoding="utf-8", errors="replace")
    reader = csv.reader(io.StringIO(text))
    try:
        header = next(reader)
    except StopIteration as exc:
        raise CsvError(f"{path.name}: boş dosya") from exc
    header = [cell.strip() for cell in header]
    raw_rows = [row for row in reader if row and any(cell.strip() != "" for cell in row)]

    rows: list[dict[str, Any]] = []
    errors: list[str] = []
    for index, raw in enumerate(raw_rows):
        is_last = index == len(raw_rows) - 1
        try:
            if len(raw) != len(header):
                raise CsvError(f"kolon sayısı {len(raw)} != {len(header)}")
            row: dict[str, Any] = {name: cell.strip() for name, cell in zip(header, raw)}
            for field in numeric_fields:
                if field not in row:
                    raise CsvError(f"eksik kolon {field}")
                raw_value = row[field]
                if raw_value == "":
                    raise CsvError(f"boş sayısal alan {field}")
                row[field] = int(raw_value)
            for field in optional_numeric:
                if field not in row:
                    raise CsvError(f"eksik kolon {field}")
                raw_value = row[field]
                row[field] = int(raw_value) if raw_value != "" else None
            rows.append(row)
        except (CsvError, ValueError) as exc:
            if is_last:
                break  # truncated last line after a kill
            errors.append(f"satır {index + 2}: {exc}")
    if errors:
        raise CsvError("; ".join(errors))
    return rows


def median(values: list[float]) -> float:
    if not values:
        raise CsvError("medyan için boş liste")
    ordered = sorted(values)
    middle = len(ordered) // 2
    if len(ordered) % 2 == 1:
        return float(ordered[middle])
    return (ordered[middle - 1] + ordered[middle]) / 2.0


def theil_sen(points: list[tuple[float, float]]) -> float:
    """Median of pairwise slopes; points are (time_s, value). Returns 0 for <2 distinct times."""
    slopes: list[float] = []
    for i in range(len(points)):
        for j in range(i + 1, len(points)):
            dt = points[j][0] - points[i][0]
            if dt > 0:
                slopes.append((points[j][1] - points[i][1]) / dt)
    return median(slopes) if slopes else 0.0


def _fmt_bytes(value: float) -> str:
    return f"{value:.0f} B ({value / (1024 * 1024):.2f} MiB)"


class Analysis:
    def __init__(self) -> None:
        self.verdicts: dict[int, tuple[str, str]] = {}
        self.global_invalid: list[str] = []
        self.notes: list[str] = []
        self.mode = "full"
        self.sample_count = 0
        self.job_count = 0
        self.added_jobs = 0
        self.baseline_mem = 0.0

    def set(self, number: int, verdict: str, detail: str) -> None:
        self.verdicts[number] = (verdict, detail)

    def overall(self) -> str:
        if self.global_invalid:
            return "INVALID"
        verdicts = [verdict for verdict, _ in self.verdicts.values()]
        if "INVALID" in verdicts:
            return "INVALID"
        if "FAIL" in verdicts:
            return "FAIL"
        return "PASS"

    def problem_lines(self) -> list[str]:
        groups: dict[tuple[str, str], list[int]] = {}
        for number in range(1, 10):
            verdict, detail = self.verdicts.get(number, ("INVALID", "değerlendirilemedi"))
            if verdict in ("FAIL", "INVALID"):
                groups.setdefault((verdict, detail), []).append(number)
        return [
            f"{','.join(str(number) for number in numbers)}={verdict}: {detail}"
            for (verdict, detail), numbers in groups.items()
        ]


def _fallback_period(samples: list[dict[str, Any]]) -> int:
    deltas = [
        samples[i]["mono_ms"] - samples[i - 1]["mono_ms"]
        for i in range(1, len(samples))
        if samples[i]["incarnation"] == samples[i - 1]["incarnation"]
        and samples[i]["mono_ms"] > samples[i - 1]["mono_ms"]
    ]
    if deltas:
        return max(1, int(median([float(delta) for delta in deltas])))
    return 1000


def _mark_global_invalid(analysis: Analysis, reason: str) -> None:
    analysis.global_invalid.append(reason)
    for number in range(1, 9):
        analysis.set(number, "INVALID", reason)


def analyze_data(
    samples: list[dict[str, Any]],
    jobs: list[dict[str, Any]],
    mode: str,
    secret_hits: int | None,
) -> Analysis:
    analysis = Analysis()
    analysis.mode = mode
    analysis.sample_count = len(samples)
    analysis.job_count = len(jobs)

    if not samples:
        _mark_global_invalid(analysis, "samples.csv boş")
        analysis.set(9, "INVALID", "sır taraması yapılamadı")
        return analysis

    periods = [row["period_ms"] for row in samples if row["period_ms"] > 0]
    period_ms = int(median([float(value) for value in periods])) if periods else _fallback_period(samples)
    if period_ms <= 0:
        _mark_global_invalid(analysis, "örnek periyodu okunamadı")
        analysis.set(9, "INVALID", "sır taraması yapılamadı")
        return analysis

    # --- global sample integrity: gaps and wall/monotonic divergence ---
    gap_total_ms = 0
    for index in range(1, len(samples)):
        previous = samples[index - 1]
        current = samples[index]
        if current["incarnation"] != previous["incarnation"]:
            continue  # intentional chaos kill/restart gap, measured by restart lock criterion
        delta_wall = current["wall_ms"] - previous["wall_ms"]
        flagged_gap = delta_wall > GAP_FACTOR * period_ms or current["gap"] == 1
        if flagged_gap:
            gap_total_ms += max(delta_wall - period_ms, period_ms if current["gap"] == 1 else 0)
        delta_mono = current["mono_ms"] - previous["mono_ms"]
        drift = delta_wall - delta_mono
        if abs(drift) > GAP_FACTOR * period_ms or current["suspend"] == 1:
            _mark_global_invalid(analysis, f"makine uykusu/askıya alma şüphesi (satır {index + 1})")
            break
    if not analysis.global_invalid:
        duration_ms = max(1, samples[-1]["wall_ms"] - samples[0]["wall_ms"])
        gap_fraction = gap_total_ms / duration_ms
        if gap_fraction > GAP_TOTAL_FRACTION:
            _mark_global_invalid(
                analysis,
                f"örnek boşluğu toplamı %{gap_fraction * 100:.1f} > %5",
            )
        elif gap_total_ms > 0:
            analysis.notes.append(f"küçük örnek boşluğu: {gap_total_ms} ms (%{gap_fraction * 100:.2f})")

    # --- shared steady/quiescent subsets ---
    steady = [row for row in samples if row.get("phase") == "steady"]
    if not steady:
        steady = samples  # single-phase synthetic runs may omit phase values other than steady
    quiescent = [row for row in steady if row.get("kind") in ("quiescent", "final")]
    periodic = [row for row in steady if row.get("kind") == "periodic"]

    if mode == "trial":
        usable = quiescent[2:]
    else:
        steady_start = steady[0]["wall_ms"]
        steady_end = steady[-1]["wall_ms"]
        span = max(1, steady_end - steady_start)
        in_first_tenth = sum(1 for row in quiescent if (row["wall_ms"] - steady_start) < 0.10 * span)
        usable = quiescent[max(3, in_first_tenth) :]

    max_concurrent_values = [row["max_concurrent"] for row in steady if row["max_concurrent"] > 0]
    max_concurrent = max(max_concurrent_values) if max_concurrent_values else 0

    if analysis.global_invalid:
        analysis.set(9, *_secret_verdict(analysis, secret_hits))
        return analysis

    sufficient = len(usable) >= 3 and len(periodic) >= 1 and max_concurrent >= 1

    # --- criterion 1: RSS / private memory ---
    if len(usable) < 3:
        analysis.set(1, "INVALID", f"yetersiz boşaltma noktası: {len(usable)} kullanılabilir (<3)")
    else:
        values = [float(row["mem_bytes"]) for row in usable]
        baseline = median(values[:3])
        analysis.baseline_mem = baseline
        last3 = median(values[-3:])
        pass_3 = last3 <= baseline * RSS_MEDIAN_FACTOR + 1e-6

        streak_fail = False
        streak = 0
        for index in range(1, len(values)):
            if values[index] > values[index - 1]:
                streak += 1
            else:
                streak = 0
            if streak >= RSS_STREAK_POINTS:
                increase = values[index] - values[index - streak]
                if increase > baseline * RSS_STREAK_FRACTION:
                    streak_fail = True

        k = 5 if mode == "full" else max(1, min(5, len(usable) // 3))
        if mode == "full":
            k = min(5, len(usable))
        first_k = median(values[:k])
        last_k = median(values[-k:])
        pass_k = last_k <= first_k * RSS_MEDIAN_FACTOR + 1e-6

        first_time = float(usable[0]["wall_ms"])
        points = [((row["wall_ms"] - first_time) / 1000.0, float(row["mem_bytes"])) for row in usable]
        slope = theil_sen(points)
        span_seconds = points[-1][0] - points[0][0]
        projected = slope * span_seconds
        pass_slope = projected <= baseline * SLOPE_FRACTION + 1e-6

        added_for_power = len(jobs) if jobs else 0
        if added_for_power > 0:
            power_text = (
                f"tespit gücü=%10×RSS/{added_for_power} iş="
                f"{baseline * 0.10 / added_for_power:.0f} B/iş"
            )
        else:
            power_text = "tespit gücü=hesaplanamadı (iş yok)"

        verdict = "PASS" if (pass_3 and not streak_fail and pass_k and pass_slope) else "FAIL"
        detail = (
            f"ilk3={_fmt_bytes(baseline)}, son3={_fmt_bytes(last3)} "
            f"(oran {last3 / baseline if baseline else float('inf'):.3f}); "
            f"k={k}: ilk={_fmt_bytes(first_k)}, son={_fmt_bytes(last_k)}, "
            f"eğim={slope * 60:.0f} B/dk, izdüşüm={_fmt_bytes(projected)} (limit "
            f"{baseline * SLOPE_FRACTION:.0f} B); artış serisi={'ihlal' if streak_fail else 'ok'}; "
            f"{power_text}"
        )
        analysis.set(1, verdict, detail)

    # --- criterion 2: handles / FDs ---
    if not sufficient:
        analysis.set(2, "INVALID", "yetersiz boşaltma veya periyodik örnek / max_concurrent")
    else:
        baseline_handle = int(usable[0]["handle_count"])
        max_quiescent = max(int(row["handle_count"]) for row in usable)
        increase = max_quiescent - baseline_handle
        dense_peak = max(int(row["handle_count"]) for row in periodic)
        dense_limit = baseline_handle + DENSE_HANDLE_FACTOR * max_concurrent
        fail = increase > QUIESCENT_HANDLE_INCREASE or dense_peak > dense_limit
        verdict = "FAIL" if fail else "PASS"
        detail = (
            f"taban={baseline_handle}, boşaltma tepe={max_quiescent} (artış {increase} ≤ "
            f"{QUIESCENT_HANDLE_INCREASE}); yoğun tepe={dense_peak} ≤ {dense_limit} "
            f"(taban+{DENSE_HANDLE_FACTOR}×{max_concurrent})"
        )
        analysis.set(2, verdict, detail)

    # --- criterion 3: threads (raw is the criterion; filtered is diagnostic) ---
    if not sufficient:
        analysis.set(3, "INVALID", "yetersiz boşaltma veya periyodik örnek / max_concurrent")
    else:
        baseline_threads = int(usable[0]["threads_raw"])
        max_quiescent = max(int(row["threads_raw"]) for row in usable)
        dense_peak = max(int(row["threads_raw"]) for row in periodic)
        dense_filtered_peak = max(int(row["threads_filtered"]) for row in periodic)
        quiescent_limit = baseline_threads + QUIESCENT_THREAD_INCREASE
        dense_limit = baseline_threads + max_concurrent + DENSE_THREAD_EXTRA
        fail = max_quiescent > quiescent_limit or dense_peak > dense_limit
        verdict = "FAIL" if fail else "PASS"
        detail = (
            f"taban(ham)={baseline_threads}, boşaltma tepe(ham)={max_quiescent} ≤ "
            f"{quiescent_limit}; yoğun tepe(ham)={dense_peak} ≤ {dense_limit} "
            f"(taban+{max_concurrent}+{DENSE_THREAD_EXTRA}); yoğun tepe(süzülmüş, tanı)="
            f"{dense_filtered_peak}"
        )
        analysis.set(3, verdict, detail)

    # --- criterion 4: duplicate completion + lost jobs ---
    if not jobs:
        analysis.set(4, "INVALID", "jobs.csv boş")
    else:
        by_id: dict[int, list[dict[str, Any]]] = {}
        for row in jobs:
            by_id.setdefault(row["job_id"], []).append(row)
        duplicate_completions = 0
        for rows in by_id.values():
            completed_rows = sum(1 for row in rows if row["final_state"] == "completed")
            if completed_rows > 1:
                duplicate_completions += completed_rows - 1
            for row in rows:
                if row["completed_log_count"] > 1:
                    duplicate_completions += row["completed_log_count"] - 1
        completed = sum(1 for row in jobs if row["final_state"] == "completed")
        expected_failed = sum(
            1 for row in jobs if row["final_state"] == "failed" and row["behavior"] == "notfound"
        )
        cancelled = sum(1 for row in jobs if row["final_state"] == "cancelled")
        removed = sum(1 for row in jobs if row["final_state"] == "removed")
        added = len(jobs)
        lost = added - (completed + expected_failed + cancelled + removed)
        verdict = "PASS" if duplicate_completions == 0 and lost == 0 else "FAIL"
        detail = (
            f"eklenen={added}, completed={completed}, beklenen-failed={expected_failed}, "
            f"cancelled={cancelled}, harness-silinen={removed}, kayıp={lost}; "
            f"yinelenen tamamlanma={duplicate_completions}"
        )
        analysis.set(4, verdict, detail)

    # --- criterion 5: content integrity / expected outcomes ---
    if not jobs:
        analysis.set(5, "INVALID", "jobs.csv boş")
    else:
        completed_rows = [row for row in jobs if row["final_state"] == "completed"]
        hash_mismatches = sum(1 for row in completed_rows if row["hash_result"] != "ok")
        unexpected_failed = sum(
            1 for row in jobs if row["final_state"] == "failed" and row["behavior"] != "notfound"
        )
        expected_failed_completed = sum(
            1 for row in jobs if row["final_state"] == "completed" and row["behavior"] == "notfound"
        )
        verdict = (
            "PASS"
            if hash_mismatches == 0 and unexpected_failed == 0 and expected_failed_completed == 0
            else "FAIL"
        )
        detail = (
            f"tamamlanan={len(completed_rows)}, hash uyuşmazlığı={hash_mismatches}, "
            f"beklenmeyen failed={unexpected_failed}, beklenen-failed completed="
            f"{expected_failed_completed}"
        )
        analysis.set(5, verdict, detail)

    # --- criterion 6: SQLite integrity, WAL size, DB size growth ---
    all_quiescent = [row for row in samples if row.get("kind") in ("quiescent", "final")]
    missing_integrity = any(
        row.get("integrity", "") == "" for row in all_quiescent
    )
    integrity_failures = sum(1 for row in all_quiescent if row.get("integrity", "") == "fail")
    wal_peak = max(int(row["wal_bytes"]) for row in samples)
    if missing_integrity:
        analysis.set(6, "INVALID", "boşaltma/final satırında integrity_check sonucu yok")
    elif len(usable) < 3:
        analysis.set(6, "INVALID", f"yetersiz boşaltma noktası: {len(usable)} (<3)")
    else:
        db_first = median([float(row["db_bytes"]) for row in usable[:3]])
        db_last = median([float(row["db_bytes"]) for row in usable[-3:]])
        db_fail = db_last > db_first * DB_MEDIAN_FACTOR + 1e-6
        wal_fail = wal_peak > WAL_LIMIT_BYTES
        fail = integrity_failures > 0 or wal_fail or db_fail
        verdict = "FAIL" if fail else "PASS"
        detail = (
            f"integrity_check hata={integrity_failures}/{len(all_quiescent)}; "
            f"WAL tepe={_fmt_bytes(wal_peak)} (limit 64 MiB); DB ilk3={_fmt_bytes(db_first)}, "
            f"son3={_fmt_bytes(db_last)} (oran {db_last / db_first if db_first else float('inf'):.3f})"
        )
        analysis.set(6, verdict, detail)

    # --- criterion 7: steady completion rate ---
    if len(usable) < 1 or not jobs:
        analysis.set(7, "INVALID", "steady pencere veya iş verisi yok")
    else:
        start_ms = int(usable[0]["wall_ms"])
        end_ms = int(steady[-1]["wall_ms"])
        steady_span = end_ms - start_ms
        window_ms = min(3_600_000, steady_span / 4.0)
        if window_ms <= 0:
            analysis.set(7, "INVALID", "steady süresi sıfır")
        else:
            completed_rows = [
                row for row in jobs if row["final_state"] == "completed" and row["finished_wall_ms"] > 0
            ]
            if not completed_rows:
                analysis.set(7, "INVALID", "tamamlanma zaman damgası olan completed iş yok")
            else:
                first_start = start_ms
                first_end = start_ms + window_ms
                last_start = end_ms - window_ms
                last_end = end_ms
                first_count = sum(
                    1 for row in completed_rows if first_start <= row["finished_wall_ms"] < first_end
                )
                last_count = sum(
                    1 for row in completed_rows if last_start <= row["finished_wall_ms"] <= last_end
                )
                window_min = window_ms / 60_000.0
                first_rate = first_count / window_min
                last_rate = last_count / window_min
                pass_rate = last_rate >= RATE_FACTOR * first_rate - 1e-9
                verdict = "PASS" if pass_rate else "FAIL"
                detail = (
                    f"pencere={window_min:.2f} dk; ilk hız={first_rate:.2f} iş/dk, "
                    f"son hız={last_rate:.2f} iş/dk, eşik={RATE_FACTOR * first_rate:.2f}"
                )
                analysis.set(7, verdict, detail)

    # --- criterion 8: lock acquisition and clean chaos end ---
    final_rows = [row for row in samples if row.get("kind") == "final"]
    if not final_rows:
        analysis.set(8, "INVALID", "final satırı yok")
    else:
        lock_violations = 0
        max_lock_ms = 0
        for row in samples:
            lock_ms = row.get("lock_ms")
            if lock_ms is None:
                continue
            if row["incarnation"] > 1:
                max_lock_ms = max(max_lock_ms, lock_ms)
                if lock_ms > RESTART_LOCK_LIMIT_MS:
                    lock_violations += 1
        final = final_rows[-1]
        lock_free = final.get("lock_free")
        orphans = final.get("orphans")
        if lock_free is None or orphans is None:
            analysis.set(8, "INVALID", "final satırında kilit/orphan alanı yok")
        else:
            fail = (
                lock_violations > 0
                or lock_free != 1
                or final["running"] != 0
                or orphans != 0
            )
            verdict = "FAIL" if fail else "PASS"
            detail = (
                f"yeniden başlatma kilit tepe={max_lock_ms} ms (limit {RESTART_LOCK_LIMIT_MS}); "
                f"kilit ihlali={lock_violations}; final kilit serbest={lock_free}; "
                f"final running={final['running']}; yetim dosya={orphans}"
            )
            analysis.set(8, verdict, detail)

    # --- criterion 9: secret scan ---
    verdict, detail = _secret_verdict(analysis, secret_hits)
    analysis.set(9, verdict, detail)
    return analysis


def _secret_verdict(analysis: Analysis, secret_hits: int | None) -> tuple[str, str]:
    if secret_hits is None:
        return ("INVALID", "sır taraması verisi yok (--secret-hits verilmedi)")
    if secret_hits == 0:
        return ("PASS", "sır taraması: 0 eşleşme")
    return ("FAIL", f"sır taraması: {secret_hits} eşleşme")


CRITERIA_NAMES = {
    1: "RSS/özel bellek",
    2: "Handle/FD",
    3: "İş parçacığı",
    4: "Yinelenen tamamlanma / kayıp iş",
    5: "Bütünlük (SHA-256 / beklenen sonuç)",
    6: "SQLite integrity / WAL / DB boyutu",
    7: "Steady tamamlama hızı",
    8: "Kilit / kurtarma / yetim dosya",
    9: "Sır taraması",
}


def render_report(analysis: Analysis) -> str:
    lines = [
        "# Soak çözümleme raporu",
        "",
        f"- Mod: `{analysis.mode}`",
        f"- Örnek: {analysis.sample_count} satır; iş: {analysis.job_count} satır",
        f"- **Genel hüküm: {analysis.overall()}**",
    ]
    for note in analysis.notes:
        lines.append(f"- Not: {note}")
    if analysis.global_invalid:
        lines.append("- Geçersizlik nedenleri: " + "; ".join(analysis.global_invalid))
    problems = analysis.problem_lines()
    if problems:
        lines.append("- Sorunlu ölçütler: " + " | ".join(problems))
    lines += [
        "",
        "| # | Ölçüt | Hüküm | Ayrıntı |",
        "|---|---|---|---|",
    ]
    for number in range(1, 10):
        verdict, detail = analysis.verdicts.get(number, ("INVALID", "değerlendirilemedi"))
        safe_detail = detail.replace("|", "/").replace("\n", " ")
        lines.append(f"| {number} | {CRITERIA_NAMES[number]} | {verdict} | {safe_detail} |")
    lines.append("")
    return "\n".join(lines)


def run_analysis(
    samples_path: Path,
    jobs_path: Path,
    mode: str,
    secret_hits: int | None,
) -> Analysis:
    try:
        samples = _read_tolerant(samples_path, SAMPLE_NUMERIC_FIELDS, OPTIONAL_SAMPLE_NUMERIC_FIELDS)
    except (OSError, CsvError) as exc:
        analysis = Analysis()
        analysis.mode = mode
        _mark_global_invalid(analysis, f"samples.csv okunamadı: {exc}")
        analysis.set(9, *_secret_verdict(analysis, secret_hits))
        return analysis
    try:
        jobs = _read_tolerant(jobs_path, JOB_NUMERIC_FIELDS, [])
    except (OSError, CsvError) as exc:
        analysis = Analysis()
        analysis.mode = mode
        analysis.sample_count = len(samples)
        _mark_global_invalid(analysis, f"jobs.csv okunamadı: {exc}")
        analysis.set(9, *_secret_verdict(analysis, secret_hits))
        return analysis
    return analyze_data(samples, jobs, mode, secret_hits)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="S9g soak samples.csv + jobs.csv analyzer")
    parser.add_argument("--samples", required=True, help="samples.csv path")
    parser.add_argument("--jobs", required=True, help="jobs.csv path")
    parser.add_argument("--out", default=None, help="report.md path (default: next to samples.csv)")
    parser.add_argument("--mode", choices=["full", "trial"], default="full")
    parser.add_argument("--secret-hits", type=int, default=None)
    args = parser.parse_args(argv)

    samples_path = Path(args.samples)
    jobs_path = Path(args.jobs)
    out_path = Path(args.out) if args.out else samples_path.parent / "report.md"
    analysis = run_analysis(samples_path, jobs_path, args.mode, args.secret_hits)
    report = render_report(analysis)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(report, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
