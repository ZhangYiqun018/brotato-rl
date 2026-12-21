import json
from pathlib import Path
import subprocess
import sys

import numpy as np
import pytest

TESTS = Path(__file__).resolve().parent
BRIDGE = TESTS.parent / "ocean/brotato/bridge"
sys.path.insert(0, str(BRIDGE))
from compare_distribution import compile_sim, method_lines, simulate
from distribution_stats import Comparison


def recorded():
    # Godot 3.7-dev1、v1.2.0.7 的 full_v6 摘要，危险 6，种子 101 至 108。
    rows = (TESTS / "brotato_distribution_game.jsonl").read_text().splitlines()
    return [json.loads(row) for row in rows]


def test_recorded_death_and_shop():
    data = [r["game"] for r in recorded()]
    early = [r for r in data if not r["items"]]
    late = [r for r in data if r["items"]]
    comparison = Comparison(list(zip(early, late, strict=True)), 4095, 609)
    result = comparison.compute()
    wave, life = result[:2]
    assert (wave.game, wave.sim, wave.gap, wave.statistic) == (1, 2, 1, 8)
    assert life.statistic == 1
    assert wave.p == life.p == pytest.approx(2/16, abs=0.02)
    assert result[-2].sizes == (0, 16)
    assert result[-2].detail == "一侧无样本"
    assert comparison.rates[0].game == 0
    assert comparison.rates[1].game == 1 / 4
    assert comparison.rates[1].sim == 2 / 4
    assert comparison.power[0].required == 0
    assert comparison.power[1].required > 0
    assert comparison.power[1].mde == pytest.approx(
        2.801585 * np.std([1759 - 779, 1682 - 1196, 2033 - 1101, 1848 - 663], ddof=1)
        / (2 * np.mean([779, 1196, 1101, 663])), rel=1e-5)


def test_real_core_against_recording(tmp_path):
    records = recorded()
    exe = compile_sim(tmp_path)
    for row in records:
        row["sim"] = simulate(exe, row["seed"], 14400, False)
        assert row["sim"]["waves"]["1"]["baby_alien"] > 0
        assert row["sim"]["damage"] >= 10
    comparison = Comparison([(r["game"], r["sim"]) for r in records], 255, 609)
    rows = comparison.compute()
    assert rows[0].game == 1.5
    assert rows[1].game == pytest.approx(11061 / 480)
    assert rows[2].game == 154 / 8
    assert rows[3].game == 5 / 8
    assert rows[4].game == 0
    assert rows[-2].sizes[0] == 16
    assert "100.00%" in rows[-2].detail
    assert records[1]["sim"]["events"] == [[12, 1, ""], [15, 0, "elite_croco"], [17, 0, "elite_butcher"]]
    assert "当前最小可检出差距" in "\n".join(method_lines(comparison))
    with pytest.raises(ValueError, match="未死亡"):
        simulate(exe, 101, 60, False)
    # Godot 3.7-dev1，第 11 波直接开局，种子 103 的实际 enemy_id 为 butcher。
    assert simulate(exe, 103, 240, True)["waves"]["11"]["elite_butcher"] == 1
    assert not any(k.startswith("elite_") for k in simulate(exe, 102, 240, True)["waves"]["11"])


def test_script_driver_danger(tmp_path):
    path = tmp_path / "sim.json"
    subprocess.run([sys.executable, str(BRIDGE / "eval_game.py"), "--sim-only", "--danger", "6",
                    "--endless", "--action-source", "script", "--run-root", str(tmp_path),
                    "--seeds", "101,102", "--json", str(path), "--max-seconds", "1"], check=True)
    for row in json.loads(path.read_text())["sim"]:
        assert row["status"] == "ok"
        assert row["danger"] == 6
        assert row["sim_obs_size"] == 484
        assert row["waves_reached"] == 1
