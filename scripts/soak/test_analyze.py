"""Synthetic tests for scripts/soak/analyze.py (stdlib only).

Run with: py -m unittest scripts/soak/test_analyze.py
"""

import csv
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ANALYZE = HERE / "analyze.py"

SAMPLE_COLUMNS = [
    "wall_ms",
    "mono_ms",
    "period_ms",
    "phase",
    "kind",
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
    "integrity",
    "gap",
    "suspend",
    "lock_ms",
    "lock_free",
    "orphans",
]

JOB_COLUMNS = [
    "job_id",
    "behavior",
    "size_bytes",
    "final_state",
    "hash_result",
    "completed_log_count",
    "attempts",
    "finished_wall_ms",
]

BASE_WALL = 1_700_000_000_000
PERIOD_MS = 60_000
DURATION_MIN = 20


def sample_row(seq, minute, **overrides):
    kind = "periodic"
    if minute in (2, 4, 6, 8, 10, 12, 14, 16, 18):
        kind = "quiescent"
    if minute == DURATION_MIN:
        kind = "final"
    row = {
        "wall_ms": BASE_WALL + minute * PERIOD_MS,
        "mono_ms": minute * PERIOD_MS,
        "period_ms": PERIOD_MS,
        "phase": "steady",
        "kind": kind,
        "incarnation": 1,
        "seq": seq,
        "mem_bytes": 10_000_000,
        "working_set_bytes": 12_000_000,
        "rss_anon_bytes": 9_000_000,
        "handle_count": 50 + minute // 8,
        "threads_raw": 10,
        "threads_filtered": 8,
        "db_bytes": 200_000,
        "wal_bytes": 40_000,
        "queued": 0 if kind != "periodic" else 3,
        "running": 0 if kind != "periodic" else 2,
        "paused": 0,
        "completed_total": minute * 6,
        "failed_total": 0,
        "cancelled_total": 0,
        "tracked_jobs": 10,
        "max_concurrent": 4,
        "integrity": "ok" if kind in ("quiescent", "final") else "",
        "gap": 0,
        "suspend": 0,
        "lock_ms": 100 if seq == 0 else "",
        "lock_free": 1 if kind == "final" else "",
        "orphans": 0 if kind == "final" else "",
    }
    row.update(overrides)
    return row


def sample_rows():
    return [sample_row(i, minute) for i, minute in enumerate(range(0, DURATION_MIN + 1))]


def job_rows(count=120):
    rows = []
    for i in range(count):
        finished = BASE_WALL + int(i * (DURATION_MIN * 60_000) / count)
        rows.append(
            {
                "job_id": i + 1,
                "behavior": "ok",
                "size_bytes": 65_536,
                "final_state": "completed",
                "hash_result": "ok",
                "completed_log_count": 1,
                "attempts": 1,
                "finished_wall_ms": finished,
            }
        )
    return rows


def write_csv(path, columns, rows):
    with path.open("w", newline="", encoding="utf-8") as handle:
        writer = csv.DictWriter(handle, fieldnames=columns)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def run_analyzer(samples_path, jobs_path, mode="full", secret_hits=0):
    out_path = samples_path.parent / "report.md"
    args = [
        sys.executable,
        str(ANALYZE),
        "--samples",
        str(samples_path),
        "--jobs",
        str(jobs_path),
        "--out",
        str(out_path),
        "--mode",
        mode,
    ]
    if secret_hits is not None:
        args += ["--secret-hits", str(secret_hits)]
    completed = subprocess.run(args, capture_output=True, text=True, check=False)
    report = out_path.read_text(encoding="utf-8") if out_path.exists() else ""
    return completed, report


def criterion_status(report, number):
    prefix = f"| {number} |"
    for line in report.splitlines():
        if line.startswith(prefix):
            cells = [cell.strip() for cell in line.strip("|").split("|")]
            return cells[2]
    raise AssertionError(f"criterion {number} not found in report:\n{report}")


class AnalyzeTestCase(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self._tmp.name)
        self.samples = self.dir / "samples.csv"
        self.jobs = self.dir / "jobs.csv"

    def tearDown(self):
        self._tmp.cleanup()

    def analyze(self, samples=None, jobs=None, mode="full", secret_hits=0):
        write_csv(self.samples, SAMPLE_COLUMNS, sample_rows() if samples is None else samples)
        write_csv(self.jobs, JOB_COLUMNS, job_rows() if jobs is None else jobs)
        completed, report = run_analyzer(self.samples, self.jobs, mode, secret_hits)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        return report


