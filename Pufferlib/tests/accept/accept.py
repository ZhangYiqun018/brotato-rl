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
  baseline  against --base (default origin/feat/v1.2-core) the baselines only
            tighten: gaps.txt / known_failures.txt lose lines, rng_uncovered /
            cuda_warnings fall, cuda_sps rises; state_bytes growth is listed
  rng-audit rng_site_coverage.json rows added or changed since --base that are
            not MODELLED are listed for review; MODELLED -> other fails
  gap-logic removed extractor lines that mention gap reporting are listed for
            review (a gap line must disappear because the mechanism is modelled)
  oracle    (--engine) the characters whose run-start state matches the pinned
            Godot engine (tests/test_brotato_character_oracle.py) are at least
            baseline/oracle_characters.txt; the count only rises
  cuda      (--cuda) ./build.sh brotato puffer_brotato --cu succeeds with at
            most baseline/cuda_warnings.txt warnings, tests/test_brotato_cuda.cu
            passes (CPU-vs-CUDA parity; --cuda-all runs every test_brotato_*.cu),
            and its best
            env-steps/s is at least 90% of baseline/cuda_sps.txt

--approve-loosened reports loosened baselines as INFO instead of FAIL; only the
coordinator uses it at merge time, after reviewing each listed line.
--engine also runs the Godot-backed tests (pinned godot-3.7-dev1).
--update-baseline rewrites the baselines from this run (gaps, rng, state,
cuda warnings and SPS) after the checks ran; known_failures.txt is edited by
hand because each entry carries its reason.

Usage (from Pufferlib/, inside WSL):
    BROTATO_GAME_ROOT=<recovered> python3 tests/accept/accept.py [--cuda]
        [--engine] [--skip-tests] [--base REF] [--update-baseline]
