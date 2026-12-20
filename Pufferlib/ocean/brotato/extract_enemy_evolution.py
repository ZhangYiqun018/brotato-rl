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
  * dlcs/dlc_2/dlc_2_data.gd
  * entities/gpe/acid_puddle, entities/gpe/petrol_puddle (.gd exports + the
    .tscn overrides, the CircleShape2D radius, the node scale), global/gpe_spawner.gd
    (pool caps and size consts), the charging behaviours' puddle period
  * dlcs/dlc_2/dlc_2_data.gd
        :208-233 meca_stat_categories, :299-333 get_meca_stat_value over the
                ItemService.upgrades value cache, MECA_STAT_MAX_RANK,
                DAMAGE_PER_EVOLUTION_COUNT, CRIT_DAMAGE_PER_EVOLUTION_COUNT

Rows follow the exact BT_KINDS order, re-derived from extract_gameplay.build().

Usage::

    python3 ocean/brotato/extract_enemy_evolution.py \\
        --game-root /path/brotato_v1.2_recovered \\
        [--write ocean/brotato/brotato_enemy_evolution.h]
"""
import argparse
import math
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_gameplay as G  # noqa: E402
import extract_physics as physics  # noqa: E402
import extract_upgrades as U  # noqa: E402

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


MECA_TIER_LAST = 3  # Tier.LEGENDARY (item_parent_data.gd:4)


def _godot_round(x):
    """Math::round: half away from zero."""
    return math.floor(x + 0.5) if x >= 0 else -math.floor(-x + 0.5)


def read_meca(game_root):
    """meca_stat_categories as core stat ids, and get_meca_stat_value for every
    rank: tier_position = (rank-1)*LEGENDARY/(MAX_RANK-1), lerp between the two
    tiers' values in the ItemService.upgrades cache (a later upgrade of the same
    tier and key overwrites an earlier one; a missing tier falls back to tier 0,
    then 0.0), round."""
    text = _read(os.path.join(game_root, "dlcs/dlc_2/dlc_2_data.gd"))
    enum = re.search(r"enum MecaStatCategory\{([^}]*)\}", text)
    if not enum:
        raise G.ExtractError("dlc_2_data.gd: enum MecaStatCategory")
    names = [n.strip() for n in enum.group(1).split(",") if n.strip()]
    block = re.search(r"var meca_stat_categories: Dictionary = \{(.*?)\n\}", text, re.S)
    if not block:
        raise G.ExtractError("dlc_2_data.gd: meca_stat_categories")
    cats = []
    for name, body in re.findall(r"MecaStatCategory\.(\w+):\s*\[(.*?)\]", block.group(1), re.S):
        stats = []
        for key in re.findall(r"Keys\.(\w+)_hash", body):
            if key not in U.STAT_ID:
                raise G.ExtractError("meca_stat_categories: %s has no core stat id" % key)
            stats.append(U.STAT_ID[key])
        cats.append((name, stats))
    if [c[0] for c in cats] != names:
        raise G.ExtractError("meca_stat_categories order %r != enum %r" % ([c[0] for c in cats], names))
    max_rank = _scalar(text, "MECA_STAT_MAX_RANK", "dlc_2_data.gd", int)
    resolver = physics.Resolver([game_root])
    cache = {}
    for index, path in enumerate(U.read_pool(game_root)):
        row = U.read_upgrade(resolver, resolver.parse(path), path, "ItemService.upgrades[%d]" % index)
        for eff in row["effects"]:
            cache.setdefault(row["tier"], {})[eff["key"]] = eff["value"]
    keys = {sid: key for sid, key, _n in U.CORE_STATS}

    def tier_value(sid, tier):
        for wanted in (tier, 0):
            if keys[sid] in cache.get(wanted, {}):
                return cache[wanted][keys[sid]]
        return 0.0

    values = {}
    for _name, stats in cats:
        for sid in stats:
            row = []
            for rank in range(1, max_rank + 1):
                pos = float(rank - 1) * MECA_TIER_LAST / (max_rank - 1)
                lower = int(math.floor(pos))
                upper = min(lower + 1, MECA_TIER_LAST)
                lo, hi = tier_value(sid, lower), tier_value(sid, upper)
                row.append(int(_godot_round(lo + (hi - lo) * (pos - lower))))
            values[sid] = row
    return {
        "cats": cats, "max_rank": max_rank, "values": values,
        "damage_per": _scalar(text, "DAMAGE_PER_EVOLUTION_COUNT", "dlc_2_data.gd"),
        "crit_per": _scalar(text, "CRIT_DAMAGE_PER_EVOLUTION_COUNT", "dlc_2_data.gd"),
    }


PUDDLE_EXPORTS = {
    "acid": ("damage_per_tick", "damage_increase_each_wave", "tick_interval",
             "dot_duration_after_exit", "spawn_duration", "despawn_duration", "lifetime"),
    "petrol": ("spawn_duration", "despawn_duration", "lifetime"),
}


def read_puddles(game_root):
    """The two evolution puddles: script exports overridden by the scene root,
    the circle radius, the root node's scale, the sprite count (init's
    rand_range(0, size - 1)), and gpe_spawner.gd's pool caps and size consts."""
    out = {}
    for name in ("acid", "petrol"):
        gd = _read(os.path.join(game_root, "entities/gpe/%s_puddle/%s_puddle.gd" % (name, name)))
        tscn_path = os.path.join(game_root, "entities/gpe/%s_puddle/%s_puddle.tscn" % (name, name))
        tscn = _read(tscn_path)
        root = re.search(r'\[node name="%s_puddle" type="Area2D"\]\n(.*?)\n\n' % name, tscn, re.S)
        if not root:
            raise G.ExtractError("%s: root Area2D node" % tscn_path)
        props = {}
        for key in PUDDLE_EXPORTS[name]:
            m = re.search(r"^%s = (-?[0-9.]+)$" % key, root.group(1), re.M)
            props[key] = float(m.group(1)) if m else _scalar(gd, key, "%s_puddle.gd" % name)
        scale = re.search(r"^scale = Vector2\( ([0-9.]+), ([0-9.]+) \)$", root.group(1), re.M)
        if not scale:
            raise G.ExtractError("%s: root scale" % tscn_path)
        props["scale_x"], props["scale_y"] = float(scale.group(1)), float(scale.group(2))
        radius = re.findall(r'\[sub_resource type="CircleShape2D" id=\d+\]\nradius = ([0-9.]+)', tscn)
        if len(radius) != 1:
            raise G.ExtractError("%s: expected one CircleShape2D" % tscn_path)
        props["radius"] = float(radius[0])
        sprites = re.search(r"^puddle_sprites = \[([^\]]*)\]$", root.group(1), re.M)
        props["sprites"] = len(re.findall(r"ExtResource", sprites.group(1))) if sprites else 0
        out[name] = props
    gpe = _read(os.path.join(game_root, "global/gpe_spawner.gd"))
    for name in ("acid", "petrol"):
        out[name]["max"] = _scalar(gpe, "max_%s_puddles" % name, "gpe_spawner.gd", int)
        for size in ("NORMAL", "SMALL"):
            m = re.search(r"const %s_%s_SCALE = Vector2\(([0-9.]+), ([0-9.]+)\)" % (size, name.upper()), gpe)
            if not m or m.group(1) != m.group(2):
                raise G.ExtractError("gpe_spawner.gd: %s_%s_SCALE" % (size, name.upper()))
            out[name][size.lower()] = float(m.group(1))
    periods = set()
    for path in ("charging_attack_behavior.gd", "charging_attack_with_warning_line.gd"):
        text = _read(os.path.join(game_root, "entities/units/enemies/attack_behaviors", path))
        found = re.findall(r"_move_locked and _frame_counter % (\d+) == 0", text)
        if len(found) != 1:
            raise G.ExtractError("%s: the puddle period" % path)
        periods.add(int(found[0]))
    if len(periods) != 1:
        raise G.ExtractError("charging behaviours disagree on the puddle period: %r" % periods)
    out["charge_period"] = periods.pop()
    return out