class FlatRunTest(AnalyzeTestCase):
    def test_flat_run_passes_all_criteria(self):
        report = self.analyze()
        for number in range(1, 10):
            self.assertEqual(criterion_status(report, number), "PASS", report)
        self.assertIn("Genel hüküm: PASS", report)
        self.assertIn("tespit gücü", report.lower())

    def test_trial_mode_passes_with_scaled_window(self):
        report = self.analyze(mode="trial")
        self.assertIn("Genel hüküm: PASS", report)

    def test_truncated_last_sample_line_is_tolerated(self):
        write_csv(self.samples, SAMPLE_COLUMNS, sample_rows())
        with self.samples.open("a", encoding="utf-8") as handle:
            handle.write("1700000000001,1200001,60000,steady,perio")
        write_csv(self.jobs, JOB_COLUMNS, job_rows())
        completed, report = run_analyzer(self.samples, self.jobs)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertIn("Genel hüküm: PASS", report)

    def test_truncated_last_job_line_is_tolerated(self):
        write_csv(self.samples, SAMPLE_COLUMNS, sample_rows())
        write_csv(self.jobs, JOB_COLUMNS, job_rows())
        with self.jobs.open("a", encoding="utf-8") as handle:
            handle.write("999,ok,1024,compl")
        completed, report = run_analyzer(self.samples, self.jobs)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertIn("Genel hüküm: PASS", report)

    def test_secret_hit_fails_secret_scan(self):
        report = self.analyze(secret_hits=1)
        self.assertEqual(criterion_status(report, 9), "FAIL", report)
        self.assertIn("Genel hüküm: FAIL", report)


class LeakAndGrowthTest(AnalyzeTestCase):
    def test_rss_leak_fails(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] in ("quiescent", "final"):
                minute = (row["wall_ms"] - BASE_WALL) // PERIOD_MS
                row["mem_bytes"] = 10_000_000 + minute * 200_000
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 1), "FAIL", report)
        self.assertIn("Genel hüküm: FAIL", report)

    def test_slow_rss_drift_fails_theil_sen(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] in ("quiescent", "final"):
                minute = (row["wall_ms"] - BASE_WALL) // PERIOD_MS
                row["mem_bytes"] = 10_000_000 + minute * 120_000
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 1), "FAIL", report)
        self.assertIn("Genel hüküm: FAIL", report)

    def test_thread_growth_fails(self):
        rows = sample_rows()
        for row in rows:
            minute = (row["wall_ms"] - BASE_WALL) // PERIOD_MS
            if row["kind"] in ("quiescent", "final"):
                row["threads_raw"] = 10 + (minute // 4)
            elif row["kind"] == "periodic" and minute >= 8:
                row["threads_raw"] = 40
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 3), "FAIL", report)

    def test_handle_growth_fails(self):
        rows = sample_rows()
        for row in rows:
            minute = (row["wall_ms"] - BASE_WALL) // PERIOD_MS
            if row["kind"] in ("quiescent", "final"):
                row["handle_count"] = 50 + minute // 2
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 2), "FAIL", report)

    def test_dense_thread_peak_fails(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] == "periodic":
                row["threads_raw"] = 25
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 3), "FAIL", report)


class InvalidRunTest(AnalyzeTestCase):
    def test_sample_gap_is_invalid(self):
        rows = [row for row in sample_rows() if row["wall_ms"] < BASE_WALL + 8 * PERIOD_MS]
        rows += [row for row in sample_rows() if row["wall_ms"] >= BASE_WALL + 16 * PERIOD_MS]
        report = self.analyze(samples=rows)
        self.assertIn("Genel hüküm: INVALID", report)
        self.assertIn("INVALID", report)
        self.assertIn("örnek boşluğu toplamı", report)

    def test_kill_restart_gap_is_not_invalid(self):
        rows = sample_rows()
        jobs = job_rows()
        threshold = BASE_WALL + 10 * PERIOD_MS
        shift = 6 * PERIOD_MS
        for row in rows:
            if row["wall_ms"] >= threshold:
                row["wall_ms"] += shift
                row["mono_ms"] += shift
                row["incarnation"] = 2
        first_restarted = next(row for row in rows if row["incarnation"] == 2)
        first_restarted["lock_ms"] = 400
        for job in jobs:
            if job["finished_wall_ms"] >= threshold:
                job["finished_wall_ms"] += shift
        report = self.analyze(samples=rows, jobs=jobs)
        self.assertNotIn("Genel hüküm: INVALID", report)
        self.assertIn("Genel hüküm: PASS", report)

    def test_wall_monotonic_divergence_is_invalid(self):
        rows = sample_rows()
        for row in rows:
            if row["wall_ms"] >= BASE_WALL + 10 * PERIOD_MS:
                row["mono_ms"] = row["mono_ms"] - 600_000
        report = self.analyze(samples=rows)
        self.assertIn("Genel hüküm: INVALID", report)

    def test_suspend_flag_is_invalid(self):
        rows = sample_rows()
        rows[10]["suspend"] = 1
        report = self.analyze(samples=rows)
        self.assertIn("Genel hüküm: INVALID", report)

    def test_too_few_quiescent_points_is_invalid(self):
        rows = [row for row in sample_rows() if row["wall_ms"] <= BASE_WALL + 4 * PERIOD_MS]
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 1), "INVALID", report)
        self.assertIn("Genel hüküm: INVALID", report)


