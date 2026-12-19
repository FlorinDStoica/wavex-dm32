#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sync feature/ism433 and feature/radiosonde from feature/all.

Copies each feature's dedicated directories/files directly from --source
(default: feature/all) and selectively applies only the matching hunks from
shared files (src/rf.c, src/rf.h, sim/sim_hw.c, tests/rf_test.c) based on the
target branch's existing function boundaries.

Usage:
    python3 tools/sync_branches.py [--dry-run] [--since <ref>]
    python3 tools/sync_branches.py --target feature/ism433 --dry-run
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

BRANCH_CONFIG = {
    "feature/ism433": {
        "own_paths": [
            "src/ism",
            "tests/ism433_test.c",
        ],
        "shared_files": [
            "src/rf.h",
            "src/rf.c",
            "sim/sim_hw.c",
            "tests/rf_test.c",
        ],
        "include_keywords": [
            "rf_ism",
            "ism_saved",
            "ism433",
            "fd_delay_fast",
            "bits_out_fast",
            "fd_rd_fast",
            "board_ticks",
        ],
        "exclude_keywords": [
            "rf_nb_",
            "nb_saved",
            "sonde",
        ],
    },
    "feature/radiosonde": {
        "own_paths": [
            "src/sonde",
            "tests/sonde_test.c",
        ],
        "shared_files": [
            "src/rf.h",
            "src/rf.c",
            "sim/sim_hw.c",
        ],
        "include_keywords": [
            "rf_nb_",
            "nb_saved",
            "sonde",
        ],
        "exclude_keywords": [
            "rf_ism",
            "ism_saved",
            "ism433",
            "fd_delay_fast",
            "bits_out_fast",
            "fd_rd_fast",
        ],
    },
}

HUNK_RE = re.compile(r"^@@ -\d+(?:,\d+)? \+\d+(?:,\d+)? @@")


def run(cmd, check=True, capture=True):
    res = subprocess.run(
        cmd,
        check=check,
        text=True,
        capture_output=capture,
    )
    return res.stdout if capture else ""


def split_diff_hunks(diff_text):
    """Return (header_lines, list_of_hunk_line_lists) for a single-file unified diff."""
    lines = diff_text.splitlines(keepends=True)
    header = []
    hunks = []
    cur = None
    for line in lines:
        if HUNK_RE.match(line):
            if cur is not None:
                hunks.append(cur)
            cur = [line]
        elif cur is None:
            header.append(line)
        else:
            cur.append(line)
    if cur is not None:
        hunks.append(cur)
    return header, hunks


def hunk_matches_branch(hunk_lines, cfg):
    """Return True if a unified diff hunk belongs to this feature branch."""
    text = "".join(hunk_lines)
    inc = any(k in text for k in cfg["include_keywords"])
    exc = any(k in text for k in cfg["exclude_keywords"])
    return inc and not exc


def filter_shared_patch(source, since, target, cfg):
    """Build a filtered unified diff patch for shared files from since..source."""
    patch_parts = []
    for path in cfg["shared_files"]:
        diff = run(["git", "diff", "-U3", since, source, "--", path])
        if not diff.strip():
            continue
        header, hunks = split_diff_hunks(diff)
        kept = [h for h in hunks if hunk_matches_branch(h, cfg)]
        if kept:
            patch_parts.append("".join(header))
            for h in kept:
                patch_parts.append("".join(h))
    return "".join(patch_parts)


def get_git_identity(source):
    """Return extra -c args for git commit if user.name/email are unset."""
    name = run(["git", "config", "--get", "user.name"], check=False).strip()
    email = run(["git", "config", "--get", "user.email"], check=False).strip()
    if name and email:
        return []
    if not name:
        name = run(["git", "log", "-1", "--format=%an", source], check=False).strip()
    if not email:
        email = run(["git", "log", "-1", "--format=%ae", source], check=False).strip()
    if not name or not email:
        print("Error: git user.name/user.email not configured. Set them with git config.", file=sys.stderr)
        sys.exit(1)
    return ["-c", f"user.name={name}", "-c", f"user.email={email}"]


