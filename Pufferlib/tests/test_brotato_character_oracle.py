from __future__ import annotations

from collections import Counter
import json
import math
import os
import re
import struct
import subprocess
from pathlib import Path

import pytest

from tests.test_brotato_economy_oracle import service_probe

ROOT = Path(__file__).resolve().parents[1]
ORACLE = ROOT / "tests" / "oracle" / "character_start.gd"
DUMP = ROOT / "tests" / "oracle" / "character_start_dump.cpp"
REPORT = ROOT / "build" / "oracle" / "character_start_report.md"
TOL = 1e-3

GODOT = os.environ.get("BROTATO_GODOT", "")
GAME_ROOT = os.environ.get("BROTATO_GAME_ROOT", "")
pytestmark = pytest.mark.skipif(
    not GODOT or not Path(GODOT).exists() or not (Path(GAME_ROOT) / "project.godot").exists(),
    reason="needs BROTATO_GODOT (pinned engine) and BROTATO_GAME_ROOT",
)


@pytest.fixture(scope="module")
def oracle(tmp_path_factory) -> dict:
    out = tmp_path_factory.mktemp("character-oracle") / "character_start.jsonl"
    service_probe(out.parent)
    proc = subprocess.run(
        [GODOT, "--fixed-fps", "60", "--disable-render-loop", "--path", GAME_ROOT, "--no-window", "--disable-audio", "--script", str(ORACLE)],
        env=dict(os.environ, XDG_DATA_HOME=str(out.parent / "data"), BROTATO_ORACLE_OUT=str(out), BROTATO_ORACLE_DIFFICULTY="6"),
        capture_output=True, text=True, timeout=900,
    )
    assert proc.returncode == 0, proc.stderr[-2000:]
    errors = [part.splitlines()[:2] for part in proc.stderr.split("SCRIPT ERROR:")[1:]]
    assert all("platforms/steam.gd:" in "\n".join(lines) for lines in errors), errors[:8]
    rows = [json.loads(line) for line in out.read_text().splitlines() if line.strip()]
    assert rows and "metadata" in rows[0], "oracle wrote no metadata header"
    return {"metadata": rows[0]["metadata"], "characters": {r["character"]: r for r in rows[1:]}}


@pytest.fixture(scope="module")
def sim(oracle, tmp_path_factory) -> dict:
    exe = tmp_path_factory.mktemp("character-dump") / "character_start_dump"
    build = subprocess.run(
        [os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-ffp-contract=off", "-I.", "-Iocean/brotato",
         "-o", str(exe), str(DUMP), "-lm"],
        cwd=ROOT, capture_output=True, text=True, timeout=1800,
    )
    assert build.returncode == 0, build.stderr[-2000:]
    pairs = "".join("%s %s %s\n" % (c, r["weapons"][0]["id"] if r["weapons"] else "-", r["shop_weapon"])
                    for c, r in oracle["characters"].items())
    run = subprocess.run([str(exe)], input=pairs, capture_output=True, text=True, timeout=600)
    assert run.returncode == 0, run.stderr[-2000:]
    return {r["character"]: r for r in (json.loads(line) for line in run.stdout.splitlines())}


def different(a, b):
    if isinstance(a, (float, int)) and isinstance(b, (float, int)):
        return abs(a - b) > TOL
    if isinstance(a, list) and isinstance(b, list):
        return len(a) != len(b) or any(different(x, y) for x, y in zip(a, b))
    return a != b


def profile_lists(god):
    fx = god["effects"]
    lists = {k: god[k] for k in (
        "starting_weapons", "mods", "rows", "wanted_tags", "banned_items",
        "banned_meca_stats", "banned_item_groups", "banned_upgrades", "banned_consumables",
        "conversions", "cursed_items", "mutant_items",
    )}
    for name in ("explode", "puddle"):
        lists[name] = [god[name]] if god[name] else []
    lists["applied"] = god["applied"]
    lists["first_link"] = [link for link in fx["stat_links"]
                           if link[0].startswith("stat_") and
                           (link[2].startswith("stat_") or link[2] == "materials")][:1]
    starts = [(item, cursed) for cursed, name in enumerate(("starting_item", "cursed_starting_item"))
              for item, n in fx[name] for _ in range(n)]
    lists["start_items"] = [item for item, _ in starts]
    lists["start_curses"] = [flag for _, flag in starts]
    lists["effect_weapons"] = [w for w, n in fx["starting_weapon"] for _ in range(n)]
    for name, value in fx.items():
        if isinstance(value, list) and name not in (
            "starting_item", "cursed_starting_item", "starting_weapon", "explode_on_hit",
            "convert_stats_end_of_wave", "convert_stats_half_wave", "fire_puddle_on_burning_death",
        ):
            lists[name] = value
    return lists


