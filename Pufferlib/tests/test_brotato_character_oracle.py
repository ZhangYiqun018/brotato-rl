"""Character run-start parity against the pinned Godot engine.

``tests/oracle/character_start.gd`` runs the recovered project's own selection
path (RunData.add_character, the first starting weapon, add_starting_items_and_
weapons) for every selectable character and writes the resulting effective
stats, capped stats, weapons and items.  ``tests/oracle/character_start_dump.cpp``
writes the same quantities from bt_core_init.  Every character the sim supports
must match; the expected values come from the engine, never from the sim's
generated tables.

Skips without BROTATO_GODOT (the runner sets it when the pinned engine exists).
"""

from __future__ import annotations

import json
import os
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
ORACLE = ROOT / "tests" / "oracle" / "character_start.gd"
DUMP = ROOT / "tests" / "oracle" / "character_start_dump.cpp"
REPORT = ROOT / "build" / "oracle" / "character_start_report.md"
TOL = 1e-3

GODOT = os.environ.get("BROTATO_GODOT", "")
GAME_ROOT = os.environ.get("BROTATO_GAME_ROOT", "")
pytestmark = pytest.mark.skipif(
    not GODOT or not Path(GODOT).exists() or not (Path(GAME_ROOT) / "project.godot").exists(),
    reason="needs BROTATO_GODOT (pinned engine) and BROTATO_GAME_ROOT",
)


@pytest.fixture(scope="module")
def oracle(tmp_path_factory) -> dict:
    out = tmp_path_factory.mktemp("character-oracle") / "character_start.jsonl"
    proc = subprocess.run(
        [GODOT, "--path", GAME_ROOT, "--no-window", "--disable-audio", "--script", str(ORACLE)],
        env=dict(os.environ, BROTATO_ORACLE_OUT=str(out), BROTATO_ORACLE_DIFFICULTY="6"),
        capture_output=True, text=True, timeout=900,
    )
    assert proc.returncode == 0, proc.stderr[-2000:]
    rows = [json.loads(line) for line in out.read_text().splitlines() if line.strip()]
    assert rows and "metadata" in rows[0], "oracle wrote no metadata header"
    return {"metadata": rows[0]["metadata"], "characters": {r["character"]: r for r in rows[1:]}}


@pytest.fixture(scope="module")
def sim(oracle, tmp_path_factory) -> dict:
    exe = tmp_path_factory.mktemp("character-dump") / "character_start_dump"
    build = subprocess.run(
        [os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato",
         "-o", str(exe), str(DUMP), "-lm"],
        cwd=ROOT, capture_output=True, text=True, timeout=1800,
    )
    assert build.returncode == 0, build.stderr[-2000:]
    pairs = "".join("%s %s\n" % (c, r["weapons"][0]["id"] if r["weapons"] else "-")
                    for c, r in oracle["characters"].items())
    run = subprocess.run([str(exe)], input=pairs, capture_output=True, text=True, timeout=600)
    assert run.returncode == 0, run.stderr[-2000:]
    return {r["character"]: r for r in (json.loads(line) for line in run.stdout.splitlines())}


def character_diffs(god: dict, sim: dict) -> list[str]:
    diffs = []
    for key in ("weapon_slots", "weapon_slot_limit", "slot_trace"):
        if god[key] != sim[key]:
            diffs.append(f"{key}: godot {god[key]} sim {sim[key]}")
    for name, v in sim["stats"].items():
        if name in god["stats"]:
            if abs(god["stats"][name] - v) > TOL:
                diffs.append("stat %s: godot %g sim %g" % (name, god["stats"][name], v))
        elif v != 0:
            # v1.2 dropped stats the sim still carries (stat_crit_damage, stat_accuracy).
            diffs.append("stat %s: not a v1.2 effect, sim %g" % (name, v))
    for name, v in god["stats"].items():
        if name not in sim["stats"] and v != 0:
            diffs.append("stat %s: godot %g, no sim stat" % (name, v))
    for name, v in sim["capped"].items():
        if name in god["capped"] and abs(god["capped"][name] - v) > TOL:
            diffs.append("capped %s: godot %g sim %g" % (name, god["capped"][name], v))
    gw = [(w["id"], w["tier"]) for w in god["weapons"]]
    sw = [(w["id"], w["tier"]) for w in sim["weapons"]]
    if gw != sw:
        diffs.append("weapons: godot %s sim %s" % (gw, sw))
    gi = sorted(i for i in god["items"] if not i.startswith("character_"))
    if gi != sorted(sim["items"]):
        diffs.append("items: godot %s sim %s" % (gi, sorted(sim["items"])))
    return diffs


def test_oracle_covers_every_character(oracle):
    assert oracle["metadata"]["difficulty"] == 6
    assert sorted(oracle["metadata"]["dlcs"]) == ["abyssal_terrors", "primal_dread"]
    assert len(oracle["characters"]) == oracle["metadata"]["characters"] == 74


def test_supported_characters_match_engine(oracle, sim):
    supported = [c for c, r in sim.items() if r["supported"]]
    failures = {c: character_diffs(oracle["characters"][c], sim[c]) for c in supported}
    failures = {c: d for c, d in failures.items() if d}
    lines = ["# character run-start parity", "",
             "supported %d / %d, mismatching %d" % (len(supported), len(sim), len(failures)), ""]
    for c in sorted(sim):
        state = "unsupported" if c not in supported else ("FAIL" if c in failures else "PASS")
        lines.append("- %s: %s" % (c, state))
        lines += ["  - " + d for d in failures.get(c, [])]
    REPORT.parent.mkdir(parents=True, exist_ok=True)
    REPORT.write_text("\n".join(lines) + "\n")
    print("character oracle: supported %d / %d, mismatching %d (report %s)"
          % (len(supported), len(sim), len(failures), REPORT))
    assert len(supported) == 74
    assert not failures, "\n".join("%s: %s" % (c, "; ".join(d)) for c, d in failures.items())
