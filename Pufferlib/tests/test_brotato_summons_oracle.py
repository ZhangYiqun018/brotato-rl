import json
import math
import os
import re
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

# engineering, structure speed/damage/range, pet speed/range/damage, melee/ranged/elemental,
# Beast Master, projectiles, explosion damage, weapon scaling bonus.
PROFILES = [
    (0,) * 14,
    (37, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
    (0, 60, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
    (0, 0, 85, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
    (0, 0, 0, 30, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
    (10, 0, 0, 29, 15, 51, 25, 20, 10, 30, 1, 0, 0, 0),
    (18, -50, 20, 150, 33, -31, 40, 15, 17, 9, 1, 2, 35, 25),
    (-50, 900, -150, -500, -50, -500, -150, -15, -13, -11, 0, 1, -100, 0),
    (40, 25, 100, 300, 75, 150, 50, 35, 22, 11, 0, 3, 25, 50),
    (11, 100, 10, 299, 0, 1800, 5, 7, 9, 11, 1, 1, 15, 0),
]


def cases():
    for seed in (0, 1, 17, 4711, 0x7FFFFFFF):
        for occupied in ((), (11,), (12, 15), (11, 14, 18), (9, 13, 17)):
            yield "horde", "horde", (seed, *occupied)
    paths = {
        "res://" + path.relative_to(GAME).as_posix()
        for path in GAME.rglob("*.tres")
        if re.search(rb'res://entities/(?:structures|units/pet)/[^"]+\.tscn', path.read_bytes())
    }
    assert len(paths) == 41
    paths.update({
        "res://items/all/03_paws_n_claws/jellyshield/jellyshield_effect_1.tres",
        "res://items/all/00_base_game/alien_eyes/alien_eyes_effect_1.tres",
        "res://items/all/00_base_game/baby_with_a_beard/baby_with_a_beard_effect_1.tres",
    })
    # Match resource identities only. Duplicate item / weapon references exercise separate sim rows.
    header = (ROOT / "ocean/brotato/brotato_item_effects.h").read_text()
    rows = re.findall(r"/\* \[(\d+)] \w+ +<- (res://\S+) \*/", header)
    assert paths <= {path for _, path in rows}
    for row, path in rows:
        if path in paths:
            for profile in PROFILES:
                yield path, row, profile
            if "builder_turret/" in path or "/ammosaurus/" in path:
                for weapons in (1, 2):
                    yield path, row, (*PROFILES[6], weapons)


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("summons")
    source, trace, exe = tmp / "inputs", tmp / "trace", tmp / "dump"
    samples = list(cases())

    def inputs(side):
        return "".join(f"{case[side]} {' '.join(map(str, case[2]))}\n" for case in samples)

    source.write_text(inputs(0))
    prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
    engine = subprocess.run(
        [*prefix, GODOT, "--path", GAME, "--no-window", "--disable-audio", "--script", ORACLE / "summons.gd"],
        env=dict(os.environ, XDG_DATA_HOME=str(tmp / "data"), BROTATO_ORACLE_IN=str(source), BROTATO_ORACLE_OUT=str(trace)),
        capture_output=True, text=True, timeout=300,
    )
    assert engine.returncode == 0, engine.stderr[-2000:]
    errors = [part.splitlines()[:2] for part in engine.stderr.split("SCRIPT ERROR:")[1:]]
    assert all("platforms/steam.gd:" in "\n".join(lines) for lines in errors), errors[:20]
    meta, *rows = map(json.loads, trace.read_text().splitlines())
    assert meta["engine"]["hash"] == "0a9011743f8b62e5f4505fd17ca61fc3621394ef"
    assert sorted(meta["dlcs"]) == ["abyssal_terrors", "primal_dread"]
    subprocess.run([os.getenv("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato",
                    "-o", exe, ORACLE / "summons_dump.cpp", "-lm"], cwd=ROOT, check=True, timeout=600)
    sim = subprocess.check_output([exe], input=inputs(1), text=True, timeout=120)
    return list(zip(samples, rows, map(json.loads, sim.splitlines()), strict=True))


def differences(field, expected, actual):
    if isinstance(expected, dict) and isinstance(actual, dict) and expected.keys() == actual.keys():
        for key in expected:
            yield from differences(f"{field}.{key}", expected[key], actual[key])
    elif isinstance(expected, list) and isinstance(actual, list) and len(expected) == len(actual):
        for i, (x, y) in enumerate(zip(expected, actual)):
            yield from differences(f"{field}[{i}]", x, y)
    elif isinstance(expected, float) and isinstance(actual, (int, float)) and math.isclose(
        expected, actual, abs_tol=1e-6, rel_tol=1e-6
    ):
        return
    elif expected != actual:
        yield f"{field} Godot={expected} sim={actual}"


def test_summons_match_engine(results):
    errors = []
    count = 0
    for (path, row, args), expected, actual in results:
        if path == "horde":
            continue
        count += 1
        for diff in differences(Path(path).stem, expected, actual):
            errors.append(f"row={row} profile={args} {diff}")
    report = ROOT / "build/oracle/summons.txt"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text("\n".join(errors) + "\n" if errors else f"PASS {count}\n")
    assert count == 53 * len(PROFILES) + 10
    assert not errors, f"{report}\n" + "\n".join(errors[:20])


def test_veteran_horde_shuffle_matches_engine(results):
    schedules = [(args, x, y) for (key, _, args), x, y in results if key == "horde"]
    assert len(schedules) == 25
    for args, expected, actual in schedules:
        assert actual == expected, args