class JobOutcomeTest(AnalyzeTestCase):
    def test_duplicate_completion_fails(self):
        jobs = job_rows()
        jobs[3]["completed_log_count"] = 2
        report = self.analyze(jobs=jobs)
        self.assertEqual(criterion_status(report, 4), "FAIL", report)
        self.assertIn("Genel hüküm: FAIL", report)

    def test_lost_job_fails_accounting(self):
        jobs = job_rows()
        jobs[5]["final_state"] = "running"
        report = self.analyze(jobs=jobs)
        self.assertEqual(criterion_status(report, 4), "FAIL", report)

    def test_hash_mismatch_fails(self):
        jobs = job_rows()
        jobs[7]["hash_result"] = "mismatch"
        report = self.analyze(jobs=jobs)
        self.assertEqual(criterion_status(report, 5), "FAIL", report)
        self.assertIn("Genel hüküm: FAIL", report)

    def test_unexpected_failure_fails(self):
        jobs = job_rows()
        jobs[2]["final_state"] = "failed"
        jobs[2]["hash_result"] = "skipped"
        report = self.analyze(jobs=jobs)
        self.assertEqual(criterion_status(report, 5), "FAIL", report)

    def test_expected_notfound_is_allowed(self):
        jobs = job_rows()
        jobs[4]["behavior"] = "notfound"
        jobs[4]["final_state"] = "failed"
        jobs[4]["hash_result"] = "skipped"
        report = self.analyze(jobs=jobs)
        self.assertEqual(criterion_status(report, 4), "PASS", report)
        self.assertEqual(criterion_status(report, 5), "PASS", report)

    def test_expected_notfound_completed_fails(self):
        jobs = job_rows()
        jobs[4]["behavior"] = "notfound"
        report = self.analyze(jobs=jobs)
        self.assertEqual(criterion_status(report, 5), "FAIL", report)


class StorageAndRateTest(AnalyzeTestCase):
    def test_wal_over_limit_fails(self):
        rows = sample_rows()
        rows[5]["wal_bytes"] = 65 * 1024 * 1024
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 6), "FAIL", report)

    def test_db_growth_fails(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] in ("quiescent", "final"):
                minute = (row["wall_ms"] - BASE_WALL) // PERIOD_MS
                row["db_bytes"] = 200_000 + minute * 30_000
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 6), "FAIL", report)

    def test_integrity_failure_fails(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] == "quiescent" and row["wall_ms"] == BASE_WALL + 10 * PERIOD_MS:
                row["integrity"] = "fail"
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 6), "FAIL", report)

    def test_completion_rate_drop_fails(self):
        jobs = [job for job in job_rows() if job["finished_wall_ms"] < BASE_WALL + 10 * PERIOD_MS]
        report = self.analyze(jobs=jobs)
        self.assertEqual(criterion_status(report, 7), "FAIL", report)


class LockAndRecoveryTest(AnalyzeTestCase):
    def test_slow_restart_lock_fails(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] == "final":
                row["incarnation"] = 2
                row["lock_ms"] = 2500
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 8), "FAIL", report)

    def test_restart_lock_within_limit_passes(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] == "final":
                row["incarnation"] = 2
                row["lock_ms"] = 400
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 8), "PASS", report)

    def test_running_row_at_chaos_end_fails(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] == "final":
                row["phase"] = "chaos"
                row["running"] = 1
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 8), "FAIL", report)

    def test_orphan_sidecar_at_end_fails(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] == "final":
                row["orphans"] = 2
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 8), "FAIL", report)

    def test_lock_not_released_fails(self):
        rows = sample_rows()
        for row in rows:
            if row["kind"] == "final":
                row["lock_free"] = 0
        report = self.analyze(samples=rows)
        self.assertEqual(criterion_status(report, 8), "FAIL", report)


if __name__ == "__main__":
    unittest.main()
