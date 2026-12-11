#!/usr/bin/env python3
"""Decide the source id the Android build reports, so it can join official Vanguard games.

Generals Vanguard peers refuse each other when their source ids differ. The id hashes the
text of every file the simulation is built from, so any edit to those files - even a comment,
even an Android-only #ifdef - changes it. This port has to touch a few of them (memory
allocation on Bionic, Android build switches), none of which changes what the simulation
computes on a desktop peer.

This script lets the Android build report the source id of the upstream release it is
based on, and only when both of these hold:

1. The upstream commit in android/upstream.txt still hashes to the recorded tree id, so
   the file describes the commit it names.
2. The Android port's own edits to hashed files are exactly the set somebody reviewed
   (reviewed_delta). A new edit to any simulation file stops the pin until it is reviewed
   and accepted with --accept.

Usage:
  simid-pin.py              print the CMake arguments for the pin (exit 1 if refused)
  simid-pin.py --check      verify only, print a report
  simid-pin.py --accept     record the current delta as reviewed
  simid-pin.py --show-delta print the edits the delta covers, for review
"""

import argparse
import hashlib
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
CONFIG = os.path.join(ROOT, "android", "upstream.txt")
WATCHER = os.path.join(ROOT, "resources", "gitinfo", "simsourcedigest_watcher.cmake")
LISTS = (
    "SIMDIGEST_PATHS_CODE_SHARED", "SIMDIGEST_PATHS_CODE_ZH", "SIMDIGEST_PATHS_CODE_G",
    "SIMDIGEST_PATHS_BUILD", "SIMDIGEST_PATHS_REGION_SHARED", "SIMDIGEST_PATHS_REGION_ZH",
    "SIMDIGEST_PATHS_REGION_G",
)


def git(*args, cwd=ROOT, check=True):
    return subprocess.run(["git", *args], cwd=cwd, check=check, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout


def read_config():
    values, lines = {}, []
    with open(CONFIG, encoding="utf-8") as f:
        for line in f:
            lines.append(line)
            text = line.strip()
            if text and not text.startswith("#"):
                key, _, value = text.partition(" ")
                values[key] = value.strip()
    return values, lines


def write_config(lines, updates):
    out = []
    for line in lines:
        key = line.strip().partition(" ")[0]
        if not line.lstrip().startswith("#") and key in updates:
            line = f"{key} {updates[key]}\n"
        out.append(line)
    with open(CONFIG, "w", encoding="utf-8") as f:
        f.writelines(out)


def hashed_paths():
    text = open(WATCHER, encoding="utf-8").read()
    paths = []
    for name in LISTS:
        m = re.search(r"set\(" + name + r"\s*\n(.*?)\n\)", text, re.S)
        if not m:
            sys.exit(f"simid-pin: {name} not found in {WATCHER}")
        paths += [p.strip() for p in m.group(1).splitlines()
                  if p.strip() and not p.strip().startswith("#")]
    return paths


def delta(upstream):
    """The port's edits to hashed files, without line numbers, so upstream moving code
    around the edits leaves the value alone."""
    diff = git("diff", "-U0", "--no-color", "--no-ext-diff", upstream, "--", *hashed_paths())
    kept = [l for l in diff.splitlines()
            if l.startswith("diff --git") or (l[:1] in "+-" and not l.startswith(("+++", "---")))]
    return hashlib.sha256("\n".join(kept).encode()).hexdigest(), diff


def tree_digest(commit):
    with tempfile.TemporaryDirectory() as tmp:
        work = os.path.join(tmp, "tree")
        git("worktree", "add", "--detach", "-f", work, commit)
        try:
            out = subprocess.run(
                ["cmake", "-DSIMDIGEST_BUILD_TIME=TRUE", f"-DSIMDIGEST_WORKING_DIR={work}",
                 f"-DGIT_EXECUTABLE={git_path()}",
                 f"-DSIMDIGEST_PRE_CONFIGURE_FILE={work}/resources/gitinfo/simsourcedigest.cpp.in",
                 f"-DSIMDIGEST_POST_CONFIGURE_FILE={tmp}/simsourcedigest.cpp",
                 "-P", f"{work}/resources/gitinfo/simsourcedigest_watcher.cmake"],
                cwd=work, check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT).stdout
        finally:
            git("worktree", "remove", "--force", work, check=False)
    m = re.search(r"SimID source digest: ZH=0x([0-9A-F]{8}) G=0x([0-9A-F]{8})", out)
    if not m:
        sys.exit("simid-pin: could not read the upstream tree digest:\n" + out)
    return m.group(1), m.group(2)


def git_path():
    from shutil import which
    return which("git") or "git"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--accept", action="store_true")
    ap.add_argument("--show-delta", action="store_true")
    args = ap.parse_args()

    cfg, lines = read_config()
    upstream = cfg["upstream_commit"]
    if subprocess.run(["git", "cat-file", "-e", upstream + "^{commit}"], cwd=ROOT,
                      stderr=subprocess.DEVNULL).returncode != 0:
        sys.exit(f"simid-pin: upstream commit {upstream} is not in this clone. Fetch it with\n"
                 f"  git fetch https://github.com/{cfg['upstream_repo']} {cfg['upstream_tag']}")

    digest, diff = delta(upstream)
    if args.show_delta:
        print(diff)
        return 0
    if args.accept:
        write_config(lines, {"reviewed_delta": digest})
        print(f"simid-pin: recorded reviewed_delta {digest}")
        return 0

    zh, g = tree_digest(upstream)
    problems = []
    if (zh, g) != (cfg["tree_simid_zh"], cfg["tree_simid_g"]):
        problems.append(f"upstream {cfg['upstream_tag']} hashes to ZH={zh} G={g}, "
                        f"android/upstream.txt says ZH={cfg['tree_simid_zh']} G={cfg['tree_simid_g']}")
    if digest != cfg["reviewed_delta"]:
        problems.append("the Android edits to simulation-hashed files changed since the last review "
                        f"({digest}). Review them with --show-delta, then run --accept")

    if args.check or problems:
        print(f"upstream      {cfg['upstream_repo']} {cfg['upstream_tag']} {upstream[:12]}", file=sys.stderr)
        print(f"tree id       ZH={zh} G={g}", file=sys.stderr)
        print(f"release id    ZH={cfg['release_simid_zh']} G={cfg['release_simid_g']}", file=sys.stderr)
        print(f"port delta    {digest}", file=sys.stderr)
        for p in problems:
            print("REFUSED: " + p, file=sys.stderr)
    if problems:
        return 1
    if not args.check:
        print(f"-DSIMDIGEST_PIN_ZEROHOUR={cfg['release_simid_zh']} "
              f"-DSIMDIGEST_PIN_GENERALS={cfg['release_simid_g']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
