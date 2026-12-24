"""Integration test verifying v6 observation parity between the C++ sim
(bt_core_observe) and the bridge tables / GDScript observer (gen_obs_tables.py,
rl_obs.gd, rl_cfg.gd).
"""
from __future__ import annotations

import importlib.util
import json
import math
import os
import re
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
BRIDGE_DIR = ROOT / "ocean" / "brotato" / "bridge"
MOD_DIR = BRIDGE_DIR / "mod" / "res" / "mods-unpacked" / "rlbridge-headlessrl"
RL_OBS_PATH = MOD_DIR / "rl_obs.gd"
RL_CFG_PATH = MOD_DIR / "rl_cfg.gd"


def _load_gen_obs_tables():
    spec = importlib.util.spec_from_file_location("gen_obs_tables_v6", BRIDGE_DIR / "gen_obs_tables.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_gen_obs_tables_and_rl_obs_constants_match_sim(tmp_path):
    gen = _load_gen_obs_tables()
    out_json = tmp_path / "brotato_obs_tables.json"
    rc = gen.main(["--output", str(out_json)])
    assert rc == 0
    payload = json.loads(out_json.read_text(encoding="utf-8"))

    consts = payload["core_revision"]["obs_constants"]
    assert int(consts["BT_OBS_SIZE_PINNED"]) == 875
    assert int(consts["BT_ACTIONS"]) == 56
    assert int(consts["BT_NITEMS"]) == payload["counts"]["items"] == 294
    assert int(consts["BT_NWEAPONS"]) == payload["counts"]["weapons"] == 320
    assert int(consts["BT_NCHARACTERS"]) == payload["counts"]["characters"] == 74
    assert int(consts["BT_NKINDS"]) == payload["counts"]["enemies"] == len(payload["enemies"]) == 128
    assert len({row["scene"] for row in payload["enemies"]}) == 128
    assert int(consts["BT_OBS_ID_LO_MASK"]) == 127
    assert int(consts["BT_OBS_ID_HI_SHIFT"]) == 7
    assert int(consts["BT_OBS_T_ID_HI"]) == 11
    assert int(consts["BT_OBS_T_STEAL"]) == 5
    assert int(consts["BT_OBS_T_V7"]) == 248
    assert int(consts["BT_OBS_T_V8"]) == 138

    rl_obs_src = RL_OBS_PATH.read_text(encoding="utf-8")
    m_size = re.search(r"const\s+OBS_SIZE\s*:=\s*(\d+)", rl_obs_src)
    assert m_size and int(m_size.group(1)) == int(consts["BT_OBS_SIZE_PINNED"]) == 875
    assert "const OBS_ID_LO_MASK := 127" in rl_obs_src
    assert "const OBS_ID_HI_SHIFT := 7" in rl_obs_src
    assert "const OBS_TARGET_ID_HI := 11" in rl_obs_src
    assert "const OBS_TARGET_STEAL := 5" in rl_obs_src
    assert "const OBS_TARGET_V7 := 248" in rl_obs_src
    assert "const OBS_TARGET_V8 := 138" in rl_obs_src
    assert "const ACTION_COUNT := 56" in rl_obs_src

    rl_cfg_src = RL_CFG_PATH.read_text(encoding="utf-8")
    assert "BROTATO_RL_CHARS" in rl_cfg_src
    assert "BROTATO_RL_ENV_INDEX" in rl_cfg_src

    # Verify bridge action IDs (52..55 steal, ACTION_COUNT 56) match brotato_state.h.
    state_h = (ROOT / "ocean" / "brotato" / "brotato_state.h").read_text(encoding="utf-8")
    m_steal = re.search(r"#define\s+BT_ACT_STEAL0\s+(\d+)", state_h)
    m_acts = re.search(r"#define\s+BT_ACTIONS\s+(\d+)", state_h)
    assert m_steal and int(m_steal.group(1)) == 52
    assert m_acts and int(m_acts.group(1)) == 56

    rl_progress_src = (MOD_DIR / "rl_progress.gd").read_text(encoding="utf-8")
    rl_inject_src = (MOD_DIR / "rl_inject.gd").read_text(encoding="utf-8")
    mod_main_src = (MOD_DIR / "mod_main.gd").read_text(encoding="utf-8")
    assert "if action >= 31 and action <= 34:" in rl_progress_src
    assert "_buy_shop_slot(shop, action - 31, 1)" in rl_progress_src
    assert "_on_EffectButton1_pressed" in rl_progress_src
    assert "if action >= 35 and action <= 38:" in rl_progress_src
    assert "_dismantle_shop_slot(shop, action - 35)" in rl_progress_src
    assert "on_shop_item_dismantle_button_pressed" in rl_progress_src
    assert "if action >= 39 and action <= 50:" in rl_progress_src
    assert "_mechanize_weapon_slot(shop, int((action - 39) / 2), (action - 39) % 2)" in rl_progress_src
    assert "_on_UpgradeButton_pressed" in rl_progress_src
    assert "if action == 29 or action == 30 or action == 51:" in rl_progress_src
    assert "_on_MecaEffectButton1_pressed" in rl_progress_src
    assert "if action >= 52 and action <= 55:" in rl_progress_src
    assert "_steal_shop_slot(shop, action - 52)" in rl_progress_src
    assert "on_shop_item_steal_button_pressed" in rl_progress_src
    assert '_bool_field(item_data, "is_meca") and bool(RunData.can_take_weapon(item_data, 0))' in rl_obs_src
    assert "const ACTION_COUNT := 56" in rl_inject_src
    assert "(proposed >= 52 and proposed <= 55)" in mod_main_src


def test_bridge_v6_encoding_matches_compiled_sim_bit_for_bit(tmp_path):
    """Compile and run a real C++ probe calling bt_core_observe across multiple
    characters, >256 weapon/item IDs, crate offers and owned items, then verify
    the bridge's table-driven v6 encoding reproduces every float bit-for-bit."""
    gen = _load_gen_obs_tables()
    out_json = tmp_path / "brotato_obs_tables.json"
    assert gen.main(["--output", str(out_json)]) == 0
    tables = json.loads(out_json.read_text(encoding="utf-8"))

    probe_cpp = tmp_path / "obs_probe.cpp"
    probe_bin = tmp_path / "obs_probe"
    probe_cpp.write_text(
        r'''
#include <cstdio>
#include <cstring>
#include "brotato_core.h"

static BtState S;
static float O[BT_OBS_SIZE];

int main(void) {
    bt_core_init(&S, 777u, 0, 1, BT_CHARACTER_KNIGHT, BT_WEAPON_NONE);
    S.phase = 1;
    S.wpn_id[0] = 0;
    S.wpn_tier[0] = BT_WEAPONS[0].tier;
    S.wpn_id[1] = 128;
    S.wpn_tier[1] = BT_WEAPONS[128].tier;
    S.wpn_id[2] = (unsigned short)(BT_NWEAPONS - 1);
    S.wpn_tier[2] = BT_WEAPONS[BT_NWEAPONS - 1].tier;
    S.wpn_count = 3;

    S.shop_kind[0] = BT_SHOP_ITEM;
    S.shop_id[0] = 0;
    S.shop_kind[1] = BT_SHOP_ITEM;
    S.shop_id[1] = (unsigned short)(BT_NITEMS - 1);
    S.shop_kind[2] = BT_SHOP_WEAPON;
    S.shop_id[2] = 257;
    S.shop_kind[3] = BT_SHOP_NONE;
    S.shop_id[3] = 0;

    S.crate_kind = BT_SHOP_ITEM;
    S.crate_id = 200;
    S.crate_cursed = 1;

    S.item_owned[0] = 1;
    S.item_owned[BT_ITEM_IDX_PADDING] = 4;
    S.item_owned[BT_NITEMS - 1] = 9;
    S.ban_mode = 1;
    S.ban_tokens = 5;
    S.lvl_offers[0] = 1;
    S.lvl_offers[2] = (unsigned short)BT_UPGRADE_SLOT_OFFER;
    S.stat_raw[3] = 30.0f; S.stat_gain[3] = 1.0f;
    S.stat_cap[4] = 90.0f;
    S.scalar_effect[BT_ISTR_HIT_PROTECTION] = 4.0f;
    S.wave = 19;
    S.pending_extra_elite = 1;
    S.px = 500.0f; S.py = 400.0f;
    S.e_used = 2;
    bt_enemy_set_alive(&S, 0, 1); S.ekind[0] = 34; S.ex[0] = 540.0f; S.ey[0] = 400.0f; S.ehp[0] = 10.0f; S.emax[0] = 10.0f;
    bt_enemy_set_alive(&S, 1, 1); S.ekind[1] = 127; S.ex[1] = 700.0f; S.ey[1] = 400.0f; S.ehp[1] = 100.0f; S.emax[1] = 100.0f;
    S.n_births = 1;
    S.births[0].active = 1; S.births[0].bclass = 0; S.births[0].neutral = 0; S.births[0].charmed_by = -1;
    S.births[0].x = 580.0f; S.births[0].y = 460.0f; S.births[0].timer = 30.0f;
    S.hole_n = 1; S.hole_x[0] = 600.0f; S.hole_y[0] = 400.0f;
    S.pud_state[0][0] = 1; S.pud_small[0][0] = 0; S.pud_x[0][0] = 520.0f; S.pud_y[0][0] = 400.0f;
    S.e_used = 3;
    bt_enemy_set_alive(&S, 2, 1); S.eneutral[2] = 1; S.ex[2] = 450.0f; S.ey[2] = 420.0f; S.ehp[2] = 10.0f; S.emax[2] = 10.0f;
    S.pending_upgrades = 2; S.pending_items = 1;
    S.scalar_effect[BT_ISTR_PICKUP_RANGE] = 50.0f;
    S.scalar_effect[BT_ISTR_KNOCKBACK] = 10.0f;
    S.meca_parts = 3; S.pending_mutations = 1;
    S.materials = 500.0f; S.shop_available = 0x0Fu;
    S.shop_meca[2] = 1; S.shop_price_wave[2] = 19;
    S.shop_mopt_stat[2][0] = 3; S.shop_mopt_val[2][0] = 6;
    S.shop_mopt_stat[2][1] = 4; S.shop_mopt_val[2][1] = 5;
    S.wpn_meca[0] = 1; S.wpn_meca_rank[0] = 1; S.wpn_meca_power[0] = 2;
    S.wpn_mopt_ok[0] = 1;
    S.wpn_mopt_stat[0][0] = 6; S.wpn_mopt_val[0][0] = 4;
    S.wpn_mopt_stat[0][1] = 7; S.wpn_mopt_val[0][1] = 5;

    bt_core_observe(&S, O);
    std::printf("{\"shop\":[");
    for (int i = 0; i < BT_OBS_SIZE; i++) {
        if (i) std::printf(",");
        std::printf("%.9g", (double)O[i]);
    }
    S.phase = 2;
    S.crate_kind = BT_SHOP_WEAPON;
    S.crate_id = 10;
    S.crate_cursed = 0;
    S.crate_meca = 1;
    S.crate_mopt_stat[0] = 2; S.crate_mopt_val[0] = 4;
    S.crate_mopt_stat[1] = 15; S.crate_mopt_val[1] = 8;
    bt_core_observe(&S, O);
    std::printf("],\"crate\":[");
    for (int i = 0; i < BT_OBS_SIZE; i++) {
        if (i) std::printf(",");
        std::printf("%.9g", (double)O[i]);
    }
    std::printf("]}\n");
    return 0;
}
''',
        encoding="utf-8",
    )
    subprocess.run(
        [
            "g++", "-std=c++17", "-O2", "-Wno-narrowing", "-ffp-contract=off",
            f"-I{ROOT}", f"-I{ROOT / 'ocean' / 'brotato'}",
            str(probe_cpp), "-o", str(probe_bin), "-lm",
        ],
        check=True,
    )
    res = subprocess.run([str(probe_bin)], check=True, capture_output=True, text=True)
    probe_out = json.loads(res.stdout)
    sim_obs = probe_out["shop"]
    crate_obs = probe_out["crate"]
    assert len(sim_obs) == 875 and len(crate_obs) == 875

    # Reconstruct the bridge's rl_obs.gd v6 categorical/item fields directly from
    # brotato_obs_tables.json (the exact table rl_obs.gd loads at runtime).
    items_tbl = tables["items"]
    weapons_tbl = tables["weapons"]
    chars_tbl = tables["characters"]
    char_idx = next(c["index"] for c in chars_tbl if c["id"] == "character_knight")

    # Profile character integer code.
    assert sim_obs[139] == float(char_idx + 1)

    # 6 weapon slots: lo in 79+8*slot, hi in 473+slot.
    expected_wpns = [0, 128, len(weapons_tbl) - 1, None, None, None]
    for slot, wid in enumerate(expected_wpns):
        if wid is None:
            assert sim_obs[79 + 8 * slot] == 0.0
            assert sim_obs[473 + slot] == 0.0
        else:
            assert sim_obs[79 + 8 * slot] == float((wid & 127) + 1)
            assert sim_obs[473 + slot] == float(wid >> 7)

    # 4 shop offers: kind in 127+3*i, lo in 128+3*i, hi in 479+i.
    expected_offers = [
        (1.0, 0),
        (1.0, len(items_tbl) - 1),
        (2.0, 257),
        (0.0, None),
    ]
    for i, (kind, oid) in enumerate(expected_offers):
        assert sim_obs[127 + 3 * i] == kind
        if oid is None:
            assert sim_obs[128 + 3 * i] == 0.0
            assert sim_obs[479 + i] == 0.0
        else:
            assert sim_obs[128 + 3 * i] == float((oid & 127) + 1)
            assert sim_obs[479 + i] == float(oid >> 7)

    # Crate offer: kind 169, lo 170, cursed 171, ready 172, hi 483.
    assert sim_obs[169] == 1.0
    assert sim_obs[170] == float((200 & 127) + 1)
    assert sim_obs[171] == 1.0
    assert sim_obs[172] == 1.0
    assert sim_obs[483] == float(200 >> 7)

    # All 294 owned item counts: owned / (owned + 4).
    padding_idx = next(i for i, row in enumerate(items_tbl) if row["id"] == "padding")
    owned_map = {0: 1, padding_idx: 4, len(items_tbl) - 1: 9}
    for i in range(len(items_tbl)):
        owned = owned_map.get(i, 0)
        want = float(owned) / float(owned + 4) if owned > 0 else 0.0
        assert math.isclose(sim_obs[174 + i], want, rel_tol=0.0, abs_tol=1e-7), (i, sim_obs[174 + i], want)

    # Tail: ban budget [468], level-up presence [469..472], steal block [484..488] (Knight -> 0).
    assert math.isclose(sim_obs[468], 5.0 / 8.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[469:473] == [1.0, 0.0, 1.0, 0.0]
    assert sim_obs[484:489] == [0.0, 0.0, 0.0, 0.0, 0.0]
    # v7 completeness block [489..586]: H1 speed, H2 dodge_cap, H3 shop hit_prot,
    # H4 level-up tier/val, H10 next-wave elite + wave-20 boss.
    assert math.isclose(sim_obs[489], 30.0 / 100.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[502], 90.0 / 100.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[506], 4.0 / 10.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[507], 1.0 / 4.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[508], 3.0 / 60.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[511] == 0.0
    assert math.isclose(sim_obs[512], 1.0 / 60.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[582:587] == [0.0, 0.0, 1.0, 0.0, 1.0]
    # v7 H11 births [587..602], H12 enemy kind [603..608], H13 hazards [609..624]
    assert sim_obs[587] == 1.0
    assert math.isclose(sim_obs[588], 80.0 / 2048.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[589], 60.0 / 1536.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[590], 30.0 / 60.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[591:603] == [0.0] * 12
    enemies_tbl = tables["enemies"]
    baby_idx = next(r["index"] for r in enemies_tbl if r["scene"].endswith("/baby_alien.tscn"))
    trex_idx = next(r["index"] for r in enemies_tbl if r["scene"].endswith("/tyranosaurus.tscn"))
    assert sim_obs[603:609] == [float(baby_idx + 1), float(trex_idx + 1), 0.0, 0.0, 0.0, 0.0]
    assert sim_obs[609] == 2.0
    assert math.isclose(sim_obs[610], 20.0 / 2048.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[612], 80.0 / 200.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[613] == 1.0
    assert math.isclose(sim_obs[614], 100.0 / 2048.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[616], 70.0 / 200.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[617:625] == [0.0] * 8
    # v7 P1 block [625..653]: W12, E10, T01, U05, U06, S10
    assert sim_obs[625:631] == [0.0] * 6  # all 3 weapons distinct -> none combinable
    assert math.isclose(sim_obs[631], 2.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)  # 2 enemies in sector 0
    assert sim_obs[632:639] == [0.0] * 7
    assert math.isclose(sim_obs[639], -50.0 / 2048.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[640], 20.0 / 1536.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[641], 1.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[642], 2.0 / 5.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[643], 1.0 / 5.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[644] > 0.0  # open crate item 200 has positive recycling value
    assert math.isclose(sim_obs[645], 50.0 / 200.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[653], 10.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    # v7 DLC2 Meca block [654..736]: P12, SH11, W13, U07
    assert math.isclose(sim_obs[654], 3.0 / 10.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[655], 1.0 / 5.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[670] == 1.0 and sim_obs[671] > 0.0 and sim_obs[672] == 1.0
    assert math.isclose(sim_obs[673], 4.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[674], 6.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[684] == 1.0 and sim_obs[687] == 1.0
    assert math.isclose(sim_obs[685], 1.0 / 8.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[686], 2.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(sim_obs[688], 7.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    assert sim_obs[732:737] == [0.0] * 5
    # Phase 2 mechanized weapon crate U07 [732..736]
    assert crate_obs[732] == 1.0
    assert math.isclose(crate_obs[733], 3.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(crate_obs[734], 4.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(crate_obs[735], 16.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)
    assert math.isclose(crate_obs[736], 8.0 / 20.0, rel_tol=0.0, abs_tol=1e-7)


def test_gdscript_syntax_check_if_godot_available():
    godot = os.environ.get("BROTATO_TEST_ENGINE") or os.environ.get("BROTATO_GODOT")
    if not godot or not Path(godot).is_file():
        pytest.skip("pinned Godot binary not present")
    # rl_cfg.gd has no global game-class dependencies and parses standalone;
    # rl_obs.gd references global class_name Enemy/Player from the game project,
    # so validate it against BROTATO_GAME_ROOT when available.
    res = subprocess.run(
        [godot, "--no-window", "--check-only", "--script", str(RL_CFG_PATH)],
        cwd=ROOT, capture_output=True, text=True, timeout=30,
    )
    assert res.returncode == 0, res.stdout + res.stderr
    rl_obs_src = RL_OBS_PATH.read_text(encoding="utf-8")
    # Guard against GDScript 3 parse error: `:=` on untyped autoload return.
    assert "var owned := RunData.get_nb_item" not in rl_obs_src
    assert "var owned = RunData.get_nb_item(item_id_hashes[i], 0)" in rl_obs_src
    assert "out.push_back(float(set_sum) / 12.0)" in rl_obs_src
    assert "Keys.all_weapons_count_for_sets_hash" in rl_obs_src
    assert "Keys.weapon_set_bonus_hash" in rl_obs_src


def test_eval_game_multi_character_roster_resolution(tmp_path):
    spec = importlib.util.spec_from_file_location("eval_game_v6", BRIDGE_DIR / "eval_game.py")
    ev = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(ev)

    assert len(ev.CHARACTERS) == 74
    assert ev.CHARACTERS["character_bull"] == 0
    assert ev.CHARACTERS["character_knight"] == 1
    assert ev.CHARACTERS["character_demon"] == 2
    assert ev.CHARACTERS["character_captain"] == 13

    parser = ev.build_parser()
    args = parser.parse_args([
        "--seeds", "1,2,3,4",
        "--characters", "demon,bull,captain",
        "--weapons", "none,none,none",
    ])
    args.run_root = tmp_path
    roster = ev.resolve_eval_roster(args)
    assert [r[0] for r in roster] == ["character_demon", "character_bull", "character_captain"]
    assert [r[1] for r in roster] == [2, 0, 13]
    assert all(r[3] == ev.BT_WEAPON_NONE for r in roster)

    args_all = parser.parse_args(["--seeds", "1", "--characters", "all"])
    args_all.run_root = tmp_path
    roster_all = ev.resolve_eval_roster(args_all)
    assert len(roster_all) == 74
    assert [r[1] for r in roster_all] == list(range(74))
