"""Opt-in tests against the actual retail-bytecode bridge, not mock movement.

Run after refreshing the bridge manifest and observation tables:
BROTATO_RUN_LIVE_TESTS=1 python -m pytest -q tests/test_brotato_live_bridge.py
BROTATO_TEST_RUN_ROOT defaults to ~/brotato_run (retail pack and companion files).
"""
import json
import math
import os
from pathlib import Path
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[1]
pytestmark = pytest.mark.skipif(
    os.environ.get("BROTATO_RUN_LIVE_TESTS") != "1",
    reason="requires the retail pack, compatible Godot engine and GDRE",
)


def _launch_env(run):
    source = Path(os.environ.get("BROTATO_TEST_RUN_ROOT", Path.home() / "brotato_run"))
    (run / "Brotato.pck").symlink_to((source / "Brotato.pck").resolve())
    env = {key: value for key, value in os.environ.items() if not key.startswith("BROTATO_")}
    for key in ("BROTATO_ENGINE", "BROTATO_GDRE", "BROTATO_EXTERNAL_ROOT"):
        if key in os.environ:
            env[key] = os.environ[key]
    env.update({
        "BROTATO_RUN_DIR": str(run),
        "BROTATO_STEAM_DATA_SRC": str(source / "steam_data.json"),
        "BROTATO_ISO_HOME": str(run / "home"),
    })
    return env


@pytest.fixture(scope="module")
def live_root(tmp_path_factory):
    # 同一模块的桥接代码相同，打包耗时与各局的运行时限分开计算。
    root = tmp_path_factory.mktemp("live_bridge")
    env = _launch_env(root)
    env["BROTATO_NO_LAUNCH"] = "1"
    subprocess.run(["bash", "ocean/brotato/bridge/run_game.sh"],
                   cwd=ROOT, env=env, check=True, timeout=300)
    return root


def run_game(live_root, tag, _timeout=75, **overrides):
    run = live_root / tag
    run.mkdir()
    (run / "Brotato.rl.pck").symlink_to(live_root / "Brotato.rl.pck")
    env = _launch_env(run)
    env.setdefault("MESA_SHADER_CACHE_DIR", str(live_root / "shader_cache"))
    env.update({
        "BROTATO_SKIP_BUILD": "1",
        "BROTATO_TAG": tag,
        "BROTATO_MAX_SECONDS": "8",
        "BROTATO_WATCHDOG": "45",
        "BROTATO_RL_SEED": "1",
        "BROTATO_RL_SAMPLE_EVERY": "1",
        "BROTATO_ACTION_SOURCE": "script",
        "BROTATO_POLICY": "0",
        "BROTATO_RL_SCRIPT_ACTIONS": "1,2,3,4,5,6,7,8,0",
        "BROTATO_RL_SCRIPT_HOLD_TICKS": "1",
    })
    env.update(overrides)
    # 慢速挂载盘的启动与逐帧写入开销只计入墙钟时限，保留相同的仿真帧数。
    extra = int(os.environ.get("BROTATO_LIVE_EXTRA_SECONDS", "0"))
    env["BROTATO_WATCHDOG"] = str(int(env["BROTATO_WATCHDOG"]) + extra)
    result = subprocess.run(
        ["bash", "ocean/brotato/bridge/run_game.sh"],
        cwd=ROOT, env=env, text=True, capture_output=True, timeout=_timeout + extra,
    )
    return result, run / "rl_out" / f"rl_trace.{tag}.jsonl"


def test_completed_action_explains_the_live_position_transition(live_root):
    result, trace = run_game(live_root, "alignment")
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    assert [row["tick"] for row in rows[:20]] == list(range(20))
    diagonal = 1 / math.sqrt(2)
    directions = [(0, 0), (0, -1), (diagonal, -diagonal), (1, 0),
                  (diagonal, diagonal), (0, 1), (-diagonal, diagonal),
                  (-1, 0), (-diagonal, -diagonal)]
    # Initial centre position; no enemy, wall, shop or level-up can interrupt
    # these transitions. Changing direction every tick exposes a stale snapshot.
    assert rows[0]["action"] == 0
    for previous, current in zip(rows[:19], rows[1:20]):
        assert current["tick"] == previous["tick"] + 1
        assert current["action"] == previous["next_action"]
        dx, dy = directions[current["action"]]
        assert current["x"] - previous["x"] == pytest.approx(dx * 450 / 60, abs=2e-4)
        assert current["y"] - previous["y"] == pytest.approx(dy * 450 / 60, abs=2e-4)


