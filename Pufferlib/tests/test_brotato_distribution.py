import json
import os
from pathlib import Path
import subprocess
import sys

import numpy as np
import pytest

TESTS = Path(__file__).resolve().parent
BRIDGE = TESTS.parent / "ocean/brotato/bridge"
sys.path.insert(0, str(BRIDGE))
from compare_distribution import compile_sim, method_lines, simulate
from character_distribution import ROSTER
from character_stats import holm, paired_p
from distribution_stats import Comparison
from eval_game import MIN_GAME_MEMORY_KIB, available_kib, game_parallel
from wave_distribution import reach_comparison, reach_interval, wave_data


def recorded():
    # Godot 3.7-dev1、v1.2.0.7 的 full_v6 摘要，危险 6，种子 101 至 108。
    rows = (TESTS / "brotato_distribution_game.jsonl").read_text().splitlines()
    return [json.loads(row) for row in rows]


def test_recorded_death_and_shop():
    data = [r["game"] for r in recorded()]
    early = [r for r in data if not r["items"]]
    late = [r for r in data if r["items"]]
    comparison = Comparison(list(zip(early, late, strict=True)), 4095, 609)
    same_ratio = [{"game": a, "sim": b} for a, b in comparison.pairs]
    assert reach_interval(same_ratio, 4096) == (1, 1, 0)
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
    reached, completed, seconds = reach_comparison(records, 255)
    assert reached.game == 1.5
    assert completed.game == completed.sim == 0
    assert seconds.game == pytest.approx(11061 / 480)
    assert rows[-2].sizes[0] == 16
    assert "100.00%" in rows[-2].detail
    assert records[1]["sim"]["events"] == [[12, 1, ""], [15, 0, "elite_croco"], [17, 0, "elite_butcher"]]
    assert "当前最小可检出差距" in "\n".join(method_lines(comparison))
    with pytest.raises(ValueError, match="未死亡"):
        simulate(exe, 101, 60, False)
    # Godot 3.7-dev1，第 11 波直接开局，种子 103 的实际 enemy_id 为 butcher。
    assert simulate(exe, 103, 240, True)["waves"]["11"]["elite_butcher"] == 1
    assert not any(k.startswith("elite_") for k in simulate(exe, 102, 240, True)["waves"]["11"])
    completed = 0
    for seed in (101, 102):
        episode = json.loads(subprocess.check_output([str(exe), str(seed), "126000", "1", "30", "1"]))
        waves = wave_data(episode, 30)
        assert all(w["invulnerable"] == 1 for w in waves)
        assert all(w["ticks"] == w["duration"]*60-1 for w in waves)
        # zone_1_crash/012/group_3.tres:9–11 与 d2_group_1.tres:8–15,21–23,31。
        assert waves[11]["composition"]["bruiser"] == 9 * 2 + 6
        assert waves[15]["projectiles"] > 0
        assert [waves[w-1]["duration"] for w in (1, 20, 21)] == [20, 90, 60]
        assert [waves[w-1]["bosses"] for w in (10, 20)] == [0, 2]
        assert waves[19]["stats"]["boss_wizard"][3:] == [35100, 47]
        assert waves[20]["factor"] == pytest.approx(0.02)
        # player.gd:1368–1388，酸液仍可致死，逐波统计应排除死亡当波。
        if episode["dead"]:
            assert episode["damage"] > 0
            assert len(waves) == len(episode["by_wave"]) - 1
            continue
        completed += 1
        # boss.gd:44–54，invoker_stats.tres:9–14，run_data.gd:1396–1403。
        assert len(waves) == 30
        assert waves[29]["duration"] == 60 and waves[29]["bosses"] == 2
        assert waves[29]["stats"]["boss_wizard"][3:] == [204330, 150]
        assert waves[29]["factor"] == pytest.approx(1.1)
        with pytest.raises(ValueError, match="未完整覆盖"):
            wave_data(episode, 31)
    assert completed >= 1


def test_paired_materials():
    # Godot 3.7-dev1 与 ba8d397，Time Shifter 第 11 波，种子 702–747，步长 3。
    game = [9, 0, 102, 0, 12, 0, 0, 16, 12, 11, 191, 0, 8, 8, 16, 0]
    sim = [33, 20, 219, 0, 42, 2, 8, 32, 15, 7, 225, 24, 26, 61, 2, 2]
    diff = [s - g for s, g in zip(sim, game, strict=True)]
    assert paired_p(diff) == 164 / 65536
    assert paired_p([0]) == 1
    rows = [{"p": paired_p(x)} for x in (diff[:8], diff, diff[8:])]
    holm(rows, "adjusted")
    assert rows[1]["adjusted"] == 3 * 164 / 65536
    assert rows[0]["adjusted"] == 2 * (2 / 128)
    assert rows[2]["adjusted"] >= rows[0]["adjusted"]


