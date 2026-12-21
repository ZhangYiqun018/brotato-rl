import json
import os
import re
import shutil
import struct
import subprocess
from collections import Counter
from itertools import product
from pathlib import Path

import pytest


ROOT = Path(__file__).resolve().parents[1]
ORACLE = ROOT / "tests/oracle"
GAME = Path(os.environ.get("BROTATO_GAME_ROOT", ""))
GODOT = Path(os.environ.get("BROTATO_GODOT", ""))
pytestmark = pytest.mark.skipif(
    not GODOT.is_file() or not (GAME / "project.godot").is_file(),
    reason="needs BROTATO_GODOT (pinned engine) and BROTATO_GAME_ROOT",
)
WAVES = (1, 5, 10, 15, 20, 25, 30, 40, 60)
ITEMS = ("item_alien_baby", "item_flare", "item_snail")


def referenced_scenes():
    scenes, references = set(), set()
    for path in GAME.rglob("*"):
        if path.suffix not in (".gd", ".tscn", ".tres"):
            continue
        content = path.read_bytes()
        references.update(x.decode() for x in re.findall(rb'"(res://[^"\r\n]+\.tscn)"', content))
        if path.suffix != ".tscn":
            continue
        if re.search(rb'enemy_id = "[^"]+"', content) or b"res://entities/units/neutral/neutral.tscn" in content:
            scenes.add("res://" + path.relative_to(GAME).as_posix())
    return scenes & references


@pytest.fixture(scope="module")
def oracle(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("enemy-oracle")
    exe = tmp / "enemy_stats_dump"
    subprocess.run(
        [os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato",
         "-o", exe, ORACLE / "enemy_stats_dump.cpp", "-lm"],
        cwd=ROOT, check=True, timeout=900,
    )
    scenes = tmp / "scenes"
    paths = referenced_scenes()
    assert set(subprocess.check_output([exe, "scenes"], text=True).splitlines()) == paths
    scenes.write_text("\n".join(sorted(paths)) + "\n")
    trace = tmp / "enemy.jsonl"
    prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
    engine = subprocess.run(
        [*prefix, GODOT, "--path", GAME, "--no-window", "--disable-audio", "--script", ORACLE / "enemy_stats.gd"],
        env=dict(os.environ, BROTATO_ORACLE_IN=str(scenes), BROTATO_ORACLE_OUT=str(trace)),
        capture_output=True, text=True, timeout=900,
    )
    assert engine.returncode == 0, engine.stderr[-2000:]
    errors = [part.splitlines()[:2] for part in engine.stderr.split("SCRIPT ERROR:")[1:]]
    assert all("platforms/steam.gd:" in "\n".join(lines) for lines in errors), errors[:20]
    meta, *rows = map(json.loads, trace.read_text().splitlines())
    assert meta["engine"]["hash"] == "0a9011743f8b62e5f4505fd17ca61fc3621394ef"
    assert sorted(meta["dlcs"]) == ["abyssal_terrors", "primal_dread"]
    stats = {tuple(r["case"]): r["stats"] for r in rows if "case" in r}
    tables = {(r["danger"], r["zone"]): r["data"] for r in rows if "zone" in r}
    assert len(rows) == len(stats) + len(tables)
    inputs = "".join(" ".join(map(str, key)) + "\n" for key in stats)
    actual = subprocess.check_output([exe], input=inputs, text=True, timeout=600)
    sim = dict(zip(stats, map(json.loads, actual.splitlines()), strict=True))
    actual = subprocess.check_output([exe, "waves"], text=True, timeout=120)
    waves = dict(zip(product(range(7), range(3)), map(json.loads, actual.splitlines()), strict=True))
    return stats, sim, tables, waves


def test_enemy_oracle_coverage(oracle):
    stats, _, tables, _ = oracle
    roster = {(path, zone): row for (path, zone, d, e, w, item), row in stats.items()
              if (d, e, w, item) == (0, 0, 1, "-")}
    assert Counter(r["category"] for r in roster.values()) == {0: 92, 1: 30, 2: 6, 3: 3}
    assert sum(len(r["attacks"]) for r in roster.values()) == 212
    configs = set(product((0, 6), (0, 1), WAVES, ("-",)))
    configs.update((6, 1, 30, item) for item in ITEMS)
    configs.add((6, 0, 5, "snail_stack"))
    expected = {(*unit, *config) for unit, config in product(roster, configs)}
    expected.update((*unit, 6, 1, 40, "item_fish_hook") for unit, r in roster.items() if r["category"] == 3)
    assert stats.keys() == expected
    assert tables.keys() == set(product(range(7), range(3)))
    for table in tables.values():
        assert len(table["waves"]) == 20 and len(table["generated"]) == 40
        assert all(w["conditional"] == 0 for w in table["waves"])


def differences(expected, actual, path):
    if isinstance(expected, dict) and isinstance(actual, dict):
        for k in sorted(expected.keys() | actual.keys()):
            if k not in expected or k not in actual:
                yield f"{path}.{k} missing"
            else:
                yield from differences(expected[k], actual[k], f"{path}.{k}")
    elif isinstance(expected, list) and isinstance(actual, list):
        if len(expected) != len(actual):
            yield f"{path}.length Godot={len(expected)} sim={len(actual)}"
        for i, (x, y) in enumerate(zip(expected, actual)):
            yield from differences(x, y, f"{path}[{i}]")
    elif path.endswith(".endless_factor") and struct.pack("f", expected) == struct.pack("f", actual):
        return
    elif expected != actual:
        yield f"{path} Godot={expected!r} sim={actual!r}"


def compare(expected, actual, name):
    errors = [msg for key, row in expected.items() for msg in differences(row, actual[key], str(key))]
    report = ROOT / "build" / "oracle" / f"{name}.txt"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text("\n".join(errors) + "\n" if errors else f"PASS {len(expected)}\n")
    assert not errors, f"{report}\n" + "\n".join(errors[:30])


def test_enemy_stats_match_engine(oracle):
    stats, sim, _, _ = oracle
    compare(stats, sim, "enemy_stats")


def test_enemy_modifiers_match_engine(oracle):
    stats, sim, _, _ = oracle
    for (scene, zone, d, e, w, item), row in stats.items():
        if item == "-":
            continue
        key = scene, zone, d, e, w, item
        base = stats[scene, zone, d, e, w, "-"]
        if item in ("item_alien_baby", "item_fish_hook"):
            assert sim[key]["health_factor"] == row["health_factor"] > base["health_factor"]
        if item in ("item_flare", "item_fish_hook"):
            assert sim[key]["damage_factor"] == row["damage_factor"] > base["damage_factor"]
        if item in ("item_snail", "snail_stack") and scene.endswith("/anemone.tscn"):
            assert sim[key]["speed"] == row["speed"] < base["speed"]


def test_wave_groups_match_engine(oracle):
    _, _, tables, waves = oracle
    compare(tables, waves, "enemy_waves")
