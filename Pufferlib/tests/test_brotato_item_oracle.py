import json
import os
import shutil
import subprocess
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


@pytest.fixture(scope="module")
def cases(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("item-oracle")
    trace = tmp / "items.jsonl"
    prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
    engine = subprocess.run(
        [*prefix, GODOT, "--path", GAME, "--no-window", "--disable-audio", "--script", ORACLE / "item_apply.gd"],
        env=dict(os.environ, BROTATO_ORACLE_OUT=str(trace)), capture_output=True, text=True, timeout=900,
    )
    assert engine.returncode == 0, engine.stderr[-2000:]
    assert "item_apply.gd:" not in engine.stderr and "weapon_fields.gd:" not in engine.stderr, engine.stderr
    meta, *rows = map(json.loads, trace.read_text().splitlines())
    assert meta["engine"]["hash"] == "0a9011743f8b62e5f4505fd17ca61fc3621394ef"
    assert sorted(meta["dlcs"]) == ["abyssal_terrors", "primal_dread"]
    assert len(set(meta["items"])) == len(meta["items"]) == 294
    assert len(rows) == 2 * (1 + 294 + 200 + 3)
    exe = tmp / "item_apply_dump"
    subprocess.run(
        [os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato",
         "-o", exe, ORACLE / "item_apply_dump.cpp", "-lm"],
        cwd=ROOT, check=True, timeout=900,
    )
    inputs = [" ".join([r["character"], r["start"], *r["items"]]) for r in rows]
    sim = subprocess.run([exe], input="\n".join(inputs) + "\n", text=True, capture_output=True, timeout=600)
    assert sim.returncode == 0, sim.stderr[-2000:]
    actual = list(map(json.loads, sim.stdout.splitlines()))
    assert len(actual) == len(rows)
    pairs = list(zip(rows, actual))
    return meta, pairs


def test_item_oracle_coverage(cases):
    meta, pairs = cases
    combos = []
    for name in ("character_bull", "character_well_rounded"):
        rows = [row for row, _ in pairs if row["character"] == name]
        assert len(rows) == 498 and not rows[0]["items"]
        assert [r["items"] for r in rows[1:295]] == [[i] for i in meta["items"]]
        assert all(len(r["stats"]) == 21 and len(r["capped"]) == 5 and len(r["effects"]) == 294 for r in rows)
        assert all(sum(isinstance(v, list) for v in r["effects"].values()) == 90 for r in rows)
        assert all(bool(r["weapons"]) == (name == "character_well_rounded") for r in rows)
        random_cases = [tuple(r["items"]) for r in rows[295:495]]
        assert len(set(random_cases)) == 200 and set(map(len, random_cases)) == {3, 4, 5, 6}
        combos.append(random_cases)
    assert combos[0] == combos[1]


def differences(expected, actual, path):
    if isinstance(expected, dict) and isinstance(actual, dict):
        for key in sorted(expected.keys() | actual.keys()):
            yield from differences(expected.get(key), actual.get(key), f"{path}.{key}")
    elif isinstance(expected, list) and isinstance(actual, list):
        if len(expected) != len(actual):
            yield f"{path}.length Godot={len(expected)} sim={len(actual)}"
        for i, (a, b) in enumerate(zip(expected, actual)):
            yield from differences(a, b, f"{path}[{i}]")
    elif isinstance(expected, (float, int)) and isinstance(actual, (float, int)):
        if abs(expected - actual) > 1e-5:
            yield f"{path} Godot={expected} sim={actual}"
    elif expected != actual:
        yield f"{path} Godot={expected!r} sim={actual!r}"


@pytest.mark.parametrize("group", ["single", "combination"])
def test_item_apply_matches_engine(cases, group):
    _, pairs = cases
    errors = []
    for row, sim in pairs:
        if (len(row["items"]) > 1) != (group == "combination"):
            continue
        label = " ".join([row["character"], *row["items"]])
        # The simulator stores only active effects. Missing entries mean 0 or [].
        for name, value in row["effects"].items():
            sim["effects"].setdefault(name, [] if isinstance(value, list) else 0)
        for section in ("stats", "capped", "effects", "weapons"):
            errors.extend(differences(row[section], sim[section], f"{label} {section}"))
    report = ROOT / "build" / "oracle" / f"item_apply_{group}.txt"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text("\n".join(errors) + "\n" if errors else "PASS\n")
    assert not errors, f"{report}\n" + "\n".join(errors)