"""

import json

from effect_consumers import check_consumers

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# One lock per host: a single ptxas of brotato needs ~31 GB, so two worktrees
# compiling CUDA at once exhaust the 39 GB WSL VM and the kernel kills one.
NVCC_LOCK = os.environ.get("BROTATO_CUDA_BUILD_LOCK", "/tmp/brotato-nvcc.lock")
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
# A SKIP counts as passing only for these reasons; any other skip (a missing uv,
# python module or tool) means the test never ran, which the gate must not hide.
ALLOWED_SKIP = re.compile(r"disabled by BROTATO_TEST_NO_CUDA|disabled by BROTATO_TEST_NO_ENGINE|"
                          r"excluded: needs a Metal toolchain|requires the retail pack|"
                          r"pinned Godot|BROTATO_GODOT")
SPS_TOLERANCE = 0.9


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


def git(*args):
    # WSL's git cannot open a worktree whose .git file names a Windows path;
    # git.exe through WSL interop can.
    for exe in ("git", "git.exe", "/mnt/c/Program Files/Git/cmd/git.exe"):
        try:
            p = subprocess.run([exe] + list(args), cwd=REPO, capture_output=True,
                               encoding="utf-8", errors="replace")
        except FileNotFoundError:
            continue
        if p.returncode == 0:
            return p.stdout
    return None


def base_baseline(base, name):
    text = git("show", "%s:./tests/accept/baseline/%s" % (base, name))
    if text is None:
        return None
    return [ln for ln in text.splitlines() if ln.strip() and not ln.startswith("#")]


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


def run_suite(game_root, results, log, passing, extra_env, only=None):
    env = dict(os.environ, BROTATO_GAME_ROOT=game_root, BROTATO_TEST_RESULTS=results, **extra_env)
    # uv lives in ~/.local/bin, which only a login shell puts on PATH.
    env["PATH"] = os.path.expanduser("~/.local/bin") + os.pathsep + env.get("PATH", "")
    env.setdefault("BROTATO_TEST_JOBS", str(os.cpu_count() or 4))
    env["BROTATO_CUDA_BUILD_LOCK"] = NVCC_LOCK
    # A wait-then-try handoff loses the lock to another worktree in between.
    env["BROTATO_CUDA_LOCK_WAIT"] = "7200"
    if only is None:
        run(["bash", "tests/run_brotato_tests.sh"], log, env)
    for i, name in enumerate(only or ()):
        # run_cu holds NVCC_LOCK only with flock -n and its ptxas children
        # keep the descriptor past an nvcc timeout, so wait for the lock here.
        subprocess.run(["flock", "-w", "7200", NVCC_LOCK, "true"], cwd=REPO)
        with open(log, "a" if i else "w", encoding="utf-8") as fh:
            subprocess.run(["bash", "tests/run_brotato_tests.sh"], cwd=REPO, stdout=fh, stderr=subprocess.STDOUT,
                           env=dict(env, BROTATO_TEST_ONLY="/%s\\.cu$" % name))
    status_dir = os.path.join(results, "status")
    known = {ln.split()[0] for ln in read_lines("known_failures.txt")}
    bad, fixed, total = [], [], 0
    for f in sorted(os.listdir(status_dir)):
        cols = open(os.path.join(status_dir, f), encoding="utf-8", errors="replace").read().rstrip("\n").split("\t")
        name, status = cols[0], cols[1]
        detail = cols[5] if len(cols) > 5 else ""
        total += 1
        if status == "SKIP" and not ALLOWED_SKIP.search(detail):
            status = "SKIP(%s)" % detail[:60]
        if status not in passing and name not in known:
            bad.append("%s %s" % (name, status))
        if status in passing and name in known:
            fixed.append(name)
    msg = "%d tests, %d unexpected failures" % (total, len(bad))
    if bad:
        msg += "\n      " + "\n      ".join(bad) + "\n      (log: %s)" % log
    if fixed:
        msg += "\n      now passing (remove from baseline/known_failures.txt): " + ", ".join(fixed)
    return not bad, msg


def check_tests(game_root, engine, report):
    extra = {"BROTATO_TEST_NO_CUDA": "1"}
    if not engine:
        extra["BROTATO_TEST_NO_ENGINE"] = "1"
    ok, msg = run_suite(game_root, os.path.join(OUT, "tests"), os.path.join(OUT, "tests.log"),
                        PASSING_STATUS, extra)
    report.append(("tests", ok, ("engine on, " if engine else "") + msg))
    if not engine:
        return None
    # test_brotato_character_oracle writes how many characters match the engine.
    path = os.path.join(REPO, "build", "oracle", "character_start_report.md")
    m = re.search(r"supported (\d+) / (\d+), mismatching (\d+)", open(path, encoding="utf-8").read()) \
        if os.path.exists(path) else None
    matching = int(m.group(1)) - int(m.group(3)) if m else -1
    floor = read_int("oracle_characters.txt")
    report.append(("oracle", matching >= floor, "%d characters match the engine at run start (baseline %d)%s"
                   % (matching, floor, "" if m else ", no report: the engine test did not run")))
    return matching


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


def check_cuda(game_root, every_test, report):
    # Colab trains the mid build; the gate measures and checks the same binary.
    os.environ.setdefault("PTXAS_FAST_COMPILE", "mid")
    log = os.path.join(OUT, "cuda.log")
    rc = run(["flock", "-w", "7200", NVCC_LOCK,
              "bash", "-lc", ". $HOME/.profile; . /etc/profile.d/cuda.sh; ./build.sh brotato puffer_brotato --cu"], log)
    warnings = sum(1 for ln in open(log, encoding="utf-8", errors="replace") if "warning #" in ln)
    limit = read_int("cuda_warnings.txt")
    ok = rc == 0 and warnings <= limit
    report.append(("cuda", ok, "build rc %d, %d warnings (baseline %d)" % (rc, warnings, limit)))
    # One job: run_cu serialises nvcc through a lock and reports a .cu test that
    # finds it held as SKIP, which would hide that test here.
    results = os.path.join(OUT, "cuda_tests")
    shutil.rmtree(results, ignore_errors=True)
    # Each step-kernel TU is a ~10 min ptxas build, so a merge runs the one that
    # carries CPU/CUDA parity and the throughput rows; --cuda-all runs them all.
    names = sorted(f[:-3] for f in os.listdir(os.path.join(REPO, "tests"))
                   if f.startswith("test_brotato_") and f.endswith(".cu")) if every_test else ["test_brotato_cuda"]
    # The step-kernel TUs take ~10 min of ptxas each on an idle host and far
    # longer while lane workers run their suites.
    ok, msg = run_suite(game_root, results, os.path.join(OUT, "cuda_tests.log"), ("PASS",),
                        {"BROTATO_TEST_NO_ENGINE": "1", "BROTATO_TEST_JOBS": "1",
                         "BROTATO_TEST_TIMEOUT_LONG": "5400", "BROTATO_TEST_TIMEOUT": "5400"}, only=names)
    report.append(("cu-test", ok, msg))
    sps = 0
    cu_log = os.path.join(results, "log", "test_brotato_cuda.log")
    if os.path.exists(cu_log):
        rows = re.findall(r"F\. n=\s*(\d+): +(\d+) env-steps/s wall", open(cu_log, encoding="utf-8", errors="replace").read())
        sps = max((int(v) for _n, v in rows), default=0)
    floor = read_int("cuda_sps.txt")
    report.append(("sps", sps >= floor * SPS_TOLERANCE,
                   "test_brotato_cuda best %d env-steps/s (baseline %d, floor %d)"
                   % (sps, floor, int(floor * SPS_TOLERANCE))))
    return warnings, sps


def check_baseline(base, approved, report):
    loosened, notes = [], []
    for name in ("gaps.txt", "known_failures.txt"):
        old = base_baseline(base, name)
        if old is None:
            continue
        key = (lambda ln: ln.split()[0]) if name == "known_failures.txt" else (lambda ln: ln)
        added = sorted({key(ln) for ln in read_lines(name)} - {key(ln) for ln in old})
        loosened += ["%s +%s" % (name, a) for a in added]
    for name, worse in (("rng_uncovered.txt", lambda new, old: new > old),
                        ("cuda_warnings.txt", lambda new, old: new > old),
                        ("cuda_sps.txt", lambda new, old: new < old),
                        ("oracle_characters.txt", lambda new, old: new < old)):
        old = base_baseline(base, name)
        if old is None:
            continue
        new, was = read_int(name), int(old[0].split()[0])
        if worse(new, was):
            loosened.append("%s %d -> %d" % (name, was, new))
    old = base_baseline(base, "state_bytes.txt")
    if old is not None and read_int("state_bytes.txt") != int(old[0].split()[0]):
        notes.append("state_bytes.txt %s -> %d (the commit message must list the fields)"
                     % (old[0].split()[0], read_int("state_bytes.txt")))
    if git("rev-parse", "--verify", "%s^{commit}" % base) is None:
        report.append(("baseline", False, "base %s not found (git fetch origin)" % base))
        return
    msg = "against %s: %d loosened" % (base, len(loosened))
    msg += "".join("\n      loosened: " + x for x in loosened) + "".join("\n      note: " + x for x in notes)
    # --approve-loosened: the coordinator reviewed every loosened line (new scope
    # surfacing its own gaps) and merges it deliberately; the lines stay listed.
    report.append(("baseline", True if not loosened else (None if approved else False), msg))


def check_rng_audit(base, report):
    path = "ocean/brotato/bridge/rng_site_coverage.json"
    old_text = git("show", "%s:./%s" % (base, path))
    if old_text is None:
        report.append(("rng-audit", False, "cannot read %s at %s" % (path, base)))
        return
    old = {r["id"]: r for r in json.loads(old_text)["mechanisms"]}
    new = {r["id"]: r for r in json.load(open(os.path.join(REPO, path), encoding="utf-8"))["mechanisms"]}
    downgraded, review = [], []
    for rid, row in sorted(new.items()):
        was = old.get(rid)
        if was == row:
            continue
        if was is not None and was["status"] == "MODELLED" and row["status"] != "MODELLED":
            downgraded.append("%s MODELLED -> %s" % (rid, row["status"]))
        elif row["status"] != "MODELLED":
            review.append("%s %s %s: %s" % (rid, row["status"], ",".join(row["sites"]), row.get("evidence", "")[:160]))
    removed = sorted(set(old) - set(new))
    msg = "%d changed rows to review, %d downgraded, %d removed" % (len(review), len(downgraded), len(removed))
    msg += "".join("\n      downgraded: " + x for x in downgraded)
    msg += "".join("\n      removed: " + x for x in removed)
    msg += "".join("\n      review: " + x for x in review)
    report.append(("rng-audit", None if not downgraded and not removed else False, msg))


def check_gap_logic(base, report):
    diff = git("diff", base, "--", "ocean/brotato/extract_*.py")
    if diff is None:
        report.append(("gap-logic", False, "git diff against %s failed" % base))
        return
    hits = [ln for ln in diff.splitlines()
            if ln.startswith("-") and not ln.startswith("---") and re.search(r"gap|unmodel", ln)]
    msg = "%d removed extractor lines mention gap reporting" % len(hits)
    msg += "".join("\n      review: " + h[:160] for h in hits)
    report.append(("gap-logic", None, msg))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cuda", action="store_true")
    ap.add_argument("--cuda-all", action="store_true")
    ap.add_argument("--ptxas-full", action="store_true")
    ap.add_argument("--engine", action="store_true")
    ap.add_argument("--skip-tests", action="store_true")
    ap.add_argument("--base", default="origin/feat/v1.2-core")
    ap.add_argument("--approve-loosened", action="store_true")
    ap.add_argument("--update-baseline", action="store_true")
    args = ap.parse_args()
    if args.ptxas_full:
        os.environ["PTXAS_FAST_COMPILE"] = "0"
    game_root = os.environ.get("BROTATO_GAME_ROOT")
    if not game_root or not os.path.isdir(game_root):
        sys.stderr.write("accept: BROTATO_GAME_ROOT must name the recovered v1.2 project\n")
        return 2
    os.makedirs(OUT, exist_ok=True)
    report = []
    gaps = check_regen(game_root, report)
    gaps.update(check_consumers(REPO))
    check_gaps(gaps, report)
    oracle_chars = check_tests(game_root, args.engine, report) if not args.skip_tests else None
    uncovered = check_rng(game_root, report)
    size = check_state(report)
    warnings, sps = check_cuda(game_root, args.cuda_all, report) if args.cuda or args.cuda_all else (None, None)
    check_baseline(args.base, args.approve_loosened, report)
    check_rng_audit(args.base, report)
    check_gap_logic(args.base, report)
    if args.update_baseline:
        write_text("gaps.txt", "# extractor gap lines (tests/accept/accept.py)\n" +
                   "".join(g + "\n" for g in sorted(gaps)))
        write_text("rng_uncovered.txt", "%d\n" % uncovered)
        write_text("state_bytes.txt", "%d\n" % size)
        if oracle_chars is not None and oracle_chars >= 0:
            write_text("oracle_characters.txt", "%d\n" % oracle_chars)
        if warnings is not None:
            write_text("cuda_warnings.txt", "%d\n" % warnings)
            # A failed or skipped test_brotato_cuda reports 0, which must not become the floor.
            if sps > 0:
                write_text("cuda_sps.txt", "%d\n" % sps)
    print("\n=== acceptance ===")
    for name, ok, msg in report:
        print("%-9s %s  %s" % (name, {True: "PASS", False: "FAIL", None: "INFO"}[ok], msg))
    passed = all(ok is not False for _n, ok, _m in report)
    print("result: %s" % ("PASS" if passed else "FAIL"))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
