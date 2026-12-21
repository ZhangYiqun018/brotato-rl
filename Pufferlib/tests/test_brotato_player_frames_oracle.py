import json
import math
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


def scenarios():
    result = []

    def scene(name, mode, frames, character="demon", weapon="-", speed=0, attack=0,
              reach=0, pierce=0, bounce=0, pickup=0, distance=0, injury=0):
        result.append(dict(name=name, mode=mode, frames=frames, character="character_" + character,
                           weapon=weapon, speed=speed, attack=attack, reach=reach, pierce=pierce,
                           bounce=bounce, pickup=pickup, distance=distance, injury=injury))

    for kind, ch, first in [
        ("hatchet", "one_arm", 1), ("wrench", "demon", 1),
        ("fist", "brawler", 1), ("spear", "demon", 1),
        ("smg", "one_arm", 1), ("revolver", "ranger", 1),
        ("double_barrel_shotgun", "ranger", 1), ("combat_shotgun", "demon", 2),
        ("pistol", "ranger", 1), ("laser_gun", "demon", 1),
        ("slingshot", "demon", 1), ("shuriken", "ranger", 1),
        ("shredder", "one_arm", 1), ("rocket_launcher", "ranger", 2),
        ("lightning_shiv", "demon", 1), ("dextroyer", "one_arm", 4),
        ("whip", "demon", 1), ("flail", "brawler", 1),
    ]:
        for tier in range(first, 5):
            name = f"{kind}_{tier}"
            scene(name, "weapon", 120, ch, "weapon_" + name, attack=40 if tier % 2 == 0 else 0,
                  reach=75 if tier > 2 else 0, pierce=int(tier == 3),
                  bounce=int(tier == 4 or kind == "shuriken"))

    for kind in ("pistol", "spear", "whip"):
        scene(kind + "_edge", "edge", 18, weapon=f"weapon_{kind}_1")
    for kind in ("hatchet", "pistol"):
        scene(kind + "_start", "start", 120, weapon=f"weapon_{kind}_1")
    # gap: weapon.gd:267 同帧进入 Range 的等距敌人依赖物理服务器回调顺序，sim 按槽位。
    # 分帧入场固定先后次序，以便严格比较等距目标。
    for kind in ("spear", "pistol"):
        scene(kind + "_tie", "tie", 96, weapon=f"weapon_{kind}_1")
    scene("run", "move", 80)
    scene("speed", "move", 80, speed=30)
    scene("petrol", "move", 80, speed=20, distance=1)
    for item in ("gold", "fruit"):
        for mode, bonus, distance in [("inside", 0, 150), ("outside", 0, 180),
                                      ("bonus", 50, 180), ("floor", -95, 60)]:
            scene(item + "_" + mode, item, 48, pickup=bonus, distance=distance, injury=3)
    scene("full", "fruit", 48, distance=120)
    for dmg in (1, 2, 4):
        scene(f"damage_{dmg}", "hurt", 64, injury=dmg)
    return result

# 2048 像素处 binary32 间隔为 2^-12，覆盖坐标变换和弹速向量求模的两次舍入。
PIXEL = 2 * 2**-12
# JSON.print 输出六位小数，角度还经历一次 Vector2.angle()。
ANGLE = 2e-6
FIELDS = "mode character weapon frames speed attack reach pierce bounce pickup distance injury".split()


