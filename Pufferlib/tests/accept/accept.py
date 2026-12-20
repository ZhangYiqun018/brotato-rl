#!/usr/bin/env python3
"""Acceptance gate for a Brotato core change (lanes merge through it).

Every check compares the working tree against the committed baselines in
``tests/accept/baseline/``:

  regen     every extractor re-run against BROTATO_GAME_ROOT leaves every
            generated header (and tests/brotato_state_fields.inc) byte-identical
  gaps      the extractors' ``gap:`` lines are a subset of baseline/gaps.txt
  tests     tests/run_brotato_tests.sh (CPU, no engine): every test passes or
            is listed in baseline/known_failures.txt
  rng       ocean/brotato/bridge/check_rng_coverage.py reports at most
            baseline/rng_uncovered.txt uncovered source files
  state     sizeof(BtState) is at most baseline/state_bytes.txt
  cuda      (--cuda) ./build.sh brotato puffer_brotato --cu succeeds with at
            most baseline/cuda_warnings.txt warnings

--update-baseline rewrites the baselines from this run (gaps, rng, state,
cuda warnings) after the checks ran; known_failures.txt is edited by hand
because each entry carries its reason.

Usage (from Pufferlib/, inside WSL):
    BROTATO_GAME_ROOT=<recovered> python3 tests/accept/accept.py [--cuda]
        [--skip-tests] [--update-baseline]
"""

import argparse
import hashlib
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BASE = os.path.join(REPO, "tests", "accept", "baseline")
OUT = os.path.join(REPO, "build", "accept")
CORE = os.path.join(REPO, "ocean", "brotato")

# The regeneration order matters: gameplay writes brotato_waves.h, which the
# physics extractor reads back.
EXTRACTORS = (
    ("items", ["ocean/brotato/extract_items.py", "--provenance-out", "{out}/items.json",
               "--weapon-provenance-out", "{out}/weapons.json"]),
    ("gameplay", ["ocean/brotato/extract_gameplay.py"]),
    ("physics", ["ocean/brotato/extract_physics.py", "--waves", "ocean/brotato/brotato_waves.h",
                 "--out", "ocean/brotato/brotato_geometry.h"]),
    ("upgrades", ["ocean/brotato/extract_upgrades.py", "--provenance-out", "{out}/upgrades.json"]),
    ("characters", ["ocean/brotato/extract_characters.py"]),
    ("curse", ["ocean/brotato/extract_enemy_curse.py", "--write", "ocean/brotato/brotato_enemy_curse.h"]),
    ("movement", ["ocean/brotato/extract_movement.py", "--write", "ocean/brotato/brotato_enemy_motion.h"]),
    ("hit", ["ocean/brotato/extract_enemy_hit_effects.py", "--provenance-out", "{out}/hit.json"]),
    ("audio", ["ocean/brotato/extract_audio.py", "--provenance-out", "{out}/audio.json"]),
    ("bullet_hell", ["ocean/brotato/extract_bullet_hell.py", "--write", "ocean/brotato/brotato_bullet_hell.h"]),
    ("evolution", ["ocean/brotato/extract_enemy_evolution.py", "--write",
                   "ocean/brotato/brotato_enemy_evolution.h"]),
)
PASSING_STATUS = ("PASS", "SKIP")


def read_lines(name):
    with open(os.path.join(BASE, name), encoding="utf-8") as fh:
        return [ln.rstrip("\n") for ln in fh if ln.strip() and not ln.startswith("#")]


def read_int(name):
    return int(read_lines(name)[0].split()[0])


