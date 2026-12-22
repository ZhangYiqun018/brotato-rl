import itertools
import json
import os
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


@pytest.fixture(scope="module")
def schedules(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("schedule")
    source, trace, exe = tmp / "inputs", tmp / "trace", tmp / "dump"
    characters = ("well_rounded", "jack", "gangster", "ogre", "veteran")
    cases = list(itertools.product(characters, range(3), (1, 2, 4, 5, 6), range(3), (1, 17, 29, 4711)))
    inputs = "".join(" ".join(map(str, row)) + "\n" for row in cases)
    source.write_text(inputs)
    prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
    engine = subprocess.run(
        [*prefix, GODOT, "--path", GAME, "--no-window", "--disable-audio", "--script", ORACLE / "schedule.gd"],
        env=dict(os.environ, XDG_DATA_HOME=str(tmp / "data"), BROTATO_ORACLE_IN=str(source), BROTATO_ORACLE_OUT=str(trace)),
        capture_output=True, text=True, timeout=300,
    )
    assert engine.returncode == 0, engine.stderr[-2000:]
    errors = [part.splitlines()[:2] for part in engine.stderr.split("SCRIPT ERROR:")[1:]]
    unexpected = [lines for lines in errors if "platforms/steam.gd:" not in "\n".join(lines)]
    assert not unexpected, unexpected[:3]
    (version, dlcs), *rows = map(json.loads, trace.read_text().splitlines())
    assert version == "0a9011743f8b62e5f4505fd17ca61fc3621394ef"
    assert sorted(dlcs) == ["abyssal_terrors", "primal_dread"]
    subprocess.run([os.getenv("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato",
                    "-o", exe, ORACLE / "schedule_dump.cpp", "-lm"], cwd=ROOT, check=True, timeout=600)
    sim = subprocess.check_output([exe], input=inputs, text=True, timeout=120)
    return list(zip(cases, rows, map(json.loads, sim.splitlines()), strict=True))


@pytest.mark.parametrize("field", ("elites", "nightmare", "bosses", "rng"))
def test_schedule_matches_engine(schedules, field):
    assert len(schedules) == 900
    errors = [(case, godot[field], sim[field]) for case, godot, sim in schedules if godot[field] != sim[field]]
    assert not errors, (len(errors), errors[:3])
