import json
import math
import os
import random
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
ORACLE = ROOT / "tests/oracle"
GAME = Path(os.getenv("BROTATO_GAME_ROOT", ""))
GODOT = Path(os.getenv("BROTATO_GODOT", ""))
pytestmark = pytest.mark.skipif(
    not GODOT.is_file() or not (GAME / "project.godot").is_file(),
    reason="needs BROTATO_GODOT and BROTATO_GAME_ROOT",
)

FIELDS = {
    "player": "bypass dodge full dodged protected taken hp gold dead charges iframes timer",
    "enemy": "direct armored hit taken",
    "weapon": "scaled boosted melee ranged",
    "burn": "damage duration spread first longest transfer remaining ticks",
    "explosion": "damage scale radius",
    "healing": "interval steal cooldown consumables",
    "knockback": "pierced pull velocity distance",
    "economy": "gold xp threshold harvest_gold harvest_xp harvest_next",
}


def samples():
    rng = random.Random(0xB130)
    r, pick = rng.randint, rng.choice
    for i in range(512):
        wave = pick([1, 20, 21, 30, 35, 36, 40, 60, 100])
        pct = r(-150, 350)
        yield "player", (r(0, 300), r(-60, 100), r(-25, 150), pick([60, 70, 90, 100]),
                         pick([0, 0, 0, 1, 2]), r(0, 1), r(1, 300), r(0, 300), i % 4, wave, r(1, 999999), i % 7)
        yield "enemy", (r(0, 300), r(-20, 100), pick([25, 30, 50, 74, 75, 76, 100, r(1, 100)]),
                        i % 2, r(-30, 100), r(0, 1), pick([110, 115, 125, 130, 150, 180, 200, 225, 250, 325]), r(0, 1),
                        r(0, 1), r(-10, 80), r(0, 2), r(0, 1), r(0, 1), r(0, 1), wave)
        yield "weapon", (r(-50, 250), r(-50, 200), r(-50, 200), pct, r(-8, 40), r(-8, 40),
                         r(-100, 200), r(-100, 200), r(0, 8), r(0, 8))
        yield "burn", (r(-80, 200), pct, r(0, 40), r(1, 10), r(0, 9), i % 2,
                       r(1, 300), r(1, 10), r(0, 1), r(0, 1), r(0, 1))
        yield "explosion", (r(-50, 200), r(-100, 250), pct, r(-100, 200), r(-200, 300), r(0, 400))
        yield "healing", (r(-20, 500), r(-20, 120), r(1, 999999), r(0, 1), r(-5, 40), r(-10, 20), pct)
        yield "knockback", (r(0, 120), r(0, 100), r(0, 100), r(0, 1800), r(0, 700), r(0, 700),
                            r(-1, 1), r(-1, 1))
        yield "economy", (r(0, 300), r(-150, 200), r(-150, 200), r(-100, 200), r(0, 200),
                          i % 3, r(-300, 1200), r(0, 50), wave)
    for x in [-100, -1, 0, 1, 15, 60, 75, 100, 10000]:
        yield "player", (x, x, x, 60, 0, 1, 100, 100, 0, 20, 17, 0)
        yield "enemy", (x, x, 75, 1, x, 1, 150, 1, 0, 15, 1, 1, 1, 1, 20)
        yield "weapon", (x, -1, 3, x, 0, 5, 10, 20, 1, 3)
        yield "burn", (x, 50, 0, 3, x, 1, 1, 1, 0, 1, 1)
        yield "explosion", (x, 1, 50, x, x, 100)
        yield "healing", (x, x, 17, 1, 3, 0, x)
        yield "knockback", (x, 100, 100, 450, 0, 0, 0, 0)
        yield "economy", (x, -50, 0, 15, max(0, x), 1, x, 0, 21)
    for mode in range(4):
        for gold in [0, 1, 9, 10, 11]:
            yield "player", (30, 0, 0, 60, 0, 1, 20, gold, mode, 35, 123, 0)
    yield "player", (43, 15, 0, 60, 0, 1, 200, 1, 0, 1, 1, 0)
    yield "player", (39, -3, 52, 70, 0, 0, 137, 0, 1, 20, 447030, 0)
    yield "player", (3, 0, 0, 60, 0, 1, 10, 2, 1, 1, 17, 0)
    yield "healing", (1, 100, 1, 0, 3, 0, 50)
    yield "burn", (0, 0, 0, 0, 0, 0, 2, 3, 0, 0, 0)


def inputs():
    return "".join(f"{key} {' '.join(map(str, args))}\n" for key, args in samples())


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("combat")
    source, trace, exe = tmp / "inputs", tmp / "trace", tmp / "dump"
    source.write_text(inputs())
    prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
    engine = subprocess.run(
        [*prefix, GODOT, "--path", GAME, "--no-window", "--disable-audio", "--script", ORACLE / "combat_formulas.gd"],
        env=dict(os.environ, XDG_DATA_HOME=str(tmp / 'data'), BROTATO_ORACLE_IN=str(source), BROTATO_ORACLE_OUT=str(trace)),
        capture_output=True, text=True, timeout=300,
    )
    assert engine.returncode == 0, engine.stderr[-2000:]
    errors = [part.splitlines()[:2] for part in engine.stderr.split("SCRIPT ERROR:")[1:]]
    assert all("platforms/steam.gd:" in "\n".join(lines) for lines in errors), errors[:20]
    meta, *rows = map(json.loads, trace.read_text().splitlines())
    assert meta["engine"]["hash"] == "0a9011743f8b62e5f4505fd17ca61fc3621394ef"
    assert sorted(meta["dlcs"]) == ["abyssal_terrors", "primal_dread"]
    subprocess.run([os.getenv("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato",
                    "-o", exe, ORACLE / "combat_formulas_dump.cpp", "-lm"], cwd=ROOT, check=True, timeout=600)
    sim = subprocess.check_output([exe], input=source.read_text(), text=True, timeout=120)
    return list(zip(samples(), rows, map(json.loads, sim.splitlines()), strict=True))


@pytest.mark.parametrize("group", FIELDS)
def test_combat_formulas_match_engine(results, group):
    cases = [(args, expected, actual) for (key, args), expected, actual in results if key == group]
    assert len(cases) > 512
    errors = []
    for args, expected, actual in cases:
        for field, x, y in zip(FIELDS[group].split(), expected, actual, strict=True):
            if field in {"dodge", "iframes", "timer", "scale", "radius", "interval", "pierced",
                         "pull", "velocity", "distance", "xp", "threshold", "harvest_xp"} or (group == "economy" and field == "gold"):
                if math.isclose(x, y, abs_tol=1e-5, rel_tol=2e-6):
                    continue
            if x != y:
                errors.append(f"{args} {field} Godot={x} sim={y}")
    report = ROOT / "build/oracle" / f"combat_{group}.txt"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text("\n".join(errors) + "\n" if errors else f"PASS {len(cases)}\n")
    assert not errors, f"{report}\n" + "\n".join(errors[:20])