def write_text(name, text):
    with open(os.path.join(BASE, name), "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


def run(cmd, log, env=None):
    with open(log, "w", encoding="utf-8") as fh:
        return subprocess.run(cmd, cwd=REPO, stdout=fh, stderr=subprocess.STDOUT, env=env).returncode


def generated_files():
    files = [os.path.join(CORE, f) for f in sorted(os.listdir(CORE)) if f.endswith(".h")]
    files.append(os.path.join(REPO, "tests", "brotato_state_fields.inc"))
    return files


def digest(paths):
    out = {}
    for p in paths:
        with open(p, "rb") as fh:
            out[os.path.relpath(p, REPO)] = hashlib.sha256(fh.read()).hexdigest()
    return out


def check_regen(game_root, report):
    before = digest(generated_files())
    gaps = set()
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
    for name, args in EXTRACTORS:
        log = os.path.join(OUT, "regen_%s.log" % name)
        cmd = [sys.executable] + [a.format(out=OUT) for a in args[:1]] + ["--game-root", game_root] + \
              [a.format(out=OUT) for a in args[1:]]
        rc = run(cmd, log, env)
        # report_gaps() exits 2 when it printed gap lines
        if rc not in (0, 2):
            report.append(("regen", False, "%s exited %d (see %s)" % (name, rc, log)))
            return gaps
        with open(log, encoding="utf-8", errors="replace") as fh:
            gaps.update(ln.strip().replace(game_root.rstrip("/"), "<game_root>") for ln in fh if " gap: " in ln)
    with open(os.path.join(REPO, "tests", "brotato_state_fields.inc"), "w", encoding="utf-8") as fh:
        rc = subprocess.run([sys.executable, "tests/gen_brotato_state_fields.py",
                             "ocean/brotato/brotato_state.h"], cwd=REPO, stdout=fh).returncode
    if rc != 0:
        report.append(("regen", False, "gen_brotato_state_fields.py exited %d" % rc))
        return gaps
    after = digest(generated_files())
    changed = sorted(k for k in after if before.get(k) != after[k])
    report.append(("regen", not changed,
                   "generated files unchanged" if not changed else "changed by regeneration: " + ", ".join(changed)))
    return gaps


def check_gaps(gaps, report):
    base = set(read_lines("gaps.txt"))
    new = sorted(gaps - base)
    gone = sorted(base - gaps)
    msg = "%d gap lines, %d new, %d closed" % (len(gaps), len(new), len(gone))
    if new:
        msg += "\n      new: " + "\n      new: ".join(new)
    if gone:
        msg += "\n      closed (shrink baseline/gaps.txt): " + "\n      closed: ".join(gone)
    report.append(("gaps", not new, msg))


def check_tests(game_root, report):
    env = dict(os.environ, BROTATO_TEST_NO_CUDA="1", BROTATO_TEST_NO_ENGINE="1",
               BROTATO_GAME_ROOT=game_root, BROTATO_TEST_RESULTS=os.path.join(OUT, "tests"))
    env.setdefault("BROTATO_TEST_JOBS", str(os.cpu_count() or 4))
    log = os.path.join(OUT, "tests.log")
    run(["bash", "tests/run_brotato_tests.sh"], log, env)
    status_dir = os.path.join(OUT, "tests", "status")
    known = {ln.split()[0]: ln for ln in read_lines("known_failures.txt")}
    bad, fixed, total = [], [], 0
    for f in sorted(os.listdir(status_dir)):
        cols = open(os.path.join(status_dir, f), encoding="utf-8", errors="replace").read().rstrip("\n").split("\t")
        name, status = cols[0], cols[1]
        total += 1
        if status not in PASSING_STATUS and name not in known:
            bad.append("%s %s" % (name, status))
        if status in PASSING_STATUS and name in known:
            fixed.append(name)
    msg = "%d tests, %d unexpected failures" % (total, len(bad))
    if bad:
        msg += "\n      " + "\n      ".join(bad) + "\n      (log: %s)" % log
    if fixed:
        msg += "\n      now passing (remove from baseline/known_failures.txt): " + ", ".join(fixed)
    report.append(("tests", not bad, msg))


def check_rng(game_root, report):
    log = os.path.join(OUT, "rng.log")
    run([sys.executable, "ocean/brotato/bridge/check_rng_coverage.py"], log,
        dict(os.environ, BROTATO_GAME_ROOT=game_root))
    text = open(log, encoding="utf-8", errors="replace").read()
    m = re.search(r"rng coverage check: FAIL \((\d+)\)", text)
    uncovered = int(m.group(1)) if m else (0 if "rng coverage check: PASS" in text else -1)
    limit = read_int("rng_uncovered.txt")
    ok = 0 <= uncovered <= limit
    report.append(("rng", ok, "%d uncovered source files (baseline %d)" % (uncovered, limit)))
    return uncovered


def check_state(report):
    exe = os.path.join(OUT, "brotato_state_size")
    rc = run(["c++", "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato", "-o", exe,
              "tests/brotato_state_size.cpp", "-lm"], os.path.join(OUT, "state_build.log"))
    if rc != 0:
        report.append(("state", False, "brotato_state_size did not build"))
        return -1
    out = subprocess.run([exe, "sizes"], cwd=REPO, capture_output=True, text=True).stdout
    size = int(re.search(r"sizeof\(BtState\) = (\d+) bytes", out).group(1))
    limit = read_int("state_bytes.txt")
    report.append(("state", size <= limit, "sizeof(BtState) = %d bytes (baseline %d, %+d)"
                   % (size, limit, size - limit)))
    return size


def check_cuda(report):
    log = os.path.join(OUT, "cuda.log")
    rc = run(["bash", "-lc", ". $HOME/.profile; . /etc/profile.d/cuda.sh; ./build.sh brotato puffer_brotato --cu"], log)
    warnings = sum(1 for ln in open(log, encoding="utf-8", errors="replace") if "warning #" in ln)
    limit = read_int("cuda_warnings.txt")
    ok = rc == 0 and warnings <= limit
    report.append(("cuda", ok, "build rc %d, %d warnings (baseline %d)" % (rc, warnings, limit)))
    return warnings


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cuda", action="store_true")
    ap.add_argument("--skip-tests", action="store_true")
    ap.add_argument("--update-baseline", action="store_true")
    args = ap.parse_args()
    game_root = os.environ.get("BROTATO_GAME_ROOT")
    if not game_root or not os.path.isdir(game_root):
        sys.stderr.write("accept: BROTATO_GAME_ROOT must name the recovered v1.2 project\n")
        return 2
    os.makedirs(OUT, exist_ok=True)
    report = []
    gaps = check_regen(game_root, report)
    check_gaps(gaps, report)
    if not args.skip_tests:
        check_tests(game_root, report)
    uncovered = check_rng(game_root, report)
    size = check_state(report)
    warnings = check_cuda(report) if args.cuda else None
    if args.update_baseline:
        write_text("gaps.txt", "# extractor gap lines (tests/accept/accept.py)\n" +
                   "".join(g + "\n" for g in sorted(gaps)))
        write_text("rng_uncovered.txt", "%d\n" % uncovered)
        write_text("state_bytes.txt", "%d\n" % size)
        if warnings is not None:
            write_text("cuda_warnings.txt", "%d\n" % warnings)
    print("\n=== acceptance ===")
    for name, ok, msg in report:
        print("%-6s %s  %s" % (name, "PASS" if ok else "FAIL", msg))
    passed = all(ok for _n, ok, _m in report)
    print("result: %s" % ("PASS" if passed else "FAIL"))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
