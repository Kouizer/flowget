#!/usr/bin/env python3
"""Pools matched-pair CSVs and reports a median with a bootstrap CI.

Exploratory helper for S7e (tasks/measurements/M1.md): the S6e rounds left the hot-path and limiter
ratios "belirsiz" because each 30-pair round was too noisy on its own. Pooling the pairs of several
rounds does **not** replace the pre-registered criterion; it only produces a hypothesis that the new,
quiet-machine measurement must confirm.

CSV layouts handled:
  - S6e rows:  scenario,round,pair,order,side,wall_ms,cpu_ms
  - S7d/S7e:   scenario,round,pair,order,side,connections,split,wall_ms,cpu,cpu_unit,...

Modes:
  ratio      paired B/A ratios pooled across every (scenario, round, pair) key
  recovery   paired differences B - A - offset_ms (retry cost; default offset 500 ms)

The bootstrap seed is fixed, so the same inputs always produce the same interval.

    py scripts\\perf\\pool.py --inputs H1.csv,H8.csv,L1.csv,L8.csv --metric cpu
    py scripts\\perf\\pool.py --inputs S7E_RETRY.csv --mode recovery --offset-ms 500
"""

from __future__ import annotations

import argparse
import csv
import random
import statistics
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parents[1]
OUT_DIR = REPO_ROOT / "build" / "perf" / "out"
BOOTSTRAP_ITERATIONS = 10_000


def read_rows(path: Path, metric: str) -> dict[tuple[str, int, int], dict[str, float]]:
    """Returns {(scenario, round, pair): {"A": value, "B": value}} for every complete pair."""
    pairs: dict[tuple[str, int, int], dict[str, float]] = {}
    with path.open(newline="", encoding="utf-8-sig") as file:
        reader = csv.DictReader(file)
        fields = reader.fieldnames or []
        column = metric if metric in fields else f"{metric}_ms"
        if column not in fields:
            raise ValueError(f"{path.name}: no {metric!r} or {metric + '_ms'!r} column")
        for row in reader:
            key = (row["scenario"], int(row["round"]), int(row["pair"]))
            side = row["side"].strip().upper()
            if side not in ("A", "B"):
                continue
            pairs.setdefault(key, {})[side] = float(row[column])
    return pairs


def bootstrap_median_ci(values: list[float]) -> tuple[float, float]:
    rng = random.Random(0x5E7E)
    medians = []
    for _ in range(BOOTSTRAP_ITERATIONS):
        medians.append(statistics.median([values[rng.randrange(len(values))] for _ in values]))
    medians.sort()
    return medians[int(0.025 * len(medians))], medians[int(0.975 * len(medians)) - 1]


def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--inputs", required=True, help="comma-separated CSV names under build/perf/out")
    parser.add_argument("--metric", choices=("wall", "cpu"), default="wall")
    parser.add_argument("--mode", choices=("ratio", "recovery"), default="ratio")
    parser.add_argument("--offset-ms", type=float, default=500.0, help="subtracted in recovery mode")
    args = parser.parse_args()

    inputs = [part.strip() for part in args.inputs.split(",") if part.strip()]
    if not inputs:
        print("no inputs", file=sys.stderr)
        return 2

    values: list[float] = []
    per_file: list[tuple[str, int, float, float]] = []
    for name in inputs:
        path = OUT_DIR / name
        if not path.exists():
            print(f"missing {path}", file=sys.stderr)
            return 1
        pairs = read_rows(path, args.metric)
        complete = [(key, sides) for key, sides in sorted(pairs.items()) if "A" in sides and "B" in sides]
        file_values: list[float] = []
        for _key, sides in complete:
            a, b = sides["A"], sides["B"]
            if args.mode == "ratio":
                if a <= 0.0:
                    continue
                file_values.append(b / a)
            else:
                file_values.append((b - a) - args.offset_ms)
        values.extend(file_values)
        if file_values:
            per_file.append((name, len(file_values), statistics.median(file_values), statistics.fmean(file_values)))

    if not values:
        print("no complete pairs", file=sys.stderr)
        return 1

    median = statistics.median(values)
    low, high = bootstrap_median_ci(values)
    print(f"mode: {args.mode}, metric: {args.metric}, pairs: {len(values)}"
          + (f", offset: {args.offset_ms:g} ms" if args.mode == "recovery" else ""))
    for name, count, file_median, file_mean in per_file:
        print(f"  {name:<22} pairs={count:<4} median={file_median:9.4f} mean={file_mean:9.4f}")
    print(f"pooled median: {median:.4f}  95% CI [{low:.4f}, {high:.4f}]")
    if args.mode == "recovery":
        print(f"pooled difference: {median:.2f} ms  CI [{low:.2f}, {high:.2f}] ms")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