def extract(args):
    data = G.build(args)
    resolver = data["resolver"]
    order = sorted(data["enemy_kinds"], key=lambda s: data["kind_index"][s])

    camp, rolls, trail = [], [], []
    for scene in order:
        rnode = physics.flatten_scene(resolver, scene, {}).get(".") or {}
        stem = data["scene_stem"](scene)
        meca = G.get_bool(rnode, "_is_meca", False)
        mutant = G.get_bool(rnode, "_is_mutant", False)
        if meca and mutant:
            raise G.ExtractError("%s: both _is_meca and _is_mutant" % scene)
        camp.append((1 if meca else (2 if mutant else 0), stem))
        rolls.append((0 if G.get_bool(rnode, "is_loot", False) else 1, stem))
        script = rnode.get("script")
        trail.append((1 if isinstance(script, tuple) and script[1].endswith("/ankylosaurus.gd") else 0, stem))

    zones = []
    for z in sorted(data["elite_camps"]):
        camps = data["elite_camps"][z]
        zones.append(1 if any(c != "neutral" for c in camps) else 0)

    eb = os.path.join(args.game_root, "effect_behaviors")
    scene_gd = os.path.join(eb, "scenes", "evolution_scene_effect_behavior.gd")
    scene_tscn = os.path.join(eb, "scenes", "evolution_scene_effect_behavior.tscn")
    text = _read(scene_gd)
    overrides = _read(scene_tscn) if os.path.isfile(scene_tscn) else ""
    anky = _read(os.path.join(args.game_root, "entities/units/enemies/jungle/basic/ankylosaurus/ankylosaurus.gd"))
    for line in ("if _is_mutant and _is_charmed == false:",
                 "if not is_instance_valid(acid_puddle):",
                 "acid_puddle = Utils.get_scene_node()._gpe_spawner.get_new_acid_puddle_at_pos(global_position, false, false)",
                 "acid_puddle = null"):
        if line not in anky:
            raise G.ExtractError("ankylosaurus.gd drifted: %r" % line)
    if not any(v for v, _s in trail):
        raise G.ExtractError("no scene runs ankylosaurus.gd")
    out = {"camp": camp, "rolls": rolls, "zones": zones, "trail": trail}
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
    out["meca"] = read_meca(args.game_root)
    out["puddles"] = read_puddles(args.game_root)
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
    L.append("/* ankylosaurus.gd:18-30: a mutant one keeps one acid puddle at its feet. */")
    L.append("BT_TABLE unsigned char BT_KIND_ACID_TRAIL[BT_NKINDS] = {")
    L.append("    " + ", ".join("%du" % v for v, _s in data["trail"]))
    L.append("};")
    L.append("")
    L.append("/* zone_service.gd:343-346 has_evolved_elites, per zone id. */")
    L.append("#define BT_EVO_NZONES %d" % len(data["zones"]))
    L.append("BT_TABLE unsigned char BT_ZONE_EVO_ELITES[BT_EVO_NZONES] = { %s };"
             % ", ".join("%du" % v for v in data["zones"]))
    L.append("")
    meca = data["meca"]
    flat = [sid for _n, stats in meca["cats"] for sid in stats]
    L.append("/* dlc_2_data.gd meca stats: MecaStatCategory order, each category's core")
    L.append(" * stat ids in BT_MECA_STATS[first..first+count), and get_meca_stat_value")
    L.append(" * per BT_MECA_STATS entry and rank 1..MECA_STAT_MAX_RANK. */")
    L.append("#define BT_MECA_STAT_MAX_RANK %d" % meca["max_rank"])
    L.append("#define BT_MECA_DAMAGE_PER_POWER %s" % f(meca["damage_per"]))
    L.append("#define BT_MECA_CRIT_PER_POWER %s" % f(meca["crit_per"]))
    L.append("#define BT_MECA_NCATS %d" % len(meca["cats"]))
    L.append("#define BT_MECA_NSTATS %d" % len(flat))
    for i, (name, _s) in enumerate(meca["cats"]):
        L.append("#define BT_MECA_CAT_%s %d" % (name, i))
    first, firsts = 0, []
    for _n, stats in meca["cats"]:
        firsts.append(first)
        first += len(stats)
    L.append("BT_TABLE unsigned char BT_MECA_CAT_FIRST[BT_MECA_NCATS] = { %s };"
             % ", ".join("%du" % v for v in firsts))
    L.append("BT_TABLE unsigned char BT_MECA_CAT_COUNT[BT_MECA_NCATS] = { %s };"
             % ", ".join("%du" % len(s) for _n, s in meca["cats"]))
    L.append("BT_TABLE unsigned char BT_MECA_STATS[BT_MECA_NSTATS] = { %s };"
             % ", ".join("%du" % v for v in flat))
    pud = data["puddles"]
    L.append("/* The evolution puddles (entities/gpe acid_puddle and petrol_puddle,")
    L.append(" * gpe_spawner.gd): index 0 acid, 1 petrol. */")
    L.append("#define BT_PUDDLE_CHARGE_PERIOD %d" % pud["charge_period"])
    L.append("#define BT_ACID_DAMAGE_PER_TICK %sf" % f(pud["acid"]["damage_per_tick"]))
    L.append("#define BT_ACID_DAMAGE_PER_WAVE %sf" % f(pud["acid"]["damage_increase_each_wave"]))
    L.append("#define BT_ACID_TICK_INTERVAL %sf" % f(pud["acid"]["tick_interval"]))
    L.append("#define BT_ACID_DOT_AFTER_EXIT %sf" % f(pud["acid"]["dot_duration_after_exit"]))
    for key, field in (("MAX", "max"), ("SPRITES", "sprites")):
        L.append("BT_TABLE int BT_PUDDLE_%s[2] = { %d, %d };"
                 % (key, pud["acid"][field], pud["petrol"][field]))
    for key, field in (("LIFETIME", "lifetime"), ("SPAWN_DUR", "spawn_duration"),
                       ("DESPAWN_DUR", "despawn_duration"), ("RADIUS", "radius"),
                       ("BASE_SX", "scale_x"), ("BASE_SY", "scale_y"),
                       ("NORMAL", "normal"), ("SMALL", "small")):
        L.append("BT_TABLE float BT_PUDDLE_%s[2] = { %sf, %sf };"
                 % (key, f(pud["acid"][field]), f(pud["petrol"][field])))
    L.append("")
    L.append("BT_TABLE short BT_MECA_STAT_VALUE[BT_MECA_NSTATS][BT_MECA_STAT_MAX_RANK] = {")
    for sid in flat:
        L.append("    { %s },  /* %s */" % (", ".join(str(v) for v in meca["values"][sid]),
                                          U.STAT_KEYS[sid]))
    L.append("};")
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
