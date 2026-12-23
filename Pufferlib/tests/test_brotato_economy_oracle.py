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


def fragment(source, start, end):
    begin = source.index(start)
    return source[begin:source.index(end, begin)].rstrip() + "\n"


def service_probe(tmp):
    # 只在临时子类中暴露抽取前的候选数组和概率阈值，保留游戏的计算及分支顺序。
    service = (GAME / "singletons/item_service.gd").read_text()
    tiers = fragment(service, "func get_tier_from_wave(", "func get_upgrades(")
    tiers = tiers.replace("get_tier_from_wave(", "probe_tier(").replace("rand_range(0.0, 1.0)", "draw")
    tiers = tiers.replace("if rand <= ", "cuts[i] = min(chance, max_chance)\n\t\tif rand <= ")
    pool = fragment(service, "func _get_rand_item_for_wave(", "\n\tvar elt")
    pool = pool.replace("_get_rand_item_for_wave(", "probe_pool(").replace("-> ItemParentData:", "-> Array:")
    pool = pool.replace("var rand_wanted = randf()", "var rand_wanted = preference")
    pool = pool.replace("get_tier_from_wave(", "probe_tier(")
    pool = pool.replace("if Utils.get_chance_success(wanted_item_tag_chance)", "wanted_rate = wanted_item_tag_chance\n\t\tif wanted")
    pool = pool.replace("var no_melee_weapons:", "rates = [chance_same_weapon, chance_same_weapon_set]\n\t\tvar no_melee_weapons:")
    pool = pool.replace("var banned_items =", "if tier_only:\n\t\treturn [item_tier]\n\tvar banned_items =")
    upgrade = fragment(service, "func get_upgrade_data(", "\n\tvar upgrade_data:")
    upgrade = upgrade.replace("get_upgrade_data(", "probe_upgrade(").replace("-> UpgradeData:", "-> int:")
    upgrade = upgrade.replace("get_tier_from_wave(", "probe_tier(")
    shop = fragment(service, "func get_player_shop_items(", "\n\t\tvar new_item")
    shop = shop.replace("get_player_shop_items(", "probe_shop(")
    shop = shop.replace("Utils.get_chance_success(CHANCE_WEAPON)", "roll")
    drop = fragment(service, "\tvar luck: = 0.0", "\tvar consumable_to_drop:")
    crate_tier = fragment(service, "\t\t\tif unit is Boss", "\t\tconsumable_to_drop =")
    (tmp / "service.gd").write_text(
        'extends "res://singletons/item_service.gd"\n'
        "var draw = 2.0\nvar cuts = [0,0,0,0]\nvar tier_only = false\nvar rates\n"
        "var wanted\nvar preference\nvar roll\nvar wanted_rate\n"
        + tiers + upgrade + "\treturn tier\n" + pool + "\treturn [pool, backup_pool]\n"
        + shop + "\t\tnew_items.append(type)\n\treturn new_items\n"
        + "func probe_drop(unit, item_chance):\n" + drop + "\treturn consumable_drop_chance\n"
        + "func crate_tier(unit):\n\tvar consumable_tier\n"
        + crate_tier.replace("\t\t\t", "\t") + "\treturn consumable_tier\n"
    )


def probes(tmp):
    service_probe(tmp)
    main = (GAME / "main.gd").read_text()
    gold = fragment(main, "\tvar wave_factor = RunData.current_wave * 0.015", "\tif entity_type == EntityType.ENEMY and not")
    crate = fragment(main, "func spawn_consumables(", "\tvar consumable_to_spawn:")
    crate = crate.replace("spawn_consumables(", "probe_crate(").replace("-> void", "-> float")
    pickup = fragment(main, "\t\tvar increase_effect: int = RunData.get_player_effect(Keys.increase_material_value", "\t\tvar boost =")
    credit = fragment(main, "\t\tvar player_gold: = [0, 0, 0, 0]", "\t\tfor i in RunData.get_player_count():\n\t\t\tRunData.add_gold(player_gold")
    common = (GAME / "singletons/run_data.gd").read_text()
    double = fragment(common, "func apply_common_gold_pickup_effects", "\n\t\tadd_tracked_value")
    chance = fragment(double, "get_player_effect(", "):").strip()
    (tmp / "loot.gd").write_text(
        'extends "res://main.gd"\nfunc probe_gold(unit):\n' + gold + "\treturn spawn_chance\n"
        + crate + "\treturn item_chance\nfunc probe_double(player_index):\n\treturn RunData." + chance + "\n"
        + "func probe_credit(gold, player_index, boost):\n" + pickup.replace("\t\t", "\t")
        + "\tvalue *= boost\n" + credit.replace("\n\t", "\n")[1:] + "\treturn player_gold[0]\n"
    )
    recycle = fragment(common, "\tvar base_recycling_value = weapon_data.value", "\tvar burn_bonus")
    ui = (GAME / "ui/menus/shop/shop_item.gd").read_text()
    ban = fragment(ui, "func ban_item()", "\tdeactivate()")
    base_shop = (GAME / "ui/menus/shop/base_shop.gd").read_text()
    debit = fragment(base_shop, "\t_reroll_count[player_index] += 1", "\tset_reroll_button_price(player_index)")
    price = fragment(base_shop, "\tif _free_rerolls[player_index] > 0 or _has_bonus_free_reroll", "\tvar reroll_button:")
    (tmp / "fees.gd").write_text(
        'extends "res://ui/menus/shop/base_shop.gd"\nfunc advance(player_index):\n'
        + debit + "func current(player_index):\n" + price + "\treturn _reroll_price[player_index]\n"
    )
    (tmp / "shop.gd").write_text(
        'extends "res://ui/menus/shop/shop_item.gd"\nfunc recycle(weapon_data):\n'
        + recycle.replace("get_player_effect(", "RunData.get_player_effect(").replace("current_wave", "RunData.current_wave")
        + "\treturn recycling_value\n" + ban.replace("ban_item()", "probe_ban()")
    )


