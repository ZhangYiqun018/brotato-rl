import ast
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


def cases():
    scenes = {p.stem: "res://" + p.relative_to(GAME).as_posix()
              for p in (GAME / "entities/units/enemies").rglob("*.tscn")}

    def scene(kind, frames=300, x=500, y=640, px=1200, py=800, speed=0, cd=900, mode="free"):
        return dict(name=kind + "_" + mode, kind=kind, frames=frames, x=x, y=y,
                    px=px, py=py, speed=speed, cd=cd, mode=mode,
                    path=scenes[kind], mother=scenes["brachiosaurus"])

    return [
        scene("chaser", speed=60),
        scene("chaser", px=580, py=640, mode="arrival"),
        scene("spitter", px=660, py=640, mode="retreat"),
        scene("spitter", px=800, py=640, mode="hold"),
        scene("spitter", px=1020, py=640, mode="approach"),
        scene("spawner"), scene("slasher", speed=60), scene("blobfish"),
        scene("sea_pig"), scene("fly"), scene("colossal_squid"),
        scene("evil_mob"), scene("evil_mob", 60, mode="gold"),
        scene("stargazer"), scene("scaled_stargazer"),
        scene("velociraptor", 60, px=1150, py=640, mode="detect"),
        scene("velociraptor", 60, px=1250, py=640, mode="patrol"),
        scene("baby_pterosaur", speed=60), scene("graciliceratops", speed=60),
        scene("jellyfish", 60, mode="center"),
        scene("oviraptor", 90, x=70), scene("iguanodon", 120, x=70),
        scene("brachiosaurus", 60), scene("brachiosaurus_foot", 90),
        scene("brachiosaurus", 60, px=600, mode="edge"),
        scene("brachiosaurus", 60, px=1500, mode="right"),
        scene("brachiosaurus_foot", 30, mode="avoid"),
        scene("spitter", px=890, cd=10, mode="fire"),
        scene("horned_spitter", px=900, cd=10, mode="spread"),
        scene("charger", px=720, py=640, cd=10, mode="dash"),
        scene("predator", 110, px=780, py=640, cd=10, mode="dash"),
        scene("charger", 40, px=1250, cd=10, mode="outside"),
        scene("spitter", 60, px=1500, cd=10, mode="outside"),
        scene("dimetrodon", 60, px=1500, mode="outside"),
        scene("anemone", 110, px=740, cd=10, mode="ring"),
        scene("bat", 60, cd=10, mode="pillars"),
        scene("colossus", 90, cd=10, mode="pillars"),
        scene("chaser", 300, mode="patrol_around_the_map_movement_behavior"),
        scene("chaser", 300, mode="copy_nearby_entities_movement_behavior"),
        scene("chaser", 60, mode="movement_behavior"),
        scene("chaser", 60, mode="player_movement_behavior"),
        scene("diplocaulus", cd=10, mode="summon"),
        scene("alamosaurus", cd=10, mode="spawn"),
        scene("dimetrodon", px=740, mode="jump"),
        scene("pufferfish", 10, mode="burst"),
        scene("pufferfish", 10, mode="no_burst"),
        scene("chaser", 60, mode="pair"),
        scene("chaser", 60, x=2000, px=2200, py=640, mode="wall"),
    ]


COLLISIONS = {"chaser_pair", "chaser_wall"}
# 2048 像素处 binary32 的间隔为 2^-12，允许四个间隔覆盖三角函数和积分舍入。
PIXEL = 4 * 2**-12