@pytest.fixture(scope="module")
def traces(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("player-frames")
    inputs, trace, exe = tmp / "cases.json", tmp / "engine.jsonl", tmp / "dump"
    cases = scenarios()
    inputs.write_text(json.dumps(cases))
    prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
    engine = subprocess.run(
        [*prefix, GODOT, "--path", GAME, "--disable-render-loop", "--fixed-fps", "60",
         "--no-window", "--disable-audio", "--script", ORACLE / "player_frames.gd"],
        env=dict(os.environ, BROTATO_ORACLE_IN=str(inputs), BROTATO_ORACLE_OUT=str(trace)),
        text=True, capture_output=True, timeout=180,
    )
    assert engine.returncode == 0, engine.stderr[-2000:]
    errors = [part.splitlines()[:2] for part in engine.stderr.split("SCRIPT ERROR:")[1:]]
    assert all("platforms/steam.gd:" in "\n".join(lines) for lines in errors), errors[:20]
    godot = map(json.loads, trace.read_text().splitlines())
    assert next(godot) == "0a9011743f8b62e5f4505fd17ca61fc3621394ef"
    subprocess.run(
        [os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off",
         "-I.", "-Iocean/brotato", "-o", exe, ORACLE / "player_frames_dump.cpp", "-lm"],
        cwd=ROOT, check=True, timeout=900,
    )
    data = "".join(" ".join(str(c[k]) for k in FIELDS) + "\n" for c in cases)
    output = subprocess.check_output([exe], text=True, input=data, timeout=120)
    (tmp / "sim.jsonl").write_text(output)
    sim = map(json.loads, output.splitlines())
    result = {}
    for c in cases:
        name = next(godot)
        assert name == c["name"] and name not in result
        frames = []
        for i in range(1, c["frames"] + 1):
            a, b = next(godot), next(sim)
            assert len(a) == len(b) == 12 and a[0] == b[0] == i, (name, i)
            frames.append((a, b))
        result[name] = frames
    assert next(godot, None) is None and next(sim, None) is None
    return result


def test_player_movement_and_iframes(traces):
    for name, frames in traces.items():
        for a, b in frames:
            assert a[1:5] == pytest.approx(b[1:5], abs=PIXEL), (name, a[0])
            assert a[5:7] == b[5:7], (name, a[0])
    for name in ("run", "speed", "petrol"):
        assert any(a[3] and a[4] for a, _ in traces[name])
        assert traces[name][-1][0][3:5] == [0, 0]
    for dmg in (1, 2, 4):
        rows = [a for a, _ in traces[f"damage_{dmg}"]]
        assert rows[1][5] > 0 and rows[1][6] == rows[3][6] < rows[0][6]
        assert rows[-1][5] == 0 and rows[-1][6] < rows[1][6]


def test_player_pickup_frames(traces):
    for name, frames in traces.items():
        for a, b in frames:
            assert a[7][:3] == b[7][:3], (name, a[0])
            assert a[7][3:5] == pytest.approx(b[7][3:5], abs=PIXEL), (name, a[0])
            assert a[7][5:] == b[7][5:], (name, a[0])
    for item in ("gold", "fruit"):
        for mode in ("inside", "bonus"):
            rows = traces[f"{item}_{mode}"]
            assert any(a[7][1] and a[7][5] > rows[0][0][7][5] for a, _ in rows)
            assert rows[-1][0][7][2]
        for mode in ("outside", "floor"):
            assert not any(any(a[7][1:3]) for a, _ in traces[f"{item}_{mode}"])
    assert not any(any(a[7][1:3]) for a, _ in traces["full"])


def test_weapon_target_cooldown_and_pose(traces):
    for name, frames in traces.items():
        for a, b in frames:
            expected, actual = a[8], b[8]
            frame = name, a[0]
            assert len(expected) == len(actual), frame
            if not expected:
                continue
            assert expected[:4] == actual[:4], frame
            assert expected[4] == pytest.approx(actual[4], abs=2**-15), frame
            assert expected[5:7] == pytest.approx(actual[5:7], abs=ANGLE), frame
            assert expected[7] == pytest.approx(actual[7], abs=PIXEL), frame
            if expected[7]:
                assert expected[7][2] == pytest.approx(actual[7][2], abs=ANGLE), frame
            assert expected[8:] == actual[8:], frame
            assert a[11] == b[11], frame


def test_weapon_projectile_events(traces):
    for name, frames in traces.items():
        for a, b in frames:
            frame = name, a[0]
            assert len(a[9]) == len(b[9]), frame
            for shot, actual in zip(a[9], b[9], strict=True):
                assert shot[:4] == pytest.approx(actual[:4], abs=PIXEL), frame
                assert shot[2] == pytest.approx(actual[2], abs=ANGLE), frame
                assert shot[4:6] == actual[4:6], frame
                assert shot[6] == pytest.approx(actual[6], abs=1e-6), frame
                assert shot[7:8] == pytest.approx(actual[7:8], abs=ANGLE), frame
                assert shot[8:] == actual[8:], frame


def test_player_rng_order(traces):
    for name, frames in traces.items():
        for a, b in frames:
            assert a[10] == b[10], (name, a[0])


def test_player_frame_coverage(traces):
    for c in scenarios():
        if c["weapon"] == "-":
            continue
        name = c["name"]
        rows = [a for a, _ in traces[name]]
        assert rows[-1][8][1] > 0, name
        if c["mode"] == "tie":
            assert all(a[8][0] == 0 for a in rows)
        if c["mode"] == "edge":
            assert rows[7][8][1] == 0 and rows[8][8][1] == 1, name
            continue
        if rows[0][8][7]:
            assert any(a[8][3] for a in rows) and any(not a[8][3] for a in rows), name
        shots = [p for a in rows for p in a[9]]
        if not rows[0][8][7] or name.startswith(("lightning_shiv", "dextroyer")):
            assert shots, name
        if "shotgun" in name:
            assert any(len({p[2] for p in a[9]}) > 1 for a in rows), name
        if name.startswith(("pistol", "laser_gun")):
            assert any(p[4] > 0 for p in shots), name
        if name.startswith(("shredder", "rocket_launcher")):
            assert all(p[6] > 0 for p in shots), name
        if name.startswith(("shuriken", "slingshot")):
            assert all(p[5] > 0 and p[8] == p[5] - 1 for p in shots), name
    assert traces["whip_1"][0][0][8][0] == 2
    assert traces["pistol_1"][0][0][8][0] == 0
    assert {a[8][0] for a, _ in traces["smg_1"]} == {0, 1}


def random_targets(frames, side, bounce):
    events = []
    for index, pair in enumerate(frames):
        for shot in pair[side][9]:
            # unit.gd:730-741 的子弹在下一帧加入场景，发射角取命中帧的目标位置。
            source = frames[index if bounce else index - 1][side]
            angle = shot[7] if bounce else shot[2]
            targets = [j for j, (x, y) in enumerate(source[11])
                       if j != source[8][0] and
                       abs(math.remainder(math.atan2(y - shot[1], x - shot[0]) - angle, math.tau)) < ANGLE]
            assert len(targets) == 1, (pair[side][0], shot, source[11])
            events.append((pair[side][0], targets[0]))
    return events


def test_random_projectile_targets(traces):
    for name, frames in traces.items():
        bounce = name.startswith(("slingshot", "shuriken"))
        if bounce or name.startswith(("lightning_shiv", "dextroyer")):
            targets = random_targets(frames, 0, bounce)
            assert targets and targets == random_targets(frames, 1, bounce), name
