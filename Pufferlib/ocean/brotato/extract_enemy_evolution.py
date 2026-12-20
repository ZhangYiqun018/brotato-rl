#!/usr/bin/env python3
"""Emit the DLC 2 evolved-enemy tables + tuning constants for brotato_enemy_evolution.h.

SOURCE (recovered single-pack v1.2)

  * effect_behaviors/scenes/evolution_scene_effect_behavior.gd
        :4-16   the meca / mutant boost exports (the .tscn stores none of them)
        :21-24  THRESHOLD_BOSS_EVOLUTION, MAX_EVOLUTION_HP_BOOST,
                MAX_EVOLUTION_FOR_BOOST, MAX_EVOLUTION_FOR_MUTANT_DAMAGE_BOOST
        :106-146 the enemy_respawned handler: it returns for `enemy.stats in
                _loot_alien_stats` (the zone's loot_alien_groups, i.e. the
                scenes exporting is_loot, as brotato_enemy_curse.h reads them)
  * effect_behaviors/enemies/meca_enemy_effect_behavior.gd:4 and
    mutant_enemy_effect_behavior.gd:4  the gold modifiers
  * global/team_evolution.gd:14  ELITE_CHANCE_MULTIPLIER
  * entities/units/enemies/enemy.gd  _is_meca / _is_mutant scene exports
  * zones/*/zone_*_data.tres  meca_elites / mutant_elites
        (zone_service.gd:343-346 has_evolved_elites)

Rows follow the exact BT_KINDS order, re-derived from extract_gameplay.build().

Usage::

    python3 ocean/brotato/extract_enemy_evolution.py \\
        --game-root /path/brotato_v1.2_recovered \\
        [--write ocean/brotato/brotato_enemy_evolution.h]
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_gameplay as G  # noqa: E402
import extract_physics as physics  # noqa: E402

BEGIN = "/* ===================== BEGIN GENERATED ====================="
END = "/* ====================== END GENERATED ====================== */"


def _read(path):
    with open(path, encoding="utf-8") as fh:
        return fh.read()


def _scalar(text, key, where, cast=float):
    m = re.search(r"\b%s\s*(?::\s*[A-Za-z_]*)?\s*=\s*(-?[0-9]+(?:\.[0-9]+)?)" % re.escape(key), text)
    if not m:
        raise G.ExtractError("%s: %s not found" % (where, key))
    return cast(m.group(1))


BOOSTS = (
    ("hp_boost_meca", int), ("hp_boost_per_evolution_meca", int),
    ("damage_boost_meca_min", int), ("damage_boost_meca_max", int),
    ("speed_boost_meca_min", int), ("speed_boost_meca_max", int),
    ("hp_boost_mutant", int), ("hp_boost_per_evolution_mutant", float),
    ("damage_boost_mutant_min", int), ("damage_boost_mutant_max", int),
    ("speed_boost_mutant_min", int), ("speed_boost_mutant_max", int),
)
CONSTS = (
    ("THRESHOLD_BOSS_EVOLUTION", int), ("MAX_EVOLUTION_HP_BOOST", int),
    ("MAX_EVOLUTION_FOR_BOOST", float), ("MAX_EVOLUTION_FOR_MUTANT_DAMAGE_BOOST", float),
)


DLC2_KEYS = (
    "base_item_meca_chance", "max_meca_item_chance", "meca_item_chance_scale",
    "dismantle_base_price", "evolution_fruit_base_chance", "mutation_fruit_chance",
    "meca_parts_chance", "mutation_fruit_pity_scale", "mutation_fruit_chance_decrease",
    "mutation_fruit_chance_decrease_every_x_waves", "mutation_fruit_min_chance",
    "mutation_fruit_min_items", "evolution_drop_diminishing",
)
# my_id -> core consumable kind (brotato_loot.h BT_CONS_*)
EVO_CONSUMABLES = (
    ("meca_consumable_fruit", "items/consumables/meca_fruit/meca_fruit_data.tres"),
    ("mutant_consumable_fruit", "items/consumables/mutant_fruit/mutant_fruit_data.tres"),
    ("mutation_consumable_fruit", "items/consumables/mutation_fruit/mutation_fruit_data.tres"),
    ("meca_parts_consumable", "items/consumables/meca_parts/meca_parts_data.tres"),
)


def read_dlc2(game_root):
    """dlc_2_data.gd export defaults overridden by the shipped dlc_2_data.tres
    (a stored property wins over the script default it shadows)."""
    text = _read(os.path.join(game_root, "dlcs/dlc_2/dlc_2_data.gd"))
    out = {}
    for key in DLC2_KEYS:
        m = re.search(r"^export[^\n]*var[ \t]+%s[ \t]*:?[^\n=]*=[ \t]*(-?[0-9.]+)" % key, text, re.M)
        if not m:
            raise G.ExtractError("dlc_2_data.gd: export %s" % key)
        out[key] = float(m.group(1))
    props = physics.parse_file(os.path.join(game_root, "dlcs/dlc_2/dlc_2_data.tres")).root_props
    for key in DLC2_KEYS:
        raw = props.get(key)
        if raw is not None:
            out[key] = float(raw)
    return out


def extract(args):
    data = G.build(args)
    resolver = data["resolver"]
    order = sorted(data["enemy_kinds"], key=lambda s: data["kind_index"][s])

    camp, rolls = [], []
    for scene in order:
        rnode = physics.flatten_scene(resolver, scene, {}).get(".") or {}
        stem = data["scene_stem"](scene)
        meca = G.get_bool(rnode, "_is_meca", False)
        mutant = G.get_bool(rnode, "_is_mutant", False)
        if meca and mutant:
            raise G.ExtractError("%s: both _is_meca and _is_mutant" % scene)
        camp.append((1 if meca else (2 if mutant else 0), stem))
        rolls.append((0 if G.get_bool(rnode, "is_loot", False) else 1, stem))

    zones = []
    for z in sorted(data["elite_camps"]):
        camps = data["elite_camps"][z]
        zones.append(1 if any(c != "neutral" for c in camps) else 0)

    eb = os.path.join(args.game_root, "effect_behaviors")
    scene_gd = os.path.join(eb, "scenes", "evolution_scene_effect_behavior.gd")
    scene_tscn = os.path.join(eb, "scenes", "evolution_scene_effect_behavior.tscn")
    text = _read(scene_gd)
    overrides = _read(scene_tscn) if os.path.isfile(scene_tscn) else ""
    out = {"camp": camp, "rolls": rolls, "zones": zones}
    for key, cast in BOOSTS:
        if re.search(r"^%s\s*=" % key, overrides, re.M):
            out[key] = _scalar(overrides, key, scene_tscn, cast)
        else:
            out[key] = _scalar(text, key, scene_gd, cast)
    for key, cast in CONSTS:
        out[key] = _scalar(text, key, scene_gd, cast)
    out["meca_gold"] = _scalar(_read(os.path.join(eb, "enemies", "meca_enemy_effect_behavior.gd")),
                               "MECA_ENEMIES_BONUS_GOLD", "meca_enemy_effect_behavior.gd")
    out["mutant_gold"] = _scalar(_read(os.path.join(eb, "enemies", "mutant_enemy_effect_behavior.gd")),
                                 "MUTANT_ENEMIES_BONUS_GOLD", "mutant_enemy_effect_behavior.gd")
    out["dlc2"] = read_dlc2(args.game_root)
    out["camp_lock"] = _scalar(_read(os.path.join(args.game_root, "singletons", "item_service.gd")),
                               "EVOLUTION_CAMP_LOCK_THRESHOLD", "item_service.gd")
    sounds = []
    for cid, path in EVO_CONSUMABLES:
        props = physics.parse_file(os.path.join(args.game_root, path)).root_props
        if G.get_str(props, "my_id", "") != cid:
            raise G.ExtractError("%s: my_id is not %s" % (path, cid))
        sounds.append((cid, len(re.findall(r"ExtResource", props.get("pickup_sounds", "") or ""))))
    out["sounds"] = sounds
    values = []
    for name, path, key in (("MECA_FRUIT", "items/consumables/meca_fruit/meca_fruit_effect.tres", "stat_evolution"),
                            ("MUTANT_FRUIT", "items/consumables/mutant_fruit/mutant_fruit_effect.tres", "stat_evolution"),
                            ("MECA_PARTS", "items/consumables/meca_parts/meca_parts_effect.tres", "meca_parts")):
        props = physics.parse_file(os.path.join(args.game_root, path)).root_props
        if G.get_str(props, "key", "") != key:
            raise G.ExtractError("%s: key is not %s" % (path, key))
        values.append((name, G.get_int(props, "value", 0)))
    out["values"] = values
    out["elite_mult"] = _scalar(_read(os.path.join(args.game_root, "global", "team_evolution.gd")),
                                "ELITE_CHANCE_MULTIPLIER", "team_evolution.gd")
    return out


def render(data):
    f = G.fmt_float
    L = [BEGIN,
         " * extract_enemy_evolution.py -- DO NOT EDIT below; regenerate with",
         " *   python3 ocean/brotato/extract_enemy_evolution.py \\",
         " *       --game-root <recovered> --write <this file>",
         " * =========================================================== */",
         "",
         "/* evolution_scene_effect_behavior.gd:4-24 boost exports and constants,",
         " * the meca/mutant enemy behaviours' gold modifiers and",
         " * team_evolution.gd ELITE_CHANCE_MULTIPLIER. */"]
    for key, cast in BOOSTS:
        v = data[key]
        L.append("#define BT_EVO_%s %s" % (key.upper(), ("%sf" % f(v)) if cast is float else str(v)))
    for key, cast in CONSTS:
        v = data[key]
        name = key.replace("MAX_EVOLUTION_", "MAX_EVO_").replace("THRESHOLD_BOSS_EVOLUTION", "THRESHOLD_BOSS")
        L.append("#define BT_EVO_%s %s" % (name, ("%sf" % f(v)) if cast is float else str(v)))
    L.append("#define BT_EVO_MECA_BONUS_GOLD %sf" % f(data["meca_gold"]))
    L.append("#define BT_EVO_MUTANT_BONUS_GOLD %sf" % f(data["mutant_gold"]))
    L.append("#define BT_EVO_ELITE_CHANCE_MULT %sf" % f(data["elite_mult"]))
    L.append("")
    L.append("/* dlc_2_data.gd exports as the shipped dlc_2_data.tres sets them, and")
    L.append(" * item_service.gd EVOLUTION_CAMP_LOCK_THRESHOLD. */")
    for key in DLC2_KEYS:
        L.append("#define BT_DLC2_%s %sf" % (key.upper(), f(data["dlc2"][key])))
    L.append("#define BT_EVO_CAMP_LOCK_THRESHOLD %sf" % f(data["camp_lock"]))
    L.append("/* pickup_sounds sizes (consumable.gd:9 get_rand_element). */")
    for cid, n in data["sounds"]:
        L.append("#define BT_EVO_SOUNDS_%s %du" % (cid.upper(), n))
    L.append("/* the consumables' effect values (stat_evolution / meca_parts). */")
    for name, v in data["values"]:
        L.append("#define BT_EVO_VALUE_%s %d" % (name, v))
    L.append("")
    L.append("/* The scene's _is_meca / _is_mutant exports: 0 none, 1 meca, 2 mutant. */")
    L.append("BT_TABLE unsigned char BT_KIND_EVO_SCENE[BT_NKINDS] = {")
    for v, stem in data["camp"]:
        L.append("    %du,  /* %s */" % (v, stem))
    L.append("};")
    L.append("")
    L.append("/* evolution_scene_effect_behavior.gd:107 the loot-alien return: 0 = never")
    L.append(" * evolves and draws nothing. */")
    L.append("BT_TABLE unsigned char BT_KIND_EVO_ROLLS[BT_NKINDS] = {")
    for v, stem in data["rolls"]:
        L.append("    %du,  /* %s */" % (v, stem))
    L.append("};")
    L.append("")
    L.append("/* zone_service.gd:343-346 has_evolved_elites, per zone id. */")
    L.append("#define BT_EVO_NZONES %d" % len(data["zones"]))
    L.append("BT_TABLE unsigned char BT_ZONE_EVO_ELITES[BT_EVO_NZONES] = { %s };"
             % ", ".join("%du" % v for v in data["zones"]))
    L.append(END)
    return "\n".join(L) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-root", required=True)
    ap.add_argument("--write", default=None)
    args = ap.parse_args()

    class A:
        pass
    a = A()
    a.game_root = args.game_root
    block = render(extract(a))
    if args.write:
        src = _read(args.write)
        begin = src.index(BEGIN)
        end = src.index("\n", src.index(END)) + 1
        open(args.write, "w", encoding="utf-8", newline="\n").write(src[:begin] + block + src[end:])
    else:
        sys.stdout.write(block)
    return physics.report_gaps("extract_enemy_evolution")


if __name__ == "__main__":
    sys.exit(main())
