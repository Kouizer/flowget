#!/usr/bin/env python3
"""Check context-budget byte limits for session-opening documents.

Usage:
    py scripts/check_context_budget.py [--root DIR]

Exit 0 when every budgeted file is within its limit, exit 1 otherwise.
Only the Python standard library is used.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

BUDGETS: dict[str, int] = {
    "AGENTS.md": 7168,
    "tasks/todo.md": 8192,
    "tasks/lessons.md": 8192,
    "tasks/RESUME.md": 3072,
    "tasks/measurements/INDEX.md": 8192,
}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="repository root (default: parent of scripts/)",
    )
    args = parser.parse_args()
    root: Path = args.root.resolve()

    failed = False
    for rel_path, limit in BUDGETS.items():
        path = root / rel_path
        if not path.is_file():
            print(f"FAIL {rel_path}: missing file (limit {limit} bytes)")
            failed = True
            continue
        size = path.stat().st_size
        if size > limit:
            print(
                f"FAIL {rel_path}: {size} bytes > limit {limit} bytes "
                f"(archive old content, then trim the index file)"
            )
            failed = True
        else:
            print(f"OK   {rel_path}: {size} bytes <= limit {limit} bytes")

    if failed:
        print("Context budget exceeded: archive details and keep the opening set small.")
        return 1
    print("Context budget OK.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
