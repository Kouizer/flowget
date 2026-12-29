"""Tests for scripts/soak/supervisor.py (stdlib only).

Run with: py -m unittest scripts/soak/test_supervisor.py
Optional binary paths come from FLOWGET_SOAK_PATH / FLOWGET_SOAK_SERVER_PATH.
"""

from __future__ import annotations

import json
import os
import random
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent.parent
SUPERVISOR = HERE / "supervisor.py"
sys.path.insert(0, str(HERE))

import supervisor  # noqa: E402

SECRET = "S3CR3T-xyz"


def find_binary(env_name: str, name: str) -> Path | None:
    env_value = os.environ.get(env_name)
    if env_value and Path(env_value).is_file():
        return Path(env_value)
    roots = ["windows-x64", "linux-x64"]
    suffixes = [".exe", ""] if os.name == "nt" else [""]
    for root in roots:
        for suffix in suffixes:
            candidate = REPO_ROOT / "build" / root / "tests" / (name + suffix)
            if candidate.is_file():
                return candidate
    return None


class PhasePlanTest(unittest.TestCase):
    def test_plan_in_hours_and_minutes(self):
        self.assertEqual(
            supervisor.parse_phase_plan("steady:6,chaos:2", "hours"),
            [("steady", 21600.0), ("chaos", 7200.0)],
        )
        self.assertEqual(
            supervisor.parse_phase_plan("steady:15,chaos:10", "min"),
            [("steady", 900.0), ("chaos", 600.0)],
        )

    def test_invalid_plans_rejected(self):
        for text, unit in [
            ("", "hours"),
            ("steady:1,steady:2", "hours"),
            ("other:1", "hours"),
            ("steady:0", "hours"),
            ("steady:-1", "hours"),
            ("steady", "hours"),
            ("steady:abc", "hours"),
        ]:
            with self.assertRaises(supervisor.SupervisorError):
                supervisor.parse_phase_plan(text, unit)

    def test_kill_delay_stays_in_range_and_leaves_restart_time(self):
        rng = random.Random(1)
        for _ in range(200):
            delay = supervisor.pick_kill_delay(rng, 180.0, 300.0, 300.0)
            self.assertIsNotNone(delay)
            assert delay is not None
            self.assertGreaterEqual(delay, 180.0)
            self.assertLessEqual(delay, 300.0 - supervisor.MIN_RESTART_SECONDS)
        self.assertIsNone(supervisor.pick_kill_delay(rng, 180.0, 300.0, 200.0))
        delay = supervisor.pick_kill_delay(rng, 1200.0, 3600.0, 7200.0)
        assert delay is not None
        self.assertGreaterEqual(delay, 1200.0)
        self.assertLessEqual(delay, 3600.0)


class DiagnosabilityTest(unittest.TestCase):
    def test_synthetic_gap_reason_appears_in_report_and_summary(self):
        from test_analyze import JOB_COLUMNS, SAMPLE_COLUMNS, job_rows, sample_rows, write_csv

        with tempfile.TemporaryDirectory(prefix="flowget_supervisor_gap_") as temp:
            out = Path(temp)
            samples = out / "samples.csv"
            jobs = out / "jobs.csv"
            base = 1_700_000_000_000
            period_ms = 60_000
            rows = [row for row in sample_rows() if row["wall_ms"] < base + 8 * period_ms]
            rows += [row for row in sample_rows() if row["wall_ms"] >= base + 16 * period_ms]
            write_csv(samples, SAMPLE_COLUMNS, rows)
            write_csv(jobs, JOB_COLUMNS, job_rows())

            result = supervisor.run_analyzer(samples, jobs, out / "report.md", "full", 0)
            self.assertEqual(result["overall"], "INVALID")
            report = (out / "report.md").read_text(encoding="utf-8")
            self.assertIn("Sorunlu ölçütler:", report)
            self.assertIn("1,2,3,4,5,6,7,8=INVALID", report)
            self.assertIn("örnek boşluğu toplamı", report)

            summary = supervisor.format_summary("INVALID", result, 0, 0, out, None)
            self.assertIn("reasons=", summary)
            self.assertIn("1,2,3,4,5,6,7,8=INVALID", summary)
            self.assertIn("örnek boşluğu toplamı", summary)

            error_summary = supervisor.format_summary(
                "INVALID", result, 0, 3, out, "restart lock missing"
            )
            self.assertIn("restart lock missing", error_summary)