@pytest.fixture(scope="module")
def oracle(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("enemy-motion")
    inputs, trace, exe = tmp / "cases.json", tmp / "engine.jsonl", tmp / "dump"
    scenarios = cases()
    inputs.write_text(json.dumps(scenarios))
    prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
    engine = subprocess.run(
        [*prefix, GODOT, "--path", GAME, "--disable-render-loop", "--fixed-fps", "60",
         "--no-window", "--disable-audio", "--script", ORACLE / "enemy_motion.gd"],
        env=dict(os.environ, BROTATO_ORACLE_IN=str(inputs), BROTATO_ORACLE_OUT=str(trace)),
        text=True, capture_output=True, timeout=180,
    )
    assert engine.returncode == 0, engine.stderr[-2000:]
    errors = [part.splitlines()[:2] for part in engine.stderr.split("SCRIPT ERROR:")[1:]]
    assert all("platforms/steam.gd:" in "\n".join(lines) for lines in errors), errors[:20]
    godot = map(json.loads, trace.read_text().splitlines())
    assert next(godot) == ["0a9011743f8b62e5f4505fd17ca61fc3621394ef", 2048, 1536]
    subprocess.run(
        [os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off",
         "-I.", "-Iocean/brotato", "-o", exe, ORACLE / "enemy_motion_dump.cpp", "-lm"],
        cwd=ROOT, check=True, timeout=900,
    )
    fields = "kind mode frames x y px py speed cd".split()
    data = "".join(" ".join(str(c[k]) for k in fields) + "\n" for c in scenarios)
    output = subprocess.check_output([exe], text=True, input=data, timeout=120)
    (tmp / "sim.jsonl").write_text(output)
    dump = map(json.loads, output.splitlines())
    result = {}
    for c in scenarios:
        name, movement, attack = next(godot)
        assert name == c["name"] and name not in result
        frames = []
        for frame in range(1, c["frames"] + 1):
            expected = next(godot)
            events, rng, *state, facing, separation = next(dump)
            assert expected[0] == state[0] == frame
            frames.append((expected, state + [events, rng, facing, separation]))
        result[name] = Path(movement).stem, Path(attack).stem, frames
    assert next(godot, None) is None
    assert next(dump, None) is None
    return result


def test_enemy_motion_coverage(oracle):
    tree = ast.parse((ROOT / "ocean/brotato/extract_movement.py").read_text())
    stems = next({key.value for key in node.value.keys} for node in tree.body
                 if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") == "BY_STEM")
    assert {m for m, _, _ in oracle.values()} == stems
    assert {a for _, a, _ in oracle.values()} == {
        "attack_behavior", "charging_attack_behavior", "jump_attack_behavior",
        "shooting_attack_behavior", "spawning_attack_behavior",
    }
    for name, event in [
        ("spitter_fire", "bullet"), ("horned_spitter_spread", "bullet"), ("anemone_ring", "bullet"),
        ("bat_pillars", "bullet"), ("colossus_pillars", "bullet"), ("pufferfish_burst", "bullet"),
        ("diplocaulus_summon", "spawn"), ("alamosaurus_spawn", "spawn"),
        ("charger_dash", "charge"), ("predator_dash", "unlock"), ("dimetrodon_jump", "land"),
    ]:
        assert any(e[0] == event for r, _ in oracle[name][2] for e in r[8]), name
    for name in ("pufferfish_no_burst", "spitter_outside", "charger_outside"):
        assert not any(r[8] for r, _ in oracle[name][2]), name


def test_enemy_motion_frames(oracle):
    for name, (_, _, frames) in oracle.items():
        if name in COLLISIONS:
            continue
        for godot, sim in frames:
            frame = name, godot[0]
            assert sim[1:5] == pytest.approx(godot[1:5], abs=PIXEL), frame
            assert sim[5:7] == pytest.approx(godot[5:7], abs=1e-5), frame
            assert sim[7] == pytest.approx(godot[7], abs=2**-13), frame
            assert sim[10] == godot[10], frame


def test_enemy_attack_events(oracle):
    for name, (_, _, frames) in oracle.items():
        for godot, sim in frames:
            frame = name, godot[0]
            assert [e[0] for e in godot[8]] == [e[0] for e in sim[8]], frame
            for expected, actual in zip(godot[8], sim[8], strict=True):
                if expected[0] == "bullet":
                    assert actual[1:5] == pytest.approx(expected[1:5], abs=PIXEL), frame
                    assert actual[5] == expected[5], frame
                elif expected[0] == "spawn":
                    assert actual[1] == expected[1], frame
                    assert actual[2:] == pytest.approx(expected[2:], abs=PIXEL), frame
                else:
                    assert expected == actual, frame


def test_enemy_motion_rng_order(oracle):
    for name, (_, _, frames) in oracle.items():
        for godot, sim in frames:
            assert godot[9] == sim[9], (name, godot[0])


def test_enemy_collision_traces(oracle):
    report = ROOT / "build/oracle/enemy_motion.txt"
    report.parent.mkdir(parents=True, exist_ok=True)
    lines = []
    for name in sorted(COLLISIONS):
        frames = oracle[name][2]
        error = max(abs(g[j] - s[j]) for g, s in frames for j in (1, 2))
        j = 11 if name == "chaser_pair" else 1
        gd, sim = (r[j] for r in frames[-1])
        metric = "两敌间距" if name == "chaser_pair" else "敌人横坐标"
        lines.append(f"{name} 最大坐标偏差 {error:.6f} px，末帧{metric} Godot {gd:.6f} px，sim {sim:.6f} px")
        if name == "chaser_pair":
            assert min(gd, sim) > (12**2 + 3**2)**0.5
        else:
            assert 2000 < min(gd, sim) <= max(gd, sim) < 2048
        assert abs(gd - sim) < 2, lines
    report.write_text("\n".join(lines) + "\n")
