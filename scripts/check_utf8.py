#!/usr/bin/env python3
"""Fail when a tracked text file is not valid UTF-8 (S8a, tasks/lessons.md 2026-12-03).

Why: one CP1254-encoded Turkish line slipped into the tree during S6d and only an editor made it
visible. A UTF-8 BOM is allowed (it is valid UTF-8 and some files already carry it); the policy can
be tightened later without fighting the current tree.

Usage:
  py scripts/check_utf8.py                 # every git-tracked text file, filtered by extension
  py scripts/check_utf8.py a.md b.cpp      # explicit files (pre-commit passes the staged set)
  py scripts/check_utf8.py --selftest      # exercise the four documented cases

Exit codes: 0 = clean, 1 = invalid UTF-8, 2 = cannot scan (git/IO error).
"""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

TEXT_SUFFIXES = frozenset(
    {
        ".c",
        ".cc",
        ".cmake",
        ".cpp",
        ".cxx",
        ".h",
        ".hpp",
        ".in",
        ".json",
        ".md",
        ".ps1",
        ".py",
        ".toml",
        ".txt",
        ".yaml",
        ".yml",
    }
)

# Tracked text files without a useful suffix. Kept explicit so a stray binary in the repository
# root is not decoded by accident.
TEXT_NAMES = frozenset(
    {
        ".clang-format",
        ".clang-tidy",
        ".editorconfig",
        ".gitattributes",
        ".gitignore",
        "license",
        "readme",
    }
)


def looks_like_text(path: Path) -> bool:
    return path.name.lower() in TEXT_NAMES or path.suffix.lower() in TEXT_SUFFIXES


def violation(path: Path) -> str | None:
    """Return a user-facing message when `path` is not valid UTF-8, else None."""
    try:
        data = path.read_bytes()
    except OSError as error:
        return f"{path}: cannot read: {error}"

    try:
        data.decode("utf-8")
    except UnicodeDecodeError as error:
        line = data.count(b"\n", 0, error.start) + 1
        byte = data[error.start]
        return f"{path}:{line}: invalid UTF-8 byte 0x{byte:02x}"
    return None


def tracked_files(root: Path) -> list[Path]:
    result = subprocess.run(
        ["git", "-C", str(root), "ls-files", "-z"],
        capture_output=True,
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(result.stderr.decode("utf-8", "replace").strip() or "git ls-files failed")
    names = result.stdout.decode("utf-8", "surrogateescape").split("\0")
    return [root / name for name in names if name]


def selftest() -> int:
    """The four cases from the S8a task: valid, CP1254, empty, binary."""
    with tempfile.TemporaryDirectory() as directory:
        base = Path(directory)
        valid = base / "valid.md"
        valid.write_bytes("Merhaba dünya — Türkçe\n".encode("utf-8"))

        cp1254 = base / "cp1254.md"
        # "ı" is 0xFD in Windows-1254 and is not a valid UTF-8 continuation byte by itself.
        cp1254.write_bytes("first line\nTürkçe ı\n".encode("cp1254"))

        empty = base / "empty.txt"
        empty.write_bytes(b"")

        binary = base / "image.png"
        binary.write_bytes(b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\xff\xfe")

        assert violation(valid) is None, violation(valid)
        problem = violation(cp1254)
        assert problem is not None and ":2:" in problem and str(cp1254) in problem, problem
        assert violation(empty) is None
        assert not looks_like_text(binary)

    print("selftest ok: valid/empty accepted, CP1254 rejected with file+line, binary skipped")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("files", nargs="*", help="explicit files; default: all git-tracked text files")
    args = parser.parse_args(argv)

    if args.selftest:
        return selftest()

    root: Path = args.root
    if args.files:
        # pre-commit already filtered to text files, so every explicit path is checked.
        candidates = [Path(name) if Path(name).is_absolute() else root / name for name in args.files]
    else:
        try:
            candidates = [path for path in tracked_files(root) if looks_like_text(path)]
        except RuntimeError as error:
            print(f"error: {error}", file=sys.stderr)
            return 2

    problems = [message for path in candidates if (message := violation(path)) is not None]
    for message in problems:
        print(f"error: {message}", file=sys.stderr)
    if problems:
        return 1

    print(f"ok: {len(candidates)} text file(s) are valid UTF-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