def test_character_distribution(tmp_path):
    exe = compile_sim(tmp_path)
    results = {}
    for index, (character, weapon) in enumerate(ROSTER.items()):
        seed = 601 + index
        if index >= 24:
            seed = 1601 + index - 24
        elif index >= 8:
            seed = 801 + index - 8
        data = subprocess.check_output([str(exe), str(seed), "12000", "1", "3", "0", character, weapon])
        results[character] = wave_data(json.loads(data), 3)
    # v1.2.0.7、Godot 3.7-dev1，危险 6 无尽无敌脚本，种子 601–608 的战斗观测与逐波摘要。
    assert [w["steals"] for w in results["gangster"]] == [1, 1, 0]
    assert all(w["structures"] == 1 for w in results["engineer"])
    assert results["arsonist"][0]["burning"] > 0
    assert all(w["pets"] == 2 and w["weapon_damage"] == 0 for w in results["beast_master"])
    assert [w["evolution"] for w in results["mad_scientist"]] == [0, 2, 4]
    # Godot 种子 605，enemy_respawned 时第 2 波 chaser 为 93/31，第 3 波 baby_alien 为 594/54。
    for index, kind, hp, damage in [(1, "chaser", 3, 3), (2, "baby_alien", 11, 4)]:
        count, health_sum, damage_sum, first_hp, first_damage = results["mad_scientist"][index]["stats"][kind]
        assert (health_sum, damage_sum, first_hp, first_damage) == (count * hp, count * damage, hp, damage)
    assert all(w["direct_damage"] > 0 and w["hits"] == w["damage_taken"] == 0 for w in results["engineer"])
    assert [w["mapped"] for w in results["time_shifter"]] == [1, 2, 6]
    assert results["droid"][0]["parts"] == 0 and results["droid"][1]["parts"] == 1
    assert results["brawler"][0]["weapon_range"] == 125
    assert results["brawler"][0]["weapon_damage"] == 8
    # Godot 3.7-dev1，种子 801–816 首波观测。810 的 LoseHealthTimer 每秒扣血一次。
    assert results["builder"][0]["structures"] == results["farmer"][0]["structures"] == 1
    assert results["technomage"][0]["structures"] == 2
    assert all(w["direct_damage"] == 0 and w["burn_frames"] > 0 for w in results["mage"])
    assert results["knight"][0]["weapon_damage"] == 49
    assert results["ogre"][0]["attack_speed"] == -50
    assert results["doctor"][0]["attack_speed"] == -100
    assert results["ghost"][0]["weapon_range"] == 170
    assert results["one_arm"][0]["attack_speed"] == 200
    assert [w["hits"] for w in results["sick"]] == [20, 25, 30]
    assert [w["damage_taken"] for w in results["sick"]] == [20, 25, 30]
    # Godot 3.7-dev1，种子 1601–1620 的首波战斗观测及 1607 的商店退出记录。
    assert results["sailor"][0]["weapon_damage"] == 25
    assert [w["weapon_damage"] for w in results["arms_dealer"]] == [12, 0, 0]
    assert results["buccaneer"][0]["attack_speed"] == -100
    assert results["curious"][0]["weapon_range"] == 410
    assert results["renegade"][0]["weapon_damage"] == 3
    for character in ("baby", "cyborg", "druid", "glutton"):
        assert results[character][0]["structures"] == 1
    # Godot 3.7-dev1，种子 701，Engineer 第 1 波，unit.gd:476–490 的 took_damage 含过量伤害。
    first = json.loads(subprocess.check_output(
        [str(exe), "701", "12000", "1", "1", "0", "engineer", "weapon_wrench_1"]))
    assert wave_data(first, 1)[0]["direct_damage"] == 312
    first["by_wave"]["1"]["damage_taken"] += 1
    with pytest.raises(ValueError, match="逐波受伤量"):
        wave_data(first, 1)
    for character, weapon in (("bad_character", "none"), ("engineer", "bad_weapon")):
        assert subprocess.run([str(exe), "601", "12000", "1", "3", "0", character, weapon]).returncode == 2