def character_diffs(god, sim):
    diffs = []

    def check(field, a, b):
        if different(a, b):
            diffs.append(f"{field}: Godot {str(a)[:180]} 仿真 {str(b)[:180]}")

    for name in ("character", "weapons", "weapon_slots", "weapon_slot_limit", "slot_trace",
                 "free_slots", "sets", "hp", "gold", "level", "xp_need", "burn", "fog",
                 "live", "counters", "curse_factor", "curse_rolls", "upgrades"):
        check(name, god[name], sim[name])
    check("max_hp", god["hp"], sim["max_hp"])
    check("complete", 1, sim["complete"])
    check("name", god["character"].removeprefix("character_"), sim["name"])
    check("items", sorted(i for i in god["items"] if not i.startswith("character_")), sorted(sim["items"]))
    fx = god["effects"]
    stats = god["stats"]
    capped = god["capped"]
    check("starting_weapon", god["weapons"][0]["id"] if god["weapons"] else "-", sim["starting_weapon"])
    for name in ("counts", "terrain"):
        check(name, god[name], sim[name])
    check("temporary", {k: v for k, v in god["temporary"].items() if k.startswith("stat_")}, sim["temporary"])
    for name, value in sim["derived"].items():
        check("derived." + name, stats[name], value)
    # bull_explosion_stats.tres:10–11，缓存的基础暴击率和倍率使用公牛爆炸参数。
    check("cached", [int(stats["stat_armor"]), capped["stat_dodge"] / 100, fx["accuracy"],
          sum(stats["stat_" + k + "_damage"] for k in ("melee", "ranged", "elemental")),
          0.03 + capped["stat_crit_chance"] / 100, 1.5, capped["stat_speed"],
          fx["structure_attack_speed"] + god["links"].get("structure_attack_speed", 0)], sim["cached"])
    check("generation", [fx["map_size"], fx["trees_start_wave"], fx["dig_sites"],
          len(fx["gain_stat_for_killed_enemies_in_zone"]), fx["poacher_zone_materials"]], sim["generation"])
    check("weapon_runtime", len(god["weapon_runtime"]), len(sim["weapon_runtime"]))
    for (attack, low, high, draw), (actual, cd) in zip(god["weapon_runtime"], sim["weapon_runtime"]):
        check("wpn_melee_atk", attack, actual)
        # weapon.gd:200,354–371，Godot 可能已处理首帧冷却。
        if not (low - 1 - TOL <= draw <= high + TOL and low - TOL <= cd <= high + TOL):
            diffs.append(f"wpn_cd: [{low}, {high}] Godot {draw} 仿真 {cd}")
    check("restrictions", [fx[k] for k in ("no_melee_weapons", "no_ranged_weapons",
          "min_weapon_tier", "max_weapon_tier", "hp_shop", "next_level_xp_needed")], sim["restrictions"])
    for group in ("stats", "capped", "links"):
        for name in god[group].keys() | sim[group].keys():
            check(group + "." + name, god[group].get(name, 0), sim[group].get(name, 0))
    expected = profile_lists(god)
    for name in expected.keys() | sim["lists"].keys():
        a, b = expected.get(name, []), sim["lists"].get(name, [])
        if name.startswith("banned_") or name in ("cursed_items", "mutant_items", "stat_links"):
            a, b = sorted(a), sorted(b)
        if name == "enemy_percent_damage_taken":
            b = [entry[:-1] + [color_hex(entry[-1])] for entry in b]
        check(name, a, b)
    scalars = {k: v for k, v in fx.items() if isinstance(v, (int, float))}
    scalars["fog_visibility"] = god["fog"][1]
    for name in ("hp_cap", "speed_cap", "crit_chance_cap"):
        scalars[name] = struct.unpack("f", struct.pack("f", scalars[name]))[0]
    # bt_turret_rank 和 bt_spawn_structures 以 0 表示没有炮塔数量限制。
    if scalars["max_turret_count"] == 99999999:
        scalars["max_turret_count"] = 0
    for name in scalars.keys() | sim["effects"].keys():
        check("effects." + name, scalars.get(name, 0), sim["effects"].get(name, 0))
    for name, value in fx.items():
        if isinstance(value, str) and name != "burn_chance":
            diffs.append(f"未分类的效果资源 {name}")
        if isinstance(value, dict):
            check(name, value, {})
    for source in (god, sim):
        mapping = source["mapping"]
        if not fx["effect_mixing_up_wave"]:
            check("mapping", [], mapping)
            continue
        # zone_service.gd:90–124，首尾固定，中间最多交换四对波次。
        check("mapping", list(range(1, 21)), sorted(mapping))
        if mapping and (mapping[0] != 1 or mapping[-1] != 20 or
                        sum(i != w for i, w in enumerate(mapping, 1)) > 8 or
                        any(abs(i-w) > 3 or mapping[w-1] != i for i, w in enumerate(mapping, 1))):
            diffs.append(f"mapping: {mapping}")
    return diffs


def color_hex(value):
    r, g, b, a = map(float, value.removeprefix("Color(").removesuffix(")").split(","))
    return "".join(f"{round(channel * 255):02x}" for channel in (a, r, g, b))