def main():
    ap = argparse.ArgumentParser(description="Locally sync feature/ism433 and feature/radiosonde from feature/all.")
    ap.add_argument("--source", default="feature/all", help="Source integration branch (default: feature/all)")
    ap.add_argument("--since", default=None, help="Base commit/ref for shared-file diff (default: <source>~1)")
    ap.add_argument("--target", action="append", choices=list(BRANCH_CONFIG.keys()),
                    help="Target branch(es) to update (default: both)")
    ap.add_argument("--message", default=None, help="Commit message for synced branches")
    ap.add_argument("--dry-run", action="store_true", help="Show planned changes without modifying branches")
    args = ap.parse_args()

    since = args.since or f"{args.source}~1"
    targets = args.target or list(BRANCH_CONFIG.keys())

    # Require clean working tree
    status = run(["git", "status", "--porcelain"])
    if status.strip():
        print("Error: working tree is not clean. Commit or stash changes first.", file=sys.stderr)
        sys.exit(1)

    git_id = [] if args.dry_run else get_git_identity(args.source)
    orig_branch = run(["git", "rev-parse", "--abbrev-ref", "HEAD"]).strip()
    source_sha = run(["git", "rev-parse", "--short", args.source]).strip()
    msg = args.message or f"Sync from {args.source} ({source_sha})"

    print(f"Source: {args.source} ({source_sha})")
    print(f"Shared-file diff base: {since}")
    print(f"Targets: {', '.join(targets)}\n")

    try:
        for target in targets:
            cfg = BRANCH_CONFIG[target]
            print(f"=== {target} ===")
            patch = filter_shared_patch(args.source, since, target, cfg)

            if args.dry_run:
                print("Own paths to sync from source:", ", ".join(cfg["own_paths"]))
                if patch:
                    print("Shared patch hunks:")
                    for line in patch.splitlines():
                        if line.startswith(("diff --git", "@@")):
                            print(" ", line)
                else:
                    print("Shared patch hunks: (none)")
                print()
                continue

            run(["git", "checkout", target])

            # 1. Copy feature-owned paths that exist on source
            existing_own = []
            for p in cfg["own_paths"]:
                chk = subprocess.run(["git", "cat-file", "-e", f"{args.source}:{p}"], capture_output=True)
                if chk.returncode == 0:
                    existing_own.append(p)
            if existing_own:
                run(["git", "checkout", args.source, "--"] + existing_own)

            # 2. Apply filtered shared-file patch if non-empty
            if patch:
                with tempfile.NamedTemporaryFile("w", suffix=".patch", delete=False, encoding="utf-8") as tf:
                    tf.write(patch)
                    patch_path = Path(tf.name)
                try:
                    # Check if already applied in reverse; skip if so
                    rev_chk = subprocess.run(["git", "apply", "--check", "--reverse", str(patch_path)],
                                             capture_output=True, text=True)
                    if rev_chk.returncode == 0:
                        print("Shared patch already applied.")
                    else:
                        fwd_chk = subprocess.run(["git", "apply", "--check", str(patch_path)],
                                                 capture_output=True, text=True)
                        if fwd_chk.returncode != 0:
                            print(f"Error: shared patch does not apply cleanly on {target}:\n{fwd_chk.stderr}",
                                  file=sys.stderr)
                            run(["git", "reset", "--hard", "HEAD"], check=False)
                            sys.exit(1)
                        run(["git", "apply", "--index", str(patch_path)])
                        print("Applied shared patch hunks.")
                finally:
                    patch_path.unlink(missing_ok=True)

            # 3. Commit if there are staged changes
            staged = run(["git", "diff", "--cached", "--name-only"]).strip()
            if not staged:
                print("Already up to date (nothing to commit).\n")
                continue

            print("Committed files:")
            for f in staged.splitlines():
                print(f"  {f}")
            run(["git"] + git_id + ["commit", "-m", msg])
            print()
    except Exception:
        cur = run(["git", "rev-parse", "--abbrev-ref", "HEAD"], check=False).strip()
        if cur and cur != orig_branch:
            run(["git", "reset", "--hard", "HEAD"], check=False)
        raise
    finally:
        cur = run(["git", "rev-parse", "--abbrev-ref", "HEAD"], check=False).strip()
        if cur and cur != orig_branch:
            run(["git", "checkout", orig_branch], check=False)


if __name__ == "__main__":
    main()