def test_focused_distribution(tmp_path):
    exe = tmp_path / "focused"
    subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++17", "-O1", "-Wno-comment",
                    "-ffp-contract=off", str(BRIDGE / "focused_distribution.cpp"), "-o", str(exe)], check=True)
    rows = [json.loads(line) for line in subprocess.check_output([str(exe), "1"]).splitlines()]
    # Godot 3.7-dev1，focused_distribution.gd，ZoneService.get_wave_data(0, 30)，种子 1。
    assert rows[0]["groups"] == [
        [1, 0, 266, 7, "horned_charger", 2, 3], [9, 0, 260, 8, "infected_slasher_egg", 2, 4],
        [17, 1, -1, 7, "corrupted_buffer", 2, 3], [26, 1, 251, 8, "lamprey", 2, 4],
        [34, 1, -1, 7, "corrupted_buffer", 2, 4], [42, 1, 282, 7, "corrupted_buffer", 2, 3],
    ]
    assert rows[0]["next"] == 2793082312
    # Main.spawn_loot，每种条件抽取 4096 个独立种子。树木固定掉落 3 个材料。
    values = {(9, 0): 3512, (9, 1): 2293, (10, 0): 3498, (10, 1): 2270}
    loot = [r for r in rows if r["case"] == "loot"]
    assert len(loot) == 32
    for r in loot:
        assert r["value"] == (4096 * 3 if r["tree"] else values[r["wave"], r["horde"]])
    assert {"case": "harvest", "tree": 5, "gold": 10, "materials": 0, "bonus": 0} in rows
    shots = {r["id"]: r for r in rows if r["case"] == "shot"}
    # mom.gd:11–15，mom.tscn:112–127，第 25 秒开始随召唤额外发射单枚斩击弹。
    late = [t for t in shots["mom"]["added"] if t > 25 * 60]
    assert late and len(late) == len(set(late))
    assert set(shots["mom"]["life"]) == {38}
    assert set(shots["spitter"]["life"]) == {142}
    # predator.tscn:51–87 与 enemy.gd:309–310。第 45 秒保留蓄力，余下 15 秒有 7 轮齐射。
    assert 2700 < shots["predator"]["added"][0] <= 2700 + 48
    assert shots["predator"]["count"] == 7 * 16
    # v1.2.0.7 的 Main.spawn_consumables、spawn_evolution_fruit 与花园真实场景，种子 600000 至 632767。
    env = dict(os.environ, BROTATO_ORACLE_DROPS=str(BRIDGE / "drop_cases.txt"))
    sources = {x["case"]: x["counts"] for x in map(json.loads, subprocess.check_output(
        [str(exe), "32768"], env=env).splitlines())}
    assert sources["tree 6 6 1 0 1 0 0 0"] == {"consumable_fruit": 29421, "consumable_item_box": 3347}
    assert sources["chaser 6 6 1 0 0 0 1 0"] == {"consumable_fruit": 928, "consumable_item_box": 19}
    assert sources["garden 6 6 1 15 0 0 4 33"] == {"consumable_poisoned_fruit": 10784, "consumable_fruit": 21984}
    assert sources["evolution 30 6 1 0 0 0 0 0"] == {"meca_consumable_fruit": 338, "mutant_consumable_fruit": 290}
    assert sources["invoker 20 6 1 0 1 0 0 0"] == {"consumable_legendary_item_box": 32768}
    assert sources["mom 12 6 1 0 1 0 0 0"] == {"consumable_legendary_item_box": 32768}
    env = dict(os.environ, BROTATO_ORACLE_WAVE="20")
    wave20 = [json.loads(line) for line in subprocess.check_output([str(exe), "1"], env=env).splitlines()]
    assert {x["id"] for x in wave20} == {"invoker", "predator", "mad_slasher", "dire_junkie"}
    for x in wave20:
        assert len(x["added"]) == len(x["life"]) + x["alive"]
    for ordered in ("0", "1"):
        combat = [json.loads(line) for line in subprocess.check_output([str(exe), "1", ordered]).splitlines()]
        assert [r["wave"] for r in combat] == [9, 10]
        assert all(0 < r["hits"] <= r["shots"] and r["ordered"] == int(ordered) for r in combat)


def test_game_admission():
    assert [game_parallel(k) for k in (1, 6, 7, 18)] == [1, 6, 6, 6]
    with pytest.raises(ValueError):
        game_parallel(0)
    assert MIN_GAME_MEMORY_KIB == 12 * 1024**2
    if sys.platform.startswith("linux"):
        assert available_kib(Path("/proc/meminfo")) > 0


def test_script_driver_danger(tmp_path):
    path = tmp_path / "sim.json"
    expected_obs = json.loads((BRIDGE / "state_contract.json").read_text())["observation"]["size"]
    subprocess.run([sys.executable, str(BRIDGE / "eval_game.py"), "--sim-only", "--danger", "6",
                    "--endless", "--action-source", "script", "--run-root", str(tmp_path),
                    "--seeds", "101,102", "--json", str(path), "--max-seconds", "1"], check=True)
    for row in json.loads(path.read_text())["sim"]:
        assert row["status"] == "ok"
        assert row["danger"] == 6
        assert row["sim_obs_size"] == expected_obs
        assert row["waves_reached"] == 1