def shop_diffs(god, sim):
    diffs = []
    for k in god.keys() | sim.keys():
        if k == "evolution":
            continue
        if k == "pools":
            for source, other in ((god, sim), (sim, god)):
                evo = source["evolution"]
                context = "3" if evo > 2 else "-3" if evo < -2 else "2"
                for key, pool in source[k].items():
                    reference = other[k][key.replace("actual:", context + ":")]
                    if pool != reference:
                        diffs.append(f"候选池 {key} 进化值 {evo} 差异 {sorted(set(pool) ^ set(reference))}")
            continue
        if k == "offers":
            continue
        if god[k] == sim[k]:
            continue
        if isinstance(god[k], dict):
            for name in god[k].keys() | sim[k].keys():
                a, b = god[k].get(name), sim[k].get(name)
                if a != b:
                    diffs.append(f"{k}.{name}: Godot {str(a)[:100]} 仿真 {str(b)[:100]}")
        else:
            diffs.append(f"{k}: Godot {god[k]} 仿真 {sim[k]}")
    return diffs


def histogram(shop):
    counts = Counter()
    assert len(shop["offers"]) == 96
    for offers in shop["offers"]:
        assert len(offers) == shop["slots"] == 4
        for i, (name, tier, cursed, meca, mutant) in enumerate(offers):
            kind = name.split("_", 1)[0]
            assert kind in ("item", "weapon")
            counts["id", name] += 1
            counts["slot", i, kind] += 1
            counts["tier", kind, tier] += 1
            counts["cursed", kind] += int(cursed)
            counts["meca", kind] += int(meca)
            counts["mutant", kind] += int(mutant)
    return counts


def distribution_diffs(a, b):
    # 两个独立频数之差的方差上界取频数和，稀疏类别另留离散余量。
    return [f"{k}: Godot {a[k]} 仿真 {b[k]}" for k in sorted(a.keys() | b.keys())
            if abs(a[k] - b[k]) > max(10, 5 * math.sqrt(a[k] + b[k]))]


def test_wave_one_shop_rules(oracle, sim):
    failures = {c: diff for c, g in oracle["characters"].items()
                if (diff := shop_diffs(g["shop"], sim[c]["shop"]))}
    assert not failures, failures


def test_wave_one_shop_distribution(oracle, sim):
    total_g, total_s = Counter(), Counter()
    failures = {}
    for c, g in oracle["characters"].items():
        a, b = histogram(g["shop"]), histogram(sim[c]["shop"])
        total_g.update(a)
        total_s.update(b)
        if diff := distribution_diffs(a, b):
            failures[c] = diff
    if diff := distribution_diffs(total_g, total_s):
        failures["全部角色"] = diff
    assert not failures, failures



def test_oracle_covers_every_character(oracle):
    assert oracle["metadata"]["engine"]["hash"] == "0a9011743f8b62e5f4505fd17ca61fc3621394ef"
    assert oracle["metadata"]["difficulty"] == 6
    assert sorted(oracle["metadata"]["dlcs"]) == ["abyssal_terrors", "primal_dread"]
    assert len(oracle["characters"]) == oracle["metadata"]["characters"] == 74


def test_supported_characters_match_engine(oracle, sim):
    assert sim.keys() == oracle["characters"].keys()
    supported = [c for c, r in sim.items() if r["supported"]]
    failures = {c: character_diffs(oracle["characters"][c], sim[c]) for c in supported}
    failures = {c: d for c, d in failures.items() if d}
    lines = ["# character run-start parity", "",
             "supported %d / %d, mismatching %d" % (len(supported), len(sim), len(failures)), ""]
    for c in sorted(sim):
        state = "unsupported" if c not in supported else ("FAIL" if c in failures else "PASS")
        lines.append("- %s: %s" % (c, state))
        lines += ["  - " + d for d in failures.get(c, [])]
    REPORT.parent.mkdir(parents=True, exist_ok=True)
    REPORT.write_text("\n".join(lines) + "\n")
    print("character oracle: supported %d / %d, mismatching %d (report %s)"
          % (len(supported), len(sim), len(failures), REPORT))
    assert len(supported) == 74
    assert not failures, "\n".join("%s: %s" % (c, "; ".join(d)) for c, d in failures.items())


def test_character_field_coverage(sim):
    fields = {"BtCharacterDef": set(), "BtState": set()}
    for line in (ORACLE.parent / "character_fields.tsv").read_text().splitlines()[1:]:
        struct_name, names, previous, current, verification = line.split("\t")
        assert previous in {"是", "否", "部分"} and current and verification
        for name in names.split():
            assert name not in fields[struct_name], name
            fields[struct_name].add(name)
    source = (ROOT / "ocean/brotato/brotato_characters.h").read_text()
    definition = source.split("typedef struct BtCharacterDef {")[1].split("} BtCharacterDef;")[0]
    assert set(re.findall(r"(\w+);", definition)) == fields["BtCharacterDef"]
    state = (ROOT / "tests/brotato_state_fields.inc").read_text()
    assert fields["BtState"] <= set(re.findall(r'\{ "(\w+)", offsetof', state))
    changed = set().union(*(row["changed"] for row in sim.values()))
    assert changed <= fields["BtState"], sorted(changed - fields["BtState"])