def test_hiker_step_progress_stops_at_wall(live_root):
    result, trace = run_game(
        live_root, "hiker_wall", BROTATO_CHAR="character_hiker",
        BROTATO_WEAPON="weapon_hiking_stick_1", BROTATO_RL_SCRIPT_ACTIONS="3",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    # for_every_step_effect_behavior.gd:25–33、hiker_effect_0.tres:7–14，移动 135 像素为一步。
    assert rows[0]["obs"][794] == 0
    assert rows[-1]["x"] == rows[-60]["x"]
    assert rows[-1]["obs"][794] == rows[-60]["obs"][794] == pytest.approx(0.7)


def _failed_summary(trace):
    # run_game.sh 只发布通过校验的轨迹，启动失败时保留带进程编号的诊断记录。
    assert not trace.exists()
    aborted, = trace.parent.glob(trace.name + ".capture.*.summary.json")
    summary = json.loads(aborted.read_text())
    assert not summary["ok"]
    return summary


def test_policy_mode_cannot_substitute_script_when_harness_disabled(live_root):
    result, trace = run_game(live_root, "policy_disabled", BROTATO_ACTION_SOURCE="policy")
    assert result.returncode != 0, result.stdout + result.stderr
    summary = _failed_summary(trace)
    assert summary["failure"] == "policy_load_failed"
    assert summary["exit_code"] == 1
    assert summary["samples"] == 0


def test_demon_emits_current_schema_and_starting_weapon(live_root):
    result, trace = run_game(
        live_root, "demon_schema5", BROTATO_CHAR="character_demon",
        BROTATO_WEAPON="weapon_ghost_scepter_1", BROTATO_ENDLESS="1",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    # run_data.gd:961，首波尚未累计额外材料。
    assert rows[0]["obs_complete"] == 1 and rows[0]["obs"][759] == 0
    for row in rows:
        assert row["contract"] == "full_v8"
        assert row["obs_version"] == 8
        assert len(row["obs"]) == 875, (row["tick"], len(row["obs"]))
        assert row["weapon_count"] == 1, row["tick"]
        assert any(row["obs"][79:87]), row["tick"]
        assert row["obs"][87:127] == [0.0] * 40, row["tick"]
        # 普通开局按存活敌人计数，死亡动画期间节点仍在场景内。
        assert row["obs"][67] == pytest.approx(row["enemies"] / 100.0), row["tick"]
    # Typed shop offers are empty outside the shop phase.
    for row in rows:
        if row.get("phase", 0) == 0:
            assert row["obs"][127:139] == [0.0] * 12, row["tick"]
            assert row["obs"][141:161] == [0.0] * 20, row["tick"]
    # The v5 tail: no level-up UI exists outside phase 2, so the four presence
    # flags are 0 in combat/shop.  The ban budget is remaining tokens / 8 (0 when
    # the ban UI is off; the RL defaults force it on).
    for row in rows:
        if row.get("phase", 0) in (0, 1):
            assert row["obs"][469:473] == [0.0] * 4, row["tick"]
        assert 0.0 <= row["obs"][468] <= 1.0, row["tick"]


def test_checkpoint_drives_demon_with_repeated_combat_actions(live_root, tmp_path):
    from tests.test_brotato_gpu_eval import _create_synthetic_ckpt
    import brotato_real_eval as real

    checkpoint = _create_synthetic_ckpt(tmp_path, "live", 1, 16, 2)
    meta = Path(str(checkpoint) + ".meta.json")
    meta.write_text(json.dumps(dict(json.loads(meta.read_text()), action_repeat=3)))
    bundle = real.brotato_policy_io.export_checkpoint_bundle(
        ROOT, checkpoint, tmp_path, "", "", None, None, None, False, False, None)
    native = real.build_native(tmp_path, Path.home() / "tools/godot-src/modules/gdnative/include")
    result, trace = run_game(
        live_root, "demon_policy", BROTATO_CHAR="character_demon", BROTATO_RL_DANGER="6",
        BROTATO_WEAPON="weapon_ghost_scepter_1", BROTATO_ENDLESS="1", BROTATO_POLICY="1",
        BROTATO_ACTION_SOURCE="policy", BROTATO_RL_ACTION_MODE="argmax",
        BROTATO_RL_POLICY_ARTIFACT=bundle["policy_path"], BROTATO_RL_POLICY_SO=str(native),
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    summary = json.loads(Path(str(trace) + ".summary.json").read_text())
    assert summary["action_repeat"] == 3
    assert summary["action"]["policy_fallbacks"] == 0
    assert summary["policy"]["step_ok"] == (len(rows) + 2) // 3
    for i, row in enumerate(rows):
        assert row["action_source"] == "policy"
        assert row["next_action"] == rows[i - i % 3]["next_action"]

    driver = real.eval_game.build_sim_driver(tmp_path, quiet=True)
    entry, = real.table.resolve_roster(ROOT, "demon", "")
    probe = subprocess.run(
        [str(driver), "--seed", "1", "--zone", "0", "--char", str(entry["character_index"]),
         "--weapon", str(entry["sim_weapon"]), "--danger", "6", "--endless", "1",
         "--audio-rng", "0", "--particles-rng", "0", "--max-steps", "1", "--obs-every", "1"],
        input="", text=True, capture_output=True, check=True,
    )
    obs = next(json.loads(line)["obs"] for line in probe.stdout.splitlines() if '"obs":[' in line)
    assert len(obs) == len(rows[0]["obs"]) == 875
    assert obs == pytest.approx(rows[0]["obs"], rel=0, abs=1e-5)


def test_demon_half_wave_observation_resets_on_next_wave(live_root):
    result, trace = run_game(
        live_root, "demon_half_wave", _timeout=180, BROTATO_WATCHDOG="150",
        BROTATO_CHAR="character_demon", BROTATO_RL_DANGER="6",
        BROTATO_WEAPON="weapon_ghost_scepter_1", BROTATO_ENDLESS="1",
        BROTATO_RL_INVULNERABLE="1", BROTATO_RL_WAVE_SECONDS="3",
        BROTATO_RL_SCRIPT_SHOP_ACTIONS="8", BROTATO_MAX_SECONDS="12",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = list(map(json.loads, trace.read_text().splitlines()))
    # wave_timer.gd:19-21，main.gd:2145-2149。3 秒波次在第 90 个物理步触发半波转换。
    assert rows[89]["wave_time_left"] == pytest.approx(1.5)
    assert rows[90]["wave_time_left"] < 1.5
    assert [row["obs"][793] for row in rows[:90]] == [0.0] * 90
    shop = next(i for i, row in enumerate(rows) if row["phase"] == 1)
    assert all(row["obs"][793] == 1.0 for row in rows[90:shop + 1])
    assert rows[shop + 1]["phase"] == 0
    assert rows[shop + 1]["obs"][793] == 0.0


def _run_lock_policy(live_root, tmp_path, tag, priorities, budget, cap, **overrides):
    from tests.test_brotato_gpu_eval import _create_lock_ckpt
    import brotato_real_eval as real

    checkpoint = _create_lock_ckpt(tmp_path, priorities)
    meta = Path(str(checkpoint) + ".meta.json")
    meta.write_text(json.dumps(dict(json.loads(meta.read_text()), shop_action_budget=budget,
                                    shop_lock_toggle_cap=cap)))
    bundle = real.brotato_policy_io.export_checkpoint_bundle(
        ROOT, checkpoint, tmp_path, "", "", None, None, None, False, False, None)
    native = real.build_native(tmp_path, Path.home() / "tools/godot-src/modules/gdnative/include")
    result, trace = run_game(
        live_root, tag, _timeout=210, BROTATO_WATCHDOG="180",
        BROTATO_RL_INVULNERABLE="1", BROTATO_RL_WAVE_SECONDS="3", **overrides,
        BROTATO_ACTION_SOURCE="policy", BROTATO_POLICY="1", BROTATO_RL_ACTION_MODE="argmax",
        BROTATO_RL_POLICY_ARTIFACT=bundle["policy_path"], BROTATO_RL_POLICY_SO=str(native))
    assert result.returncode == 0, result.stdout + result.stderr
    shops = [row for row in map(json.loads, trace.read_text().splitlines()) if row["phase"] == 1]
    progress = json.loads(Path(str(trace) + ".summary.json").read_text())["progression"]
    assert all(row["action_applied"] for row in shops)
    return shops, progress


@pytest.mark.parametrize("budget,cap", [(2, 0), (64, 2)])
def test_policy_lock_budget_resets_each_visit(live_root, tmp_path, budget, cap):
    shops, progress = _run_lock_policy(live_root, tmp_path, f"policy_lock_{cap}",
                                       {21: 2.0, 8: 1.0}, budget, cap, BROTATO_MAX_SECONDS="22")
    assert [row["action"] for row in shops] == [21, 21, 8] * progress["shop_skips"]
    assert progress["shop_skips"] >= 2
    for row in shops[2::3]:
        mask = row["decision_mask"]
        assert mask[8] == 1 and mask[21] == 0
        if cap:
            assert any(mask[22:25])
        else:
            assert sum(mask) == 1
    assert progress["shop_action_budget"] == budget
    assert progress["shop_lock_toggle_cap"] == cap
    assert progress["shop_actions"] == len(shops)
    assert progress["shop_skips"] == len(shops) // 3
    assert progress["shop_budget_hits"] == (0 if cap else progress["shop_skips"])


def test_policy_lock_cap_follows_rerolled_offers(live_root, tmp_path):
    shops, progress = _run_lock_policy(
        live_root, tmp_path, "policy_lock_shift", {24: 3.0, 4: 2.0, 8: 1.0}, 64, 2,
        BROTATO_MAX_SECONDS="8", BROTATO_RL_GRANT_ITEMS="item_dangerous_bunny",
        BROTATO_RL_SHOP_LOCK_TOGGLE_CAP="1")
    assert progress["shop_lock_toggle_cap"] == 1 and progress["shop_budget_hits"] == 0
    assert [row["action"] for row in shops] == [24, 4] * 3 + [24, 8]
    # base_shop.gd:455,532-540 每次重掷后，原锁定商品按锁定顺序排在前面。
    for i in range(4):
        assert shops[2 * i]["decision_mask"][21:25] == [0] * i + [1] * (4 - i)
        assert shops[2 * i + 1]["decision_mask"][21:25] == [0] * i + [1] * (3 - i) + [0]
    assert shops[-1]["decision_mask"][4] == 0


def test_unknown_starting_weapon_fails_closed_before_the_run(live_root):
    result, trace = run_game(live_root, "badweapon",
                             BROTATO_RL_WEAPON="weapon_this_does_not_exist")
    assert result.returncode != 0, result.stdout + result.stderr
    summary = _failed_summary(trace)
    assert summary["samples"] == 0
    assert summary["run_boot"]["error"] == "starting_weapon_not_found"


def _nonzero_weapon_slots(row):
    return sum(
        1
        for slot in range(6)
        if any(row["obs"][79 + 8 * slot + field] != 0.0 for field in range(8))
    )


def test_shop_recycle_is_reflected_in_the_next_row_inventory(live_root):
    # 商店动作在当前行已完成，比较该动作前后的两行武器栏。
    result, trace = run_game(
        live_root, "knight_recycle",
        _timeout=150,
        BROTATO_CHAR="character_knight",
        BROTATO_RL_WEAPON="weapon_hatchet_2",
        BROTATO_RL_SCRIPT_SHOP_ACTIONS="9,9,9,9,9",
        BROTATO_RL_SCRIPT_HOLD_TICKS="1",
        BROTATO_RL_INVULNERABLE="1",  # isolate the shop transition from combat survival
        BROTATO_MAX_SECONDS="30",
        BROTATO_WATCHDOG="120",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    assert any(row.get("phase") == 1 for row in rows), "the run never reached the shop"
    applied = [i for i, row in enumerate(rows)
               if 9 <= row["action"] <= 20 and row.get("action_applied") == 1]
    assert applied, "no owned-weapon shop action (recycle/combine) was applied"
    index = applied[0]
    assert index > 0
    before, after = rows[index - 1], rows[index]
    assert after.get("phase") == 1
    assert _nonzero_weapon_slots(after) == _nonzero_weapon_slots(before) - 1, (
        before["action"], before["obs"][79:127], after["obs"][79:127])
    assert after["obs"][79:127] != before["obs"][79:127]


def test_live_shop_price_predicts_purchase_and_offer_removal(live_root):
    result, trace = run_game(
        live_root, "shop_prices", _timeout=150,
        BROTATO_RL_SCRIPT_SHOP_ACTIONS="0,1,2,3,8",
        BROTATO_RL_SCRIPT_HOLD_TICKS="1",
        BROTATO_RL_INVULNERABLE="1",
        BROTATO_MAX_SECONDS="25",
        BROTATO_WATCHDOG="120",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    purchases = [i for i, row in enumerate(rows)
                 if row.get("phase") == 1 and 0 <= row["action"] <= 3
                 and row.get("action_applied") == 1 and i > 0 and rows[i - 1].get("phase") == 1]
    assert purchases, "no observable live shop purchase"
    before, after = rows[purchases[0] - 1], rows[purchases[0]]
    slot = after["action"]
    base = 142 + 4 * slot
    price, eligible, affordable, buyable = before["obs"][base:base + 4]
    assert eligible == affordable == buyable == 1.0
    assert price > 0
    assert before["obs"][8] * 100 - after["obs"][8] * 100 == pytest.approx(price, abs=1e-3)
    assert after["obs"][base:base + 4] == [0.0] * 4


def test_durable_lock_flag_survives_the_go_transition(live_root):
    """obs[165..168] are DURABLE RunData lock flags in every phase.

    `rl_obs.gd` emits them from `RunData.get_player_locked_shop_items(0)`, the
    list `lock_player_shop_item` grows (run_data.gd:456-468) and only the NEXT
    shop entry clears (base_shop.gd:110-120).  A slot with a live offer is locked
    when that offer matches an entry by my_id (base_shop.gd:277-289); a slot with
    NO live offer keeps the entry's own flag, because the GO frame has already
    swapped the scene (and advanced current_wave) while RunData still holds the
    lock -- the core's durable `shop_locked[]` read 1 there and the observation
    read 0 (v5_demon_s3 row 1854).  Captures recorded before that fallback carry
    the old 0 on those rows, so only a recapture can confirm it: this test IS
    that recapture.
    """
    result, trace = run_game(
        live_root, "lock_go", _timeout=200,
        BROTATO_RL_SCRIPT_SHOP_ACTIONS="21,8",   # lock offer 0, then GO
        BROTATO_RL_SCRIPT_HOLD_TICKS="1",
        BROTATO_RL_INVULNERABLE="1",
        BROTATO_MAX_SECONDS="40",
        BROTATO_WATCHDOG="180",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    shops = [i for i, row in enumerate(rows) if row.get("phase") == 1]
    assert shops, "the run never reached the shop"
    locked_rows = [i for i, row in enumerate(rows) if row["obs"][165] == 1.0]
    assert locked_rows, "the lock action never registered a locked offer"
    # base_shop.gd:110–120 直到下次开店才清除继承锁，采集可以在此之前结束。
    assert min(locked_rows) == min(shops)
    assert all(row["obs"][165] == 1.0 for row in rows[min(locked_rows):])
    # the first arena row after the shop still reports the durable lock, and it
    # is exactly the row the GO frame's scene swap produced
    first_after = max(shops) + 1
    assert rows[first_after].get("phase") == 0
    assert rows[first_after]["obs"][165] == 1.0, (
        "the arena row after the GO dropped the durable lock flag "
        "(the pre-fix observer only matched live offers and reported 0)")


def test_live_shop_meca_dismantle_mechanize_and_buy_opt1(live_root):
    """Exercise DLC 2 shop UI injection (31..34 buy opt1, 35..38 dismantle,
    39..50 mechanize) against the live Godot engine and verify recorded trace
    transitions in P12/SH11/W13."""
    grant_items = ",".join(
        ["item_jamming_backpack"] * 30 + ["item_fertilizer"] * 25
    )
    shop_seq = ",".join(
        [
            "35", "36", "37", "38",          # dismantle any meca offer -> meca_parts +1
            "40", "39",                      # mechanize owned weapon slot 0 (opt1 or opt0)
            "4", "31", "32", "33", "34",     # reroll and buy meca offer with option 1
            "4", "35", "36", "37", "38",
            "40", "31", "32", "33", "34",
            "4", "31", "32", "33", "34",
            "8",
        ]
    )
    result, trace = run_game(
        live_root, "shop_meca_31_50",
        _timeout=180,
        BROTATO_CHAR="character_knight",
        BROTATO_RL_WEAPON="weapon_hatchet_2",
        BROTATO_RL_GRANT_ITEMS=grant_items,
        BROTATO_RL_WAVE_SECONDS="3",
        BROTATO_RL_SCRIPT_SHOP_ACTIONS=shop_seq,
        BROTATO_RL_SCRIPT_HOLD_TICKS="1",
        BROTATO_RL_INVULNERABLE="1",
        BROTATO_MAX_SECONDS="35",
        BROTATO_WATCHDOG="150",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    summary = json.loads(Path(str(trace) + ".summary.json").read_text())
    prog = summary["progression"]

    dismantles = [
        i for i, row in enumerate(rows)
        if row.get("phase") == 1 and 35 <= row["action"] <= 38 and row.get("action_applied") == 1
    ]
    mechanizes = [
        i for i, row in enumerate(rows)
        if row.get("phase") == 1 and 39 <= row["action"] <= 50 and row.get("action_applied") == 1
    ]
    buys_opt1 = [
        i for i, row in enumerate(rows)
        if row.get("phase") == 1 and 31 <= row["action"] <= 34 and row.get("action_applied") == 1
    ]
    assert dismantles, f"no dismantle (35..38) applied; progression={prog}"
    assert mechanizes, f"no mechanize (39..50) applied; progression={prog}"
    assert buys_opt1, f"no meca buy opt1 (31..34) applied; progression={prog}"
    assert prog["shop_dismantles"] >= 1
    assert prog["shop_mechanizes"] >= 1
    assert prog["shop_buys_opt1"] >= 1

    # Dismantle must raise player.meca_parts/10 (obs[654]).
    d_idx = dismantles[0]
    assert d_idx > 0
    assert rows[d_idx]["obs"][654] > rows[d_idx - 1]["obs"][654]

    # Mechanize must lower player.meca_parts/10 and mark slot 0 mechanized (obs[684..686]).
    m_idx = mechanizes[0]
    assert m_idx > 0
    assert rows[m_idx]["obs"][654] < rows[m_idx - 1]["obs"][654]
    assert rows[m_idx]["obs"][684] == 1.0
    assert rows[m_idx]["obs"][685] > rows[m_idx - 1]["obs"][685]
    assert rows[m_idx]["obs"][686] > rows[m_idx - 1]["obs"][686]

    # Buy opt1 must add a mechanized weapon into owned slots (W13 is_meca count grows).
    b_idx = buys_opt1[0]
    assert b_idx > 0
    meca_before = sum(1 for k in range(6) if rows[b_idx - 1]["obs"][684 + 8 * k] == 1.0)
    meca_after = sum(1 for k in range(6) if rows[b_idx]["obs"][684 + 8 * k] == 1.0)
    assert meca_after >= meca_before + 1 or rows[b_idx]["obs"][79:127] != rows[b_idx - 1]["obs"][79:127]


def test_live_crate_meca_weapon_take_opt1(live_root):
    """Exercise DLC 2 crate weapon option-1 UI injection (action 51) with
    Survivor (effect_crate_give_weapon) and verify U07 [732..736] + applied take."""
    grant_items = ",".join(["item_jamming_backpack"] * 40)
    result, trace = run_game(
        live_root, "crate_meca_51",
        _timeout=180,
        BROTATO_CHAR="character_survivor",
        BROTATO_RL_WEAPON="weapon_hatchet_2",
        BROTATO_RL_GRANT_ITEMS=grant_items,
        BROTATO_RL_ALWAYS_CRATES="1",
        BROTATO_RL_WAVE_SECONDS="10",
        BROTATO_RL_SCRIPT_LEVELUP_ACTIONS="51,51,51,29,0,1,2,3",
        BROTATO_RL_SCRIPT_SHOP_ACTIONS="8",
        BROTATO_RL_SCRIPT_HOLD_TICKS="1",
        BROTATO_RL_INVULNERABLE="1",
        BROTATO_MAX_SECONDS="35",
        BROTATO_WATCHDOG="150",
    )
    assert result.returncode == 0, result.stdout + result.stderr
    rows = [json.loads(line) for line in trace.read_text().splitlines()]
    summary = json.loads(Path(str(trace) + ".summary.json").read_text())
    prog = summary["progression"]

    meca_crate_rows = [
        i for i, row in enumerate(rows)
        if row.get("phase") == 2 and row["obs"][169] == 2.0 and row["obs"][732] == 1.0
    ]
    opt1_takes = [
        i for i, row in enumerate(rows)
        if row.get("phase") == 2 and row["action"] == 51 and row.get("action_applied") == 1
    ]
    assert meca_crate_rows, f"no mechanized weapon crate observed in U07; progression={prog}"
    assert any(any(rows[i]["obs"][733:737]) for i in meca_crate_rows)
    assert opt1_takes, f"no crate take opt1 (51) applied; progression={prog}"
    assert prog["crate_takes_opt1"] >= 1