class SupervisorDryRunTest(unittest.TestCase):
    def test_jobs_dry_run_writes_manifest_report_and_cleans_up(self):
        harness = find_binary("FLOWGET_SOAK_PATH", "flowget_soak")
        server = find_binary("FLOWGET_SOAK_SERVER_PATH", "flowget_soak_server")
        if harness is None or server is None:
            self.skipTest("flowget_soak/flowget_soak_server binaries not built")

        with tempfile.TemporaryDirectory(prefix="flowget_supervisor_") as temp:
            out = Path(temp) / "dry"
            command = [
                sys.executable,
                str(SUPERVISOR),
                "--out",
                str(out),
                "--jobs",
                "30",
                "--seed",
                "5",
                "--mode",
                "trial",
                "--sample-sec",
                "0.2",
                "--max-concurrent",
                "2",
                "--size-min-kib",
                "4",
                "--size-max-kib",
                "64",
                "--harness",
                str(harness),
                "--server-bin",
                str(server),
                "--timeout-sec",
                "120",
            ]
            completed = subprocess.run(
                command,
                capture_output=True,
                text=True,
                timeout=180,
                check=False,
            )
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            self.assertTrue((out / "run.json").is_file())
            self.assertTrue((out / "report.md").is_file())
            self.assertTrue((out / "final.json").is_file())
            self.assertTrue((out / "samples.csv").is_file())
            self.assertTrue((out / "jobs.csv").is_file())
            self.assertTrue((out / "server" / "server_samples.csv").is_file())

            manifest = json.loads((out / "run.json").read_text(encoding="utf-8"))
            self.assertEqual(manifest["status"], "ok")
            self.assertEqual(manifest["seed"], 5)
            self.assertEqual(manifest["jobs"], 30)
            self.assertIsNone(manifest["jobs_per_min"])
            self.assertEqual(manifest["kills"], [])
            self.assertEqual(manifest["restart_locks"], [])
            self.assertEqual(manifest["secret_scan"]["hits"], 0)
            self.assertIsNone(manifest["secret_scan"]["db_error"])
            self.assertEqual(manifest["secret_scan"]["locations"], [])
            self.assertEqual(manifest["analyzer"]["exit_code"], 0)
            self.assertIsNotNone(manifest["analyzer"]["overall"])
            self.assertIn("git", manifest)
            self.assertIn("machine", manifest)
            self.assertIsNotNone(manifest["server_exit_code"])

            job_rows = (out / "jobs.csv").read_text(encoding="utf-8").strip().splitlines()
            self.assertEqual(len(job_rows), 31)  # header + 30 jobs
            final = json.loads((out / "final.json").read_text(encoding="utf-8"))
            self.assertEqual(final["phase"], "steady")
            self.assertEqual(final["lock_free"], True)
            self.assertEqual(final["orphans"], 0)
            self.assertEqual(final["integrity"], "ok")

            for log in sorted(out.rglob("*")):
                if not log.is_file():
                    continue
                if log.name.lower().endswith((".db", "-wal", "-shm", ".lock")):
                    continue
                self.assertNotIn(
                    SECRET.encode(),
                    log.read_bytes(),
                    f"secret leaked into {log}",
                )

    def test_short_chaos_kills_restarts_and_measures_lock(self):
        harness = find_binary("FLOWGET_SOAK_PATH", "flowget_soak")
        server = find_binary("FLOWGET_SOAK_SERVER_PATH", "flowget_soak_server")
        if harness is None or server is None:
            self.skipTest("flowget_soak/flowget_soak_server binaries not built")

        with tempfile.TemporaryDirectory(prefix="flowget_supervisor_chaos_") as temp:
            out = Path(temp) / "chaos"
            command = [
                sys.executable,
                str(SUPERVISOR),
                "--out",
                str(out),
                "--phase-plan",
                "steady:0.02,chaos:0.06",
                "--plan-unit",
                "min",
                "--seed",
                "9",
                "--mode",
                "trial",
                "--sample-sec",
                "0.1",
                "--max-concurrent",
                "2",
                "--jobs-per-min",
                "600",
                "--size-min-kib",
                "4",
                "--size-max-kib",
                "64",
                "--kill-min-sec",
                "0.4",
                "--kill-max-sec",
                "0.6",
                "--min-restart-sec",
                "0.2",
                "--harness",
                str(harness),
                "--server-bin",
                str(server),
            ]
            completed = subprocess.run(
                command,
                capture_output=True,
                text=True,
                timeout=180,
                check=False,
            )
            self.assertIn(completed.returncode, (0, 1), completed.stdout + completed.stderr)
            manifest = json.loads((out / "run.json").read_text(encoding="utf-8"))
            # A short dry run may be INVALID by timing (e.g. lock > 2000 ms); assert mechanics.
            self.assertIn(manifest["status"], ("ok", "INVALID"))
            if manifest["status"] == "INVALID":
                self.assertTrue(
                    (manifest["error"] or "").startswith("restart lock acquisition exceeded"),
                    manifest["error"],
                )
            self.assertEqual(manifest["jobs_per_min"], 600.0)
            kills = manifest["kills"]
            self.assertGreaterEqual(len(kills), 1)
            self.assertEqual(len(manifest["restart_locks"]), len(kills))
            incarnations = {item["incarnation"]: item for item in manifest["incarnations"]}
            self.assertEqual(
                [item["incarnation"] for item in manifest["incarnations"]],
                list(range(1, len(manifest["incarnations"]) + 1)),
            )
            killed_incarnations = []
            for kill, restart in zip(kills, manifest["restart_locks"]):
                self.assertEqual(kill["restarted_incarnation"], kill["killed_incarnation"] + 1)
                self.assertEqual(restart["incarnation"], kill["restarted_incarnation"])
                self.assertIsInstance(restart["lock_ms"], int)
                self.assertGreaterEqual(restart["lock_ms"], 0)
                self.assertEqual(restart["limit_ms"], 2000)
                self.assertEqual(kill["lock_ms"], restart["lock_ms"])
                killed_incarnations.append(kill["killed_incarnation"])
            for number in killed_incarnations:
                self.assertIn(number, incarnations)
                self.assertTrue(incarnations[number]["killed"])
                self.assertIn(incarnations[number]["exit_code"], (1, -9))
            final_incarnation = manifest["incarnations"][-1]
            self.assertFalse(final_incarnation["killed"])
            self.assertEqual(final_incarnation["exit_code"], 0)
            self.assertEqual(manifest["secret_scan"]["hits"], 0)
            self.assertEqual(manifest["analyzer"]["exit_code"], 0)
            final = json.loads((out / "final.json").read_text(encoding="utf-8"))
            self.assertEqual(final["phase"], "chaos")
            self.assertEqual(final["lock_free"], True)
            self.assertEqual(final["orphans"], 0)
            self.assertIsNotNone(manifest["server_exit_code"])


if __name__ == "__main__":
    unittest.main()
