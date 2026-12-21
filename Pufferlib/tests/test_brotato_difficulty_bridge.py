"""Integration tests for multi-difficulty roster support in the real-game bridge."""
from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[1]
BRIDGE_DIR = ROOT / "ocean" / "brotato" / "bridge"
if str(BRIDGE_DIR) not in sys.path:
    sys.path.insert(0, str(BRIDGE_DIR))

import eval_game  # noqa: E402


def test_resolve_eval_difficulties_single_list_all_and_invalid():
    assert eval_game.resolve_eval_difficulties(SimpleNamespace(danger=6, difficulties="")) == [6]
    assert eval_game.resolve_eval_difficulties(SimpleNamespace(danger=5, difficulties="0,3,6")) == [0, 3, 6]
    assert eval_game.resolve_eval_difficulties(SimpleNamespace(danger=5, difficulties="all")) == [0, 1, 2, 3, 4, 5, 6]
    with pytest.raises(eval_game.EvalError):
        eval_game.resolve_eval_difficulties(SimpleNamespace(danger=5, difficulties="0,7"))
    with pytest.raises(eval_game.EvalError):
        eval_game.resolve_eval_difficulties(SimpleNamespace(danger=5, difficulties="0,abc"))


def test_eval_game_sim_multi_difficulty_assignment_and_grouped_json(tmp_path: Path):
    out_json = tmp_path / "eval_multi_diff.json"
    run_root = tmp_path / "eval_root"
    rc = eval_game.main([
        "--sim-only",
        "--seeds", "1,2,3,4,5,6",
        "--difficulties", "0,3,6",
        "--max-seconds", "1",
        "--run-root", str(run_root),
        "--json", str(out_json),
        "--quiet",
    ])
    assert rc == 0
    data = json.loads(out_json.read_text(encoding="utf-8"))
    assert data["difficulties"] == [0, 3, 6]
    sim_rows = data["sim"]
    assert len(sim_rows) == 6
    assert [r["danger"] for r in sim_rows] == [0, 3, 6, 0, 3, 6]
    assert set(data["sim_by_difficulty"].keys()) == {"d0", "d3", "d6"}
    for key in ("d0", "d3", "d6"):
        assert data["sim_by_difficulty"][key]["episodes"] == 2


def test_bridge_gdscript_syntax_and_rl_cfg_difficulties(tmp_path: Path):
    chk = subprocess.run(
        ["bash", "ocean/brotato/bridge/check_gdscript.sh"],
        cwd=ROOT,
        capture_output=True,
        text=True,
    )
    assert chk.returncode == 0, chk.stdout + chk.stderr

    godot = os.environ.get("BROTATO_TEST_ENGINE") or os.environ.get("BROTATO_GODOT")
    if not godot or not Path(godot).is_file():
        return

    # Run a minimal Godot SceneTree script directly against rl_cfg.gd (no mock).
    rl_cfg_path = BRIDGE_DIR / "mod" / "res" / "mods-unpacked" / "rlbridge-headlessrl" / "rl_cfg.gd"
    probe_gd = tmp_path / "probe_rl_cfg.gd"
    probe_gd.write_text(
        f'extends SceneTree\n'
        f'func _init():\n'
        f'\tvar cfg_cls = load("{rl_cfg_path.as_posix()}")\n'
        f'\tvar cfg = cfg_cls.from_env()\n'
        f'\tprint("PROBE_DANGER=" + str(cfg["danger"]) + " LIST=" + str(cfg["difficulties_list"]))\n'
        f'\tquit(0)\n',
        encoding="utf-8",
    )

    def run_probe(extra_env: dict[str, str]) -> str:
        env = {k: v for k, v in os.environ.items() if not k.startswith("BROTATO_RL_")}
        env.update(extra_env)
        p = subprocess.run(
            [godot, "--no-window", "--script", str(probe_gd)],
            cwd=tmp_path,
            env=env,
            capture_output=True,
            text=True,
            timeout=30,
        )
        assert p.returncode == 0, p.stdout + p.stderr
        return p.stdout

    expected = [0, 3, 6, 0, 3, 6]
    for idx, want in enumerate(expected):
        out = run_probe({
            "BROTATO_RL_DIFFICULTIES": "0,3,6",
            "BROTATO_RL_ENV_INDEX": str(idx),
            "BROTATO_RL_DANGER": "5",
        })
        assert f"PROBE_DANGER={want} LIST=[0, 3, 6]" in out, out

    out_fallback = run_probe({"BROTATO_RL_DANGER": "4", "BROTATO_RL_ENV_INDEX": "2"})
    assert "PROBE_DANGER=4 LIST=[]" in out_fallback, out_fallback