def cases():
    for seed in (3, 4):
        for gold in (3, 4, 9):
            yield "reroll", "demon", 4, 6, seed, gold, 5
        yield "reroll", "demon", 4, 6, seed, 9, 6
    for name in ("well_rounded", "knight", "wildling", "bull"):
        for wave in (1, 2, 3, 4, 5, 6, 7, 8, 10, 15, 19, 20, 21, 25, 36, 81):
            for luck, danger, increase in ((-150, 0, 0), (0, 5, 0), (37, 6, 1), (500, 6, 0)):
                yield "tiers", name, wave, danger, luck, increase
    for name in ("well_rounded", "demon", "fisherman", "entrepreneur", "diver"):
        for wave in (1, 5, 10, 19, 20, 21, 35, 36, 50):
            for danger, coupons, weapon, recycling, reroll, free, bonus in (
                (0, 0, 0, 0, 0, 0, 0), (5, 1, -20, 25, -30, 2, 1),
                (6, 5, 30, 100, -95, 1, 0), (6, 0, -50, -30, 10, 0, 0),
            ):
                yield "prices", name, wave, danger, coupons, weapon, recycling, reroll, free, bonus
    for name in ("well_rounded", "wounded", "hunter", "cyborg", "golem", "mage", "chunky",
                 "arsonist", "time_shifter", "technomage", "baby", "builder", "gangster", "ranger",
                 "knight", "wildling", "vagabond", "bull", "fisherman", "engineer"):
        for wave in (2, 19, 20):
            yield "pools", name, wave, 6, 0, 0, int(wave != 2)
    yield "pools", "mad_scientist", 12, 6, 0, 3, 1
    yield "pools", "beast_master", 12, 6, 0, -3, 1
    yield "pools", "multitasker", 1, 6, 0, 0, 2
    for disabled in range(4):
        for evolution in (-3, -2, 2, 3):
            for danger in (0, 2):
                yield "pools", "well_rounded", 7, danger, disabled, evolution, 0
    for name in ("well_rounded", "fisherman", "gangster"):
        for mode in (0, 1):
            yield "tokens", name, 1, 6, mode
    for wave in (4, 5, 20, 21, 34, 36, 50):
        for luck, crates, spawned, horde, drops, inc, boost, harvest in (
            (-125, 0, 0, 0, -150, 0, 0, -12), (0, 0, 0, 1, 0, 20, 100, 0),
            (37, 50, 4, 0, 35, 50, 17, 21), (1200, -50, 9, 1, 100, 100, 50, 100),
        ):
            yield "loot", "well_rounded", wave, 6, luck, crates, spawned, horde, drops, inc, boost, harvest


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    tmp = tmp_path_factory.mktemp("economy")
    probes(tmp)
    shutil.copy(ROOT / "ocean/brotato/bridge/mod/res/mods-unpacked/rlbridge-headlessrl/rl_progress.gd", tmp)
    source, trace, exe = tmp / "input", tmp / "trace", tmp / "dump"
    samples = list(cases())
    source.write_text("".join(" ".join(map(str, row)) + "\n" for row in samples))
    prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
    engine = subprocess.run(
        [*prefix, GODOT, "--path", GAME, "--no-window", "--disable-audio", "--script", ORACLE / "economy.gd"],
        env=dict(os.environ, XDG_DATA_HOME=str(tmp / "data"), BROTATO_ORACLE_IN=str(source), BROTATO_ORACLE_OUT=str(trace)),
        capture_output=True, text=True, timeout=180,
    )
    assert engine.returncode == 0, engine.stderr[-2000:]
    errors = [part.splitlines()[:2] for part in engine.stderr.split("SCRIPT ERROR:")[1:]]
    assert all("platforms/steam.gd:" in "\n".join(lines) for lines in errors), errors[:8]
    meta, *rows = map(json.loads, trace.read_text().splitlines())
    assert meta["hash"] == "0a9011743f8b62e5f4505fd17ca61fc3621394ef"
    assert sorted(meta["dlcs"]) == ["abyssal_terrors", "primal_dread"]
    subprocess.run([os.getenv("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato",
                    "-o", exe, ORACLE / "economy_dump.cpp", "-lm"], cwd=ROOT, check=True, timeout=600)
    sim = subprocess.check_output([exe], input=source.read_text(), text=True, timeout=120)
    return list(zip(samples, rows, map(json.loads, sim.splitlines()), strict=True))


@pytest.mark.parametrize("mode", ["tiers", "prices", "pools", "tokens", "loot", "reroll"])
def test_economy_matches_engine(results, mode):
    comparisons = 0
    errors = []
    for sample, engine, sim in results:
        if sample[0] != mode:
            continue
        assert engine and engine.keys() == sim.keys(), sample
        for key, expected in engine.items():
            actual = sim[key]
            comparisons += 1
            if expected == actual:
                continue
            if mode == "pools" and isinstance(expected, list) and key != "rates":
                expected, actual = sorted(set(expected) - set(actual)), sorted(set(actual) - set(expected))
            errors.append(f"{sample} {key} Godot={expected} sim={actual}")
    report = ROOT / f"build/oracle/economy_{mode}.txt"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text("\n".join(errors) + "\n" if errors else f"PASS {comparisons}\n")
    assert comparisons and not errors, f"{report}\n" + "\n".join(errors[:8])
