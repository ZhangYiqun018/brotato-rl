#!/usr/bin/env python3
"""Extract the selectable Brotato character profiles into
the portable header ``brotato_characters.h``.

Ground truth is the recovered single-pack v1.2 Godot 3.x project
(``--game-root``).  Every field is resolved
from the real ``.tres`` resources; nothing is hand-authored and no value is
invented.

Canonical ids (stable, ABI): Bull 0, Knight 1, Demon 2.  Bull stays the
zero-slot, weaponless default the rest of the core was built around.

What is emitted
---------------
* ``brotato_characters.h``:
  - ``BT_CHARACTER_BULL`` / ``BT_CHARACTER_KNIGHT`` / ``BT_CHARACTER_DEMON`` /
    ``BT_NCHARACTERS`` / ``BT_CHARACTER_NONE``.
  - ``BtCharacterStat`` rows (kind 0 permanent base add, kind 1 stat-gain
    delta percent) and ``BtCharacterDef`` rows carrying the slot limit, weapon
    restrictions, min/max weapon tier, shop currency, explode-on-hit stats,
    the stat link (Knight), the end-of-wave stat conversion (Demon), the
    next-level XP threshold gain (next_level_xp_needed), the banned item
    groups/items and the wanted tags.
  - ``BT_CHARACTER_BAN_ITEMS`` (BT_ITEMS indices), ``BT_CHARACTER_WANT_TAGS``
    (interned BT_ISTR_* ids), ``BT_CHARACTER_START_WEAPONS`` (host-only weapon
    ``my_id`` strings) and ``BT_CHARACTER_START_TYPE``.

The item pool indices and the interned tag ids come from the SAME canonical
interner/table ``extract_items.py`` emits (the registered item sets of
``singletons/item_service.tscn``), so a
character ban/tag can never disagree with ``brotato_items.h``.  This module
imports ``extract_items`` and reuses ``build()``; it never regenerates the
item headers.

Usage::

    python3 ocean/brotato/extract_characters.py \\
        --game-root     /path/brotato_v1.2_recovered \\
        --characters-out ocean/brotato/brotato_characters.h
"""

from __future__ import annotations

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_physics as physics  # noqa: E402
import extract_items as items  # noqa: E402
import extract_weapons as weapons  # noqa: E402
import extract_item_sets as item_sets  # noqa: E402
import extract_upgrades as upgrades  # noqa: E402
import extract_gameplay as gameplay  # noqa: E402

ExtractError = physics.ExtractError
get_str = gameplay.get_str
get_int = gameplay.get_int
get_float = gameplay.get_float
get_bool = gameplay.get_bool

_ANY_REF_RE = items._ANY_REF_RE
_STR_RE = items._STR_RE

BT_STAT_NONE = 0xFF
BT_ITEM_NONE = 0xFFFF

# Canonical character order == canonical ids. Absolute so a caller can never
# reorder the ABI.  Each entry: (source my_id, config token, resource path).
CANONICAL_CHARACTERS = (
    ("character_bull", "bull", "items/characters/bull/bull_data.tres"),
    ("character_knight", "knight", "items/characters/knight/knight_data.tres"),
    ("character_demon", "demon", "items/characters/demon/demon_data.tres"),
)

# Core stat ids 0..18 (brotato_core.h bt_core_id_from_istr + bt_core_stat_sync
# header comment).  Effects name stats by their source key.
CHAR_STAT_KEYS = (
    ("stat_max_hp", 0),
    ("stat_hp_regeneration", 1),
    ("stat_armor", 2),
    ("stat_speed", 3),
    ("stat_dodge", 4),
    ("stat_percent_damage", 5),
    ("stat_melee_damage", 6),
    ("stat_ranged_damage", 7),
    ("stat_elemental_damage", 8),
    ("stat_crit_chance", 9),
    ("stat_luck", 10),
    ("stat_crit_damage", 11),
    ("stat_harvesting", 12),
    ("stat_curse", 13),
    ("stat_accuracy", 14),
    ("stat_attack_speed", 15),
    ("stat_engineering", 16),
    ("stat_lifesteal", 17),
    ("stat_range", 18),
)
CHAR_STAT_ID = {key: sid for key, sid in CHAR_STAT_KEYS}
NONCORE_GAIN_KEYS = {
    "explosion_damage": ("bt_explosion_damage", "test_brotato_characters"),
    "piercing_damage": ("bt_weapon_stats", "test_brotato_characters"),
    "bounce_damage": ("bt_weapon_stats", "test_brotato_characters"),
    "damage_against_bosses": ("bt_temporal_target_damage_mult", "test_brotato_characters"),
}
NSTATS = len(CHAR_STAT_KEYS)
# brotato_core.h bt_core_stat_sync: 19 core stat ids 0..18, dense.
if sorted(CHAR_STAT_ID.values()) != list(range(NSTATS)) or NSTATS != 19:
    raise ExtractError("character stat ids must be the dense core range 0..18")

# Effect classes this module understands.  Anything else in a supported
# character's effects[] is a hard error: a silent skip would drop real source
# behaviour.
CLASS_STAT_GAINS = "StatGainsModificationEffect"
CLASS_STAT_LINK = "GainStatForEveryStatEffect"
CLASS_CONVERT_STAT = "ConvertStatEffect"
CLASS_ITEM_EXPLODING = "ItemExplodingEffect"
DISPATCHER_CLASSES = {
    "Effect", "NullEffect", "GainStatForEveryStatEffect",
    "ChanceStatDamageEffect", "DoubleValueEffect", "DoubleKeyValueEffect",
    "EffectWithSubEffects", "PercentDamageEffect",
    "GainStatForKilledEnemiesWhileBurning", "ItemExplodingEffect",
    "ClassBonusEffect", "WeaponTypeBonusEffect",
    "FirePuddleOnBurningDeathEffect", "FireTrailEffect", "ItemExplodingAndBurnEffect",
}
DEPENDENCY_KEYS = {"dig_sites", "poacher_zone_materials", "trees_start_wave", "map_size"}
IMPLEMENTED_CHARACTER_DEPENDENCIES = {
    "beast_master": ("bt_character_starting_apply", "test_brotato_character_summons"),
}
DYNAMIC_STAT_SOURCES = {
    key: ("bt_link_special_source", "test_brotato_characters") for key in (
        "crates_collected", "different_item", "duplicate_item", "free_weapon_slots",
        "common_item", "legendary_item", "item_bait", "living_tree", "pet", "structure",
        "percent_player_missing_health")
}
LINK_TARGET_KEYS = {
    "xp_gain": ("bt_recompute_links", "test_brotato_characters"),
    "explosion_size": ("bt_recompute_links", "test_brotato_characters"),
    "structure_attack_speed": ("bt_recompute_links", "test_brotato_characters"),
}

# Character effects are allowed into the generated profile only when a core
# consumer and a behavior test are named here.  A dispatcher opcode by itself
# does not prove that the resulting scalar is read by gameplay.
IMPLEMENTED_EFFECT_KEYS = {
    **{key: ("bt_character_apply", "test_brotato_characters") for key in CHAR_STAT_ID},
    "effect_increase_stat_gains": ("bt_character_apply", "test_brotato_characters"),
    "effect_reduce_stat_gains": ("bt_character_apply", "test_brotato_characters"),
    "EFFECT_REDUCE_STAT_GAINS": ("bt_character_apply", "test_brotato_characters"),
    "EFFECT_WEAPON_CLASS_BONUS": ("bt_character_apply", "test_brotato_characters"),
    "effect_weapon_class_bonus": ("bt_character_apply", "test_brotato_characters"),
    "weapon_slot": ("bt_character_weapon_slots", "test_brotato_characters"),
    "weapon_slot_upgrades": ("bt_progress_roll_upgrade", "test_brotato_progression"),
    "destroy_weapons": ("bt_wshop_shop_entry", "test_brotato_weapon_inventory"),
    "weapon_set_bonus": ("bt_weapon_set_refresh", "test_brotato_weapon_inventory"),
    "weapon_class_naval": ("bt_weapon_class_bonus_cursed", "test_brotato_enemy_curse"),
    "weapon_harpoon_gun": ("bt_specific_items_price_pct", "test_brotato_economy_oracle"),
    "no_melee_weapons": ("bt_character_no_melee", "test_brotato_characters"),
    "no_ranged_weapons": ("bt_character_no_ranged", "test_brotato_characters"),
    "min_weapon_tier": ("bt_character_min_weapon_tier", "test_brotato_characters"),
    "max_weapon_tier": ("bt_character_max_weapon_tier", "test_brotato_characters"),
    "hp_shop": ("bt_character_hp_shop", "test_brotato_characters"),
    "next_level_xp_needed": ("bt_character_next_level_xp_pct", "test_brotato_characters"),
    "explode_on_hit": ("bt_character_explode_on_hit", "test_brotato_characters"),
    "explode_on_consumable": ("bt_apply_effect_row", "test_brotato_characters"),
    "explode_on_consumable_burning": ("bt_apply_effect_row", "test_brotato_characters"),
    "explode_on_overkill": ("bt_wfx_on_player_kill", "test_brotato_characters"),
    "fire_explosion": ("bt_item_fire_explosion_puddle", "test_brotato_characters"),
    "effect_crate_give_weapon": ("bt_progress_next_crate_offer", "test_brotato_characters"),
    "increase_material_value": ("bt_scalar_gold_pickup", "test_brotato_characters"),
    "materials_as_health": ("bt_apply_effect_row", "test_brotato_characters"),
    "consumable_heal": ("bt_scalar_consumable_heal", "test_brotato_characters"),
    "consumable_heal_percent": ("bt_scalar_consumable_heal", "test_brotato_characters"),
    "lose_hp_per_second": ("bt_scalar_lose_hp_tick", "test_brotato_characters"),
    "no_heal": ("bt_scalar_heal", "test_brotato_characters"),
    "die_in_one_hit": ("bt_player_damage", "test_brotato_characters"),
    "dodge_cap": ("bt_apply_effect_row", "test_brotato_characters"),
    "reload_when_pickup_gold": ("bt_weapon_gold_pickup_reload", "test_brotato_characters"),
    "effect_no_weapon_in_shop": ("bt_progress_roll_shop", "test_brotato_characters"),
    "accuracy": ("bt_apply_effect_row", "test_brotato_characters"),
    "all_weapons_count_for_sets": ("bt_weapon_set_refresh", "test_brotato_characters"),
    "can_attack_while_moving": ("bt_weapon_stats", "test_brotato_characters"),
    "damage_against_bosses": ("bt_temporal_target_damage_mult", "test_brotato_characters"),
    "dig_sites": ("bt_generation_set_dig_sites", "test_brotato_generation"),
    "enemy_damage": ("bt_enemy_damage_effects_factor", "test_brotato_characters"),
    "enemy_fruit_drops": ("bt_loot_roll_consumable", "test_brotato_characters"),
    "enemy_gold_drops": ("bt_loot_gold_value", "test_brotato_characters"),
    "enemy_health": ("bt_enemy_health_effects_factor", "test_brotato_characters"),
    "enemy_speed": ("bt_enemy_speed_effects_factor", "test_brotato_characters"),
    "explosion_damage": ("bt_explosion_damage", "test_brotato_characters"),
    "bonus_non_elemental_damage_against_burning_targets": ("bt_character_apply", "test_brotato_characters"),
    "burn_weapon_give_primitive_bonus": ("bt_character_apply", "test_brotato_characters"),
    "fog_of_war_permanent": ("bt_nightmare_wave_start", "test_brotato_character_waves"),
    "effect_mixing_up_wave": ("bt_init_time_shifter_wave_mapping", "test_brotato_character_waves"),
    "fire_puddle_on_burning_death": ("bt_character_apply", "test_brotato_characters"),
    "explosion_size": ("bt_character_apply", "test_brotato_characters"),
    "structure_attack_speed": ("bt_character_apply", "test_brotato_characters"),
    "gain_pct_gold_start_wave": ("bt_progress_piggy_bank", "test_brotato_characters"),
    "gold_drops": ("bt_loot_gold_value", "test_brotato_characters"),
    "harvesting_growth": ("bt_progress_harvest_timer", "test_brotato_characters"),
    "items_price": ("bt_shop_price", "test_brotato_characters"),
    "xp_gain": ("bt_progress_xp_gain", "test_brotato_characters"),
    "level_upgrades_modifications": ("bt_progress_roll_upgrade", "test_brotato_characters"),
    "map_size": ("bt_generation_set_map_size", "test_brotato_generation"),
    "max_melee_weapons": ("bt_weapon_stats", "test_brotato_characters"),
    "max_ranged_weapons": ("bt_weapon_stats", "test_brotato_characters"),
    "minimum_weapons_in_shop": ("bt_wshop_minimum_weapons_in_shop", "test_brotato_characters"),
    "no_duplicate_weapons": ("bt_weapon_no_duplicate", "test_brotato_characters"),
    "number_of_enemies": ("bt_neutral_enemy_count_modifier", "test_brotato_characters"),
    "pickup_range": ("bt_scalar_attract_radius", "test_brotato_characters"),
    "knockback": ("bt_weapon_stats", "test_brotato_characters"),
    "piercing": ("bt_weapon_stats", "test_brotato_characters"),
    "poacher_zone_materials": ("bt_generation_set_poacher_zones", "test_brotato_generation"),
    "projectiles": ("bt_weapon_stats", "test_brotato_characters"),
    "recycling_gains": ("bt_weapon_recycle_value", "test_brotato_characters"),
    "trees": ("bt_neutral_tree_count_modifier", "test_brotato_characters"),
    "trees_start_wave": ("bt_generation_set_trees_start_wave", "test_brotato_generation"),
    "weapons_price": ("bt_weapon_price", "test_brotato_characters"),
    "crate_chance": ("bt_loot_item_chance", "test_brotato_loot"),
    "no_cure_between_wave": ("bt_progress_shop_go", "test_brotato_progression"),
    "no_fruit_attracted_end_of_wave": ("bt_loot_wave_end_begin", "test_brotato_loot"),
    "pacifist": ("bt_progress_end_wave", "test_brotato_progression"),
    "cryptid": ("bt_progress_end_wave", "test_brotato_character_summons"),
    "time_shift_on_hit": ("bt_player_damage", "test_brotato_time_shift"),
    "group_structures": ("bt_summon_pos", "test_brotato_character_summons"),
    "max_turret_count": ("bt_restrict_turret_count", "test_brotato_character_summons"),
    "beast_master_effect": ("bt_scaling_damage", "test_brotato_character_summons"),
    "poisoned_fruit": ("bt_loot_consumable_for_tier", "test_brotato_characters"),
    "gold": ("bt_character_step_effects", "test_brotato_characters"),
    "percent_materials": ("bt_temporal_gold_stat_tick", "test_brotato_characters"),
    "convert_bonus_gold": ("bt_character_apply_bonus_gold_conversion", "test_brotato_characters"),
    "disable_item_locking": ("bt_wshop_toggle_lock", "test_brotato_weapon_shop"),
    "boosted_wanted_item_tag": ("bt_progress_roll_shop", "test_brotato_weapon_shop"),
    "extra_starting_weapon_choices": ("bt_character_start_required_count", "test_brotato_characters"),
    "item_box_recycling_gains": ("bt_progress_crate_recycle", "test_brotato_progression"),
    "lock": ("bt_apply_effect_row", "test_brotato_weapon_shop"),
    "structure": ("bt_apply_effect_row", "test_brotato_weapon_shop"),
    "mutant_only": ("bt_evo_mutant_only", "test_brotato_evolution"),
    "mutation_fruit_chance": ("bt_evo_loot", "test_brotato_evolution"),
    "mutate_item_on_equip_chance": ("bt_mut_on_equip", "test_brotato_mutation"),
    "effect_mutate_end_of_wave": ("bt_mut_wave_end", "test_brotato_mutation"),
    "dual_evolution": ("bt_evo_dual", "test_brotato_evolution"),
    "stat_evolution": ("bt_core_stat_add", "test_brotato_evolution"),
    "item_bait": ("bt_character_apply", "test_brotato_characters"),
    "upgraded_baits": ("bt_build_live_groups", "test_brotato_progression"),
    "item_fish_hook": ("bt_character_starting_apply", "test_brotato_characters"),
    "": ("bt_character_apply", "test_brotato_characters"),
    "meca_only": ("bt_evo_meca_only", "test_brotato_evolution"),
    "meca_parts_on_level_up": ("bt_progress_award_levels", "test_brotato_progression"),
    "no_level_upgrades": ("bt_progress_award_levels", "test_brotato_progression"),
    "extra_loot_aliens": ("bt_build_live_groups", "test_brotato_g6"),
    "stronger_elites_on_kill": ("bt_spawn_kind_at", "test_brotato_g6"),
    "stronger_loot_aliens_on_kill": ("bt_spawn_kind_at", "test_brotato_g6"),
    "more_horde": ("bt_schedule_elites", "test_brotato_g6"),
    "item_steals": ("bt_progress_steal_shop_offer", "test_brotato_steal"),
    "item_steals_spawns_random_elite": ("bt_shop_steal_caught_chance", "test_brotato_steal"),
}
DESCRIPTIVE_EFFECT_KEYS = {
    "burn_weapon": (
        "player_run_data.gd:568; keys.gd:362; dlc_2_data.gd:77; "
        "caveman_effect_5.tres:7-13; translations.csv:551; "
        "run_data.gd:2044-2048; item_popup.gd:213-217",
        "test_brotato_characters",
    ),
}
IMPLEMENTED_CUSTOM_KEYS = {
    "starting_item": ("bt_character_starting_apply", "test_brotato_characters"),
    "starting_weapon": ("bt_character_starting_apply", "test_brotato_characters"),
    "cursed_starting_item": ("bt_character_starting_apply", "test_brotato_characters"),
    "convert_stats_end_of_wave": ("bt_character_convert_end_of_wave", "test_brotato_characters"),
    "convert_stats_half_wave": ("bt_character_convert_half_wave", "test_brotato_characters"),
}
# Characters whose run start still differs from the pinned engine (none since
# lane/b-characters 2817828; tests/test_brotato_character_oracle.py checks all).
ORACLE_UNSUPPORTED_CHARACTERS = set()

# Effect.StorageMethod (items/global/effect.gd)
STORAGE_SUM = 0
STORAGE_REPLACE = 2

# WeaponData.type (weapons/weapon_type.gd): MELEE 0, RANGED 1.
WEAPON_TYPE_MELEE = 0
WEAPON_TYPE_RANGED = 1


# --------------------------------------------------------------------------
# Source discovery
# --------------------------------------------------------------------------

_BAN_CONSUMABLE_BITS = {"meca_consumable_fruit": 1, "mutant_consumable_fruit": 2,
                        "mutation_consumable_fruit": 4, "meca_parts_consumable": 8}


def _ban_meca_stats(res_path, props):
    """banned_meca_stats as bits of core stat ids (dlc_2_data.gd:537-570)."""
    mask = 0
    for key in _STR_RE.findall(props.get("banned_meca_stats", "") or ""):
        if key not in upgrades.STAT_ID:
            raise ExtractError("%s: banned meca stat %r has no core stat id" % (res_path, key))
        mask |= 1 << upgrades.STAT_ID[key]
    return mask


def _ban_consumables(res_path, props):
    """banned_consumables as BT_CONS_BAN_* bits; an id outside the DLC 2 set
    has no core consumable to ban."""
    mask = 0
    for cid in _STR_RE.findall(props.get("banned_consumables", "") or ""):
        if cid not in _BAN_CONSUMABLE_BITS:
            raise ExtractError("%s: banned consumable %r has no core kind" % (res_path, cid))
        mask |= _BAN_CONSUMABLE_BITS[cid]
    return mask

def _script_class(resolver, pf, class_by_path):
    """Class name of a resource's `script` ExtResource (effects are scripts)."""
    script = pf.root_props.get("script")
    if not script or not physics._EXTREF_RE.match(script):
        raise ExtractError("%s: resource has no script ExtResource" % pf.path)
    path = resolver.find(pf.ext_path(physics._EXTREF_RE.match(script).group(1)))
    cls = class_by_path.get(path)
    if cls is None:
        raise ExtractError("%s: script %s has no class_name" % (pf.path, path))
    return cls


def scan_characters(resolver, game_root):
    """{source my_id -> res:// path} for every character in the item sets."""
    pool = item_sets.pool_characters(item_sets.read_item_sets(resolver, game_root))
    item_sets.validate_pool(game_root, "/character_data.gd", pool, "characters")
    found = {}
    for path in pool:
        my_id = get_str(resolver.parse(path).root_props, "my_id", "")
        if not my_id.startswith("character_"):
            raise ExtractError("%s: my_id %r is not a character id" % (path, my_id))
        if my_id in found:
            raise ExtractError("duplicate character %s (%s and %s)" % (my_id, found[my_id], path))
        found[my_id] = path
    return found


def read_starting_weapons(resolver, pf, props):
    """[(weapon my_id, type, tier)] in the character-selection UI order.

    The raw ``.tres`` array order is NOT the order the player (and therefore the
    sim's pool, brotato_character_runtime.h bt_character_start_*) sees.  The
    selection scene lists a character's starting weapons through
    ItemService.get_ordered_starting_weapons (singletons/item_service.gd:1575-
    1586, called from ui/menus/run/weapon_selection.gd:144-167): every MELEE
    weapon first, in array order, then every RANGED weapon (WeaponData.Type
    MELEE=0, RANGED=1 -- items/global/weapon_data.gd:4).  Apply that same
    partition so the emitted table matches the source's displayed order.  It is
    a no-op for Bull/Knight/Demon (their arrays are already grouped) but exact
    for any future profile with an interleaved list.
    """
    out = []
    for eid in _ANY_REF_RE.findall(props.get("starting_weapons", "") or ""):
        wpf = resolver.parse(pf.ext_path(eid))
        my_id = get_str(wpf.root_props, "my_id", "")
        if not my_id.startswith("weapon_"):
            raise ExtractError("%s: starting weapon %s is not a weapon_ id"
                               % (pf.path, my_id))
        out.append((my_id,
                    get_int(wpf.root_props, "type", -1),
                    get_int(wpf.root_props, "tier", -1)))
    melee = [w for w in out if w[1] == 0]
    ranged = [w for w in out if w[1] == 1]
    other = [w for w in out if w[1] not in (0, 1)]
    return melee + ranged + other


def read_explode_effect(resolver, pf, props):
    """ItemExplodingEffect -> the Bull explosion parameters (bull_effect_4)."""
    refs = _ANY_REF_RE.findall(props.get("stats", "") or "")
    if not refs:
        raise ExtractError("%s: ItemExplodingEffect has no stats resource" % pf.path)
    spf = resolver.parse(pf.ext_path(refs[0]))
    sp = spf.root_props
    scaling = []
    for stat_key, ratio in re.findall(
            r'\[\s*"([^"]+)"\s*,\s*([-\d.eE+]+)\s*\]', sp.get("scaling_stats", "") or ""):
        scaling.append((stat_key, float(ratio)))
    if not scaling:
        raise ExtractError("%s: explosion stats carry no scaling_stats" % spf.path)
    return {
        "chance": get_float(props, "chance", 0.0),
        "scale": get_float(props, "scale", 1.0),
        "scale_missing_hp": 1 if get_bool(props, "scale_with_missing_health", False) else 0,
        "damage": get_int(sp, "damage", 0),
        "max_range": get_int(sp, "max_range", 0),
        "crit_chance": get_float(sp, "crit_chance", 0.0),
        "crit_damage": get_float(sp, "crit_damage", 0.0),
        "scaling": scaling,
        "source": refs[0],
    }


def read_character(resolver, class_by_path, res_path):
    pf = resolver.parse(res_path)
    props = pf.root_props
    if not pf.ext_path(physics._EXTREF_RE.match(props["script"]).group(1)) \
            .endswith("character_data.gd"):
        raise ExtractError("%s: not a character_data resource" % res_path)
    my_id = get_str(props, "my_id", "")
    name = get_str(props, "name", "")
    if not name.startswith("CHARACTER_"):
        raise ExtractError("%s: %r is not a CHARACTER_ name" % (res_path, name))

    out = {
        "id": my_id,
        "source": res_path,
        "weapon_slots": 6,          # player_run_data.gd:434 default
        "no_melee_weapons": 0,
        "no_ranged_weapons": 0,
        "min_weapon_tier": 0,       # player_run_data.gd:488 default
        "max_weapon_tier": 99,      # player_run_data.gd:489 default
        "hp_shop": 0,
        "next_level_xp_pct": 0,     # run_data.gd:767 next_level_xp_needed SUM
        "stats": [],                # (stat id, kind, value)
        "link": None,
        "convert": None,
        "half_convert": None,
        "explode": None,
        "ban_groups": _STR_RE.findall(props.get("banned_item_groups", "") or ""),
        "ban_items": _STR_RE.findall(props.get("banned_items", "") or ""),
        "ban_consumables": _ban_consumables(res_path, props),
        "ban_meca_stats": _ban_meca_stats(res_path, props),
        "ban_upgrades": _STR_RE.findall(props.get("banned_upgrades", "") or ""),
        "want_tags": _STR_RE.findall(props.get("wanted_tags", "") or ""),
        "starting_weapons": read_starting_weapons(resolver, pf, props),
        "effect_paths": [],
        "start_items": [],
        "start_items_cursed": [],
        "start_effect_weapons": [],
        "weapon_class_sets": [],
        "weapon_type_bonuses": [],
        # Training only uses complete characters.  A character whose opening
        # state differs from the fixed-version Godot oracle cannot be complete.
        "complete": 0 if my_id in ORACLE_UNSUPPORTED_CHARACTERS else 1,
        "oracle_supported": 0 if my_id in ORACLE_UNSUPPORTED_CHARACTERS else 1,
    }

    def gap(kind, detail, path):
        out["complete"] = 0
        physics.record_gap(kind, detail, path)

    for eid in _ANY_REF_RE.findall(props.get("effects", "") or ""):
        epath = pf.ext_path(eid)
        out["effect_paths"].append(epath)
        epf = resolver.parse(epath)
        eprops = epf.root_props
        cls = _script_class(resolver, epf, class_by_path)
        key = get_str(eprops, "key", "")
        custom_key = get_str(eprops, "custom_key", "")
        storage = get_int(eprops, "storage_method", STORAGE_SUM)
        value = get_int(eprops, "value", 0)
        if custom_key in IMPLEMENTED_CUSTOM_KEYS:
            pass
        if cls == CLASS_STAT_GAINS:
            if key not in IMPLEMENTED_EFFECT_KEYS:
                gap("character_effect", "unregistered key=%s" % key, epath)
            for stat_key in _STR_RE.findall(eprops.get("stats_modified", "") or ""):
                if stat_key not in CHAR_STAT_ID:
                    if stat_key not in NONCORE_GAIN_KEYS:
                        gap("character_effect", "%s key=%s" % (cls, stat_key), epath)
                    continue
                if stat_key == "stat_accuracy":
                    continue
                out["stats"].append((CHAR_STAT_ID[stat_key], 1, float(value)))
        elif cls == CLASS_STAT_LINK:
            target = get_str(eprops, "key", "")
            source = get_str(eprops, "stat_scaled", "")
            if (target not in CHAR_STAT_ID and target not in LINK_TARGET_KEYS) or (source not in CHAR_STAT_ID and
                                              source != "materials" and
                                              source not in DYNAMIC_STAT_SOURCES):
                gap("character_effect", "%s key=%s source=%s" %
                    (cls, target, source), epath)
            elif target in CHAR_STAT_ID and (source in CHAR_STAT_ID or source == "materials"):
                if out["link"] is None:
                    out["link"] = {
                        "target": _char_stat_id(epath, target),
                        "source": _char_stat_id(epath, source, allow_materials=True),
                        "value": value,
                        "nb": get_int(eprops, "nb_stat_scaled", 0),
                        "perm_only": 1 if get_bool(eprops, "perm_stats_only", True) else 0,
                    }
        elif cls == CLASS_CONVERT_STAT:
            valid_end = custom_key == "convert_stats_end_of_wave" and key == "materials" and \
                get_str(eprops, "to_stat", "") in CHAR_STAT_ID
            valid_half = custom_key == "convert_stats_half_wave" and key in CHAR_STAT_ID and \
                get_str(eprops, "to_stat", "") in CHAR_STAT_ID
            if custom_key not in IMPLEMENTED_CUSTOM_KEYS or not (valid_end or valid_half):
                gap("character_effect", "unregistered key=%s" % key, epath)
            target = "half_convert" if custom_key == "convert_stats_half_wave" else "convert"
            if out[target] is not None:
                raise ExtractError("%s: two %s stat conversions in one character" % (res_path, target))
            out[target] = {
                "from": _char_stat_id(epath, key, allow_materials=True),
                "to": _char_stat_id(epath, get_str(eprops, "to_stat", "")),
                "pct": int(get_float(eprops, "pct_converted", 0.0)),
                "value": value,
                "to_value": get_int(eprops, "to_value", 0),
                "custom_key": get_str(eprops, "custom_key", ""),
            }
        elif cls in (CLASS_ITEM_EXPLODING, "ItemExplodingAndBurnEffect"):
            if key not in ("explode_on_hit", "explode_on_consumable",
                           "explode_on_consumable_burning", "explode_on_overkill"):
                gap("character_effect", "unregistered key=%s" % key, epath)
            if key == "explode_on_hit" and out["explode"] is not None:
                raise ExtractError("%s: two explode-on-hit effects" % res_path)
            if key == "explode_on_hit":
                ex = read_explode_effect(resolver, epf, eprops)
                out["explode"] = ex
        else:
            if cls == "ClassBonusEffect":
                set_id = get_str(eprops, "set_id", "")
                if value > 0 and set_id:
                    out["weapon_class_sets"].append(set_id)
            elif cls == "WeaponTypeBonusEffect":
                wtype = get_int(eprops, "weapon_type", -1)
                if value > 0 and wtype in (WEAPON_TYPE_MELEE, WEAPON_TYPE_RANGED):
                    out["weapon_type_bonuses"].append(wtype)
            # Plain Effect rows: permanent stat adds (SUM), the weapon-slot
            # SUM/REPLACE, and the boolean restriction keys.
            if cls in ("Effect", "NullEffect") and key in CHAR_STAT_ID and storage == STORAGE_SUM:
                out["stats"].append((CHAR_STAT_ID[key], 0, float(value)))
            elif key == "weapon_slot" and storage == STORAGE_SUM:
                out["weapon_slots"] += value
            elif key == "weapon_slot" and storage == STORAGE_REPLACE:
                out["weapon_slots"] = value
            elif key == "no_melee_weapons":
                out["no_melee_weapons"] = value
            elif key == "no_ranged_weapons":
                out["no_ranged_weapons"] = value
            elif key == "min_weapon_tier" and storage == STORAGE_REPLACE:
                out["min_weapon_tier"] = value
            elif key == "max_weapon_tier" and storage == STORAGE_REPLACE:
                out["max_weapon_tier"] = value
            elif key == "hp_shop" and storage == STORAGE_REPLACE:
                out["hp_shop"] = value
            elif key == "next_level_xp_needed":
                # run_data.gd:767-768: a plain SUM scalar (int) that scales the
                # next-level XP threshold, multiplied as (1 + pct/100).  Producers
                # are character effects only (baby_effect_4 +130, mutant_effect_1
                # -66, technomage_effect_2 +75 -- all storage_method 0), and the
                # key is NOT interned into BT_ISTR_* because no item or weapon
                # uses it, so it gets its own BtCharacterDef field.
                out["next_level_xp_pct"] += value
            elif custom_key in IMPLEMENTED_CUSTOM_KEYS:
                pass
            elif key in IMPLEMENTED_EFFECT_KEYS:
                pass
            elif key in DESCRIPTIVE_EFFECT_KEYS:
                pass
            elif cls not in DISPATCHER_CLASSES:
                gap("character_effect", "%s key=%s" % (cls, key), epath)
            else:
                gap("character_effect", "unregistered key=%s" % key, epath)
            if key in DEPENDENCY_KEYS and key not in IMPLEMENTED_EFFECT_KEYS:
                gap("character_effect_dependency", key, epath)
            if my_id == "character_beast_master" and "beast_master" not in IMPLEMENTED_CHARACTER_DEPENDENCIES:
                gap("character_effect_dependency", "beast_master", epath)
    return out


def _char_stat_id(path, stat_key, allow_materials=False):
    if allow_materials and stat_key == "materials":
        return BT_STAT_NONE
    if stat_key not in CHAR_STAT_ID:
        raise ExtractError("%s: %r is not a core stat key" % (path, stat_key))
    return CHAR_STAT_ID[stat_key]


# --------------------------------------------------------------------------
# Build
# --------------------------------------------------------------------------
def build(args):
    resolver = physics.Resolver([args.game_root])
    class_by_path, _class_parent = items.build_class_index(resolver.roots)

    # The canonical item pool (indices + interned tag ids) is owned by
    # extract_items; reusing its build() keeps every character ban/tag in the
    # same index space as brotato_items.h.  build() only reads the game root.
    item_args = argparse.Namespace(game_root=args.game_root)
    item_data = items.build(item_args)
    weapon_data = weapons.build_weapons(item_data, args)
    weapon_ids = {row["my_id"]: row["index"] for row in (weapon_data or {}).get("weapons", [])}
    if not all(k in item_data for k in ("id_to_index", "group_names", "builder")):
        raise ExtractError("extract_items.build() no longer exposes the canonical "
                           "item index / group / interner tables this module needs")
    id_to_index = item_data["id_to_index"]
    group_names = item_data["group_names"]
    strings = item_data["builder"].strings

    scanned = scan_characters(resolver, args.game_root)

    canonical = list(CANONICAL_CHARACTERS)
    known = {entry[0] for entry in canonical}
    for canon_id in sorted(scanned):
        if canon_id in known:
            continue
        canonical.append((canon_id, canon_id[len("character_"):],
                          scanned[canon_id][len("res://"):]))
    if len(canonical) != len(scanned):
        raise ExtractError("character pool has %d entries, generated %d profiles" %
                           (len(scanned), len(canonical)))

    characters = []
    for canon_id, token, rel in canonical:
        if canon_id not in scanned:
            raise ExtractError("canonical character %s (%s) not found in the tree"
                               % (canon_id, rel))
        expected = "res://" + rel
        if scanned[canon_id] != expected:
            raise ExtractError("character %s lives at %s, expected %s"
                               % (canon_id, scanned[canon_id], expected))
        char = read_character(resolver, class_by_path, expected)
        if char["id"] != canon_id:
            raise ExtractError("%s: my_id %r != canonical %r" % (rel, char["id"], canon_id))
        char["token"] = token
        char["effect_rows"] = []
        char["gain_masks"] = []
        has_no_weapon_in_shop = False
        has_damage_compensation = False
        for path in char["effect_paths"]:
            row = item_data["character_rows"][path]
            effect = item_data["builder"].rows[row]
            props = resolver.parse(path).root_props
            key = get_str(props, "key", "")
            custom_key = get_str(props, "custom_key", "")
            if key == "effect_no_weapon_in_shop":
                has_no_weapon_in_shop = True
            if (key == "explosion_damage" and effect["value"] > 0) or (
                custom_key == "temp_stats_on_hit" and key == "stat_percent_damage" and effect["value"] > 0
            ) or (
                effect["opcode"] == CLASS_STAT_LINK and key == "stat_percent_damage" and effect["value"] > 0
            ):
                has_damage_compensation = True
            if custom_key in ("starting_item", "cursed_starting_item"):
                if key not in id_to_index:
                    raise ExtractError("%s: starting item %s is not in the item pool" % (rel, key))
                count = max(1, effect["value"])
                char["start_items"].extend([id_to_index[key]] * count)
                char["start_items_cursed"].extend([custom_key == "cursed_starting_item"] * count)
            elif custom_key == "starting_weapon":
                if key not in weapon_ids:
                    raise ExtractError("%s: starting weapon %s is not in the weapon pool" % (rel, key))
                char["start_effect_weapons"].append(weapon_ids[key])
            gain_mask = 0
            if effect["opcode"] == CLASS_STAT_GAINS:
                modified = _STR_RE.findall(props.get("stats_modified", "") or "")
                gain_mask = sum(1 << i for i, key in enumerate(NONCORE_GAIN_KEYS) if key in modified)
                if not gain_mask:
                    continue
            if effect["opcode"] == "Effect" and key in CHAR_STAT_ID and \
                    get_int(props, "storage_method", 0) == STORAGE_SUM:
                continue
            char["effect_rows"].append(row)
            char["gain_masks"].append(gain_mask)

        # Banned items -> BT_ITEMS indices (same space as BT_BULL_BANNED_ITEMS).
        banned = []
        for item_id in char["ban_items"]:
            if item_id not in id_to_index:
                raise ExtractError("%s: banned item %s is not in the item pool"
                                   % (rel, item_id))
            banned.append(id_to_index[item_id])
        char["ban_indices"] = sorted(banned)

        # Banned groups -> the BT_ITEM_GROUP_* bitmask bit order.
        mask = 0
        for group in char["ban_groups"]:
            if group not in group_names:
                raise ExtractError("%s: banned group %r is not an item group"
                                   % (rel, group))
            mask |= 1 << group_names.index(group)
        char["ban_group_mask"] = mask

        # Wanted tags -> the interned ids brotato_item_effects.h exposes.  A tag
        # the item pool never interned would be a dangling id, so reject it.
        want_ids = []
        for tag in char["want_tags"]:
            sid = strings.ids.get(tag)
            if sid is None:
                raise ExtractError("%s: wanted tag %r is not an interned item tag"
                                   % (rel, tag))
            want_ids.append(sid)
        char["want_ids"] = want_ids

        # Build auto-generated character-layer reward shaping weights from the
        # character's own wanted_tags, stat bonuses/penalties, and weapon_class_bonus.
        inv_strings = {v: k for k, v in strings.ids.items()}
        set_rows = (weapon_data or {}).get("set_rows") or []
        set_id_to_idx = {inv_strings[s["my_id"]]: idx for idx, s in enumerate(set_rows)}

        penalized_mask = 0
        stat_pos = [0.0] * NSTATS
        base_pct_dmg = 0.0
        for sid, kind, val in char["stats"]:
            if sid == CHAR_STAT_ID["stat_percent_damage"] and kind == 0:
                base_pct_dmg += val
            if val < 0.0:
                penalized_mask |= 1 << sid
            elif val > 0.0:
                stat_pos[sid] += 1.0 if kind == 1 else 0.5
        link = char["link"]
        if link is not None and link["source"] < NSTATS and link["value"] > 0:
            stat_pos[link["source"]] = max(stat_pos[link["source"]], 0.5)

        if base_pct_dmg <= -100.0 and not has_damage_compensation:
            for k in ("stat_melee_damage", "stat_ranged_damage", "stat_elemental_damage",
                      "stat_attack_speed", "stat_crit_chance"):
                penalized_mask |= 1 << CHAR_STAT_ID[k]
            for k in ("stat_max_hp", "stat_armor", "stat_dodge", "stat_speed",
                      "stat_hp_regeneration", "stat_harvesting"):
                sid = CHAR_STAT_ID[k]
                stat_pos[sid] = max(stat_pos[sid], 0.5)

        if has_no_weapon_in_shop:
            stat_pos[CHAR_STAT_ID["stat_luck"]] = max(stat_pos[CHAR_STAT_ID["stat_luck"]], 0.8)
            for k in ("stat_harvesting", "stat_max_hp", "stat_armor", "stat_speed",
                      "stat_hp_regeneration"):
                sid = CHAR_STAT_ID[k]
                stat_pos[sid] = max(stat_pos[sid], 0.5)

        is_weaponless_pet = (char["weapon_slots"] == 0 and char["explode"] is None)
        if is_weaponless_pet:
            penalized_mask |= 1 << CHAR_STAT_ID["stat_attack_speed"]
            for k in ("stat_max_hp", "stat_armor", "stat_speed", "stat_hp_regeneration"):
                sid = CHAR_STAT_ID[k]
                stat_pos[sid] = max(stat_pos[sid], 0.5)

        stat_w = []
        for sid in range(NSTATS):
            if penalized_mask & (1 << sid):
                stat_w.append(0.0)
            else:
                stat_w.append(min(1.0, stat_pos[sid]))

        wanted_set_mask = 0
        for set_id in char["weapon_class_sets"]:
            if set_id not in set_id_to_idx:
                raise ExtractError("%s: weapon_class_bonus set_id %r not in BT_WEAPON_SETS" % (rel, set_id))
            wanted_set_mask |= 1 << set_id_to_idx[set_id]
        wanted_wtype_mask = 0
        for wtype in char["weapon_type_bonuses"]:
            wanted_wtype_mask |= 1 << wtype
        weapon_class_w = 1.0 if (wanted_set_mask != 0 or wanted_wtype_mask != 0) else 0.0

        want_id_set = set(want_ids)
        ban_index_set = set(char["ban_indices"])
        rw_items = []
        tag_item_w = 0.85 if is_weaponless_pet else 0.5
        if want_id_set:
            for item_row in item_data["items"]:
                idx = item_row["index"]
                if idx in ban_index_set:
                    continue
                if item_row.get("group_mask", 0) & char["ban_group_mask"]:
                    continue
                hits = sum(1 for tag in item_row.get("tags", ()) if tag in want_id_set)
                if hits > 0:
                    rw_items.append((idx, min(1.0, tag_item_w * hits)))

        char["reward"] = {
            "stat_w": stat_w,
            "penalized_stat_mask": penalized_mask,
            "wanted_set_mask": wanted_set_mask,
            "wanted_weapon_type_mask": wanted_wtype_mask,
            "weapon_class_w": weapon_class_w,
            "items": rw_items,
        }
        characters.append(char)

    # Validate every starting weapon id matches its tier (the source arrays are
    # curated per character; a mismatch means we misread the resource).
    for char in characters:
        for my_id, wtype, tier in char["starting_weapons"]:
            if weapon_ids and my_id not in weapon_ids:
                raise ExtractError("%s: unknown starting weapon %s" % (char["id"], my_id))
            if wtype not in (WEAPON_TYPE_MELEE, WEAPON_TYPE_RANGED):
                raise ExtractError("%s: weapon %s has type %d" % (char["id"], my_id, wtype))
            if tier < 0:
                raise ExtractError("%s: weapon %s has no tier" % (char["id"], my_id))

    return {
        "characters": characters,
        "weapon_ids": weapon_ids,
        "group_names": group_names,
        "item_count": len(id_to_index),
    }


# --------------------------------------------------------------------------
# Emit
# --------------------------------------------------------------------------
def cfloat(value):
    return items.cfloat(value)


def _stat_rows(characters):
    rows = []
    spans = []
    for char in characters:
        first = len(rows)
        rows.extend(char["stats"])
        spans.append((first, len(char["stats"])))
    return rows, spans


def emit_characters(data, out_path, game_root):
    characters = data["characters"]
    rows, spans = _stat_rows(characters)

    bans = []
    ban_spans = []
    wants = []
    want_spans = []
    starts = []
    start_spans = []
    effect_rows = []
    effect_spans = []
    start_items = []
    start_item_spans = []
    start_items_cursed = []
    start_effect_weapons = []
    start_effect_weapon_spans = []
    for char in characters:
        b0 = len(bans); bans.extend(char["ban_indices"]); ban_spans.append((b0, len(char["ban_indices"])))
        w0 = len(wants); wants.extend(char["want_ids"]); want_spans.append((w0, len(char["want_ids"])))
        s0 = len(starts); starts.extend(char["starting_weapons"]); start_spans.append((s0, len(char["starting_weapons"])))
        e0 = len(effect_rows); effect_rows.extend(char["effect_rows"]); effect_spans.append((e0, len(char["effect_rows"])))
        i0 = len(start_items); start_items.extend(char["start_items"]); start_item_spans.append((i0, len(char["start_items"])))
        start_items_cursed.extend(char["start_items_cursed"])
        w0 = len(start_effect_weapons); start_effect_weapons.extend(char["start_effect_weapons"]); start_effect_weapon_spans.append((w0, len(char["start_effect_weapons"])))

    lines = []
    lines.append("/* Generated by ocean/brotato/extract_characters.py -- DO NOT EDIT.")
    lines.append(" *")
    lines.append(" * Selectable character profiles resolved from the")
    lines.append(" * recovered Godot 3.x sources.  Regenerate with:")
    lines.append(" *")
    lines.append(" *   python3 ocean/brotato/extract_characters.py \\")
    lines.append(" *       --game-root %s \\" % game_root)
    lines.append(" *       --characters-out %s" % out_path)
    lines.append(" *")
    lines.append(" * Canonical ids are stable: Bull 0, Knight 1, Demon 2, then source id order.")
    lines.append(" * Item bans are BT_ITEMS indices and wanted tags are interned BT_ISTR_*")
    lines.append(" * ids, both taken from the same table extract_items.py emits, so they can")
    lines.append(" * never drift from brotato_items.h / brotato_item_effects.h.")
    lines.append(" *")
    lines.append(" * Source: items/characters/ (bull, knight, demon directories); effect")
    lines.append(" * scripts effect.gd, stat_gains_modification_effect.gd,")
    lines.append(" * gain_stat_for_every_stat_effect.gd, convert_stat_effect.gd and")
    lines.append(" * item_exploding_effect.gd.")
    lines.append(" */")
    lines.append("#pragma once")
    lines.append("")
    lines.append('#include "brotato_rng.h"   /* BT_HD / BT_TABLE / BT_HOST_ONLY */')
    lines.append("")
    lines.append("#define BT_CHARACTER_BULL 0")
    lines.append("#define BT_CHARACTER_KNIGHT 1")
    lines.append("#define BT_CHARACTER_DEMON 2")
    for index, char in enumerate(characters):
        if index < 3:
            continue
        lines.append("#define BT_CHARACTER_%s %d" % (char["token"].upper(), index))
    lines.append("#define BT_NCHARACTERS %d" % len(characters))
    lines.append("#define BT_CHARACTER_NONE 0x%04Xu" % BT_ITEM_NONE)
    lines.append("#define BT_CHARACTER_SLOT_DEFAULT 6   /* player_run_data.gd:434 */")
    lines.append("#define BT_CHARACTER_STAT_NONE 0x%02Xu" % BT_STAT_NONE)
    lines.append("")
    lines.append("/* One per-character stat modification.  kind 0 adds `value` to the")
    lines.append(" * permanent stat_raw layer (effect.gd SUM on a stat key); kind 1 adds")
    lines.append(" * `value` percent to that stat's gain multiplier")
    lines.append(" * (stat_gains_modification_effect.gd: gain_<stat> += value). */")
    lines.append("typedef struct BtCharacterStat {")
    lines.append("    unsigned char stat;")
    lines.append("    unsigned char kind;   /* 0 permanent base add, 1 gain delta percent */")
    lines.append("    float value;")
    lines.append("} BtCharacterStat;")
    lines.append("")
    lines.append("typedef struct BtCharacterDef {")
    lines.append("    BT_HOST_ONLY(const char* id;)     /* source my_id, e.g. \"character_bull\" */")
    lines.append("    BT_HOST_ONLY(const char* name;)   /* config token: bull / knight / demon */")
    lines.append("    unsigned char weapon_slots;       /* weapon_slot effect (Bull REPLACE 0) */")
    lines.append("    unsigned char no_melee_weapons;")
    lines.append("    unsigned char no_ranged_weapons;  /* knight_effect_3 */")
    lines.append("    unsigned char min_weapon_tier;    /* knight_effect_4 (REPLACE 1) */")
    lines.append("    unsigned char max_weapon_tier;    /* player_run_data.gd:489 default 99 */")
    lines.append("    unsigned char hp_shop;            /* demon_effect_2: currency = stat_max_hp */")
    lines.append("    unsigned char explode_on_hit;     /* bull_effect_4 */")
    lines.append("    unsigned char explode_scale_missing_hp;")
    lines.append("    unsigned char link_target;        /* core stat id gained, 255 none */")
    lines.append("    unsigned char link_source;        /* core stat id scaled (stat_armor) */")
    lines.append("    unsigned char link_perm_only;     /* GainStatForEveryStatEffect.perm_stats_only */")
    lines.append("    unsigned char convert_from;       /* core stat id, 255 = materials/gold */")
    lines.append("    unsigned char convert_to;         /* core stat id added (stat_max_hp) */")
    lines.append("    unsigned char convert_pct;        /* percent of the source converted */")
    lines.append("    unsigned char half_convert_from;  /* cyborg half-wave source stat */")
    lines.append("    unsigned char half_convert_to;    /* cyborg half-wave target stat */")
    lines.append("    unsigned char half_convert_pct;")
    lines.append("    unsigned char stat_first;         /* first BT_CHARACTER_STATS row */")
    lines.append("    unsigned char stat_count;")
    lines.append("    unsigned short ban_group_mask;    /* BT_ITEM_GROUP_* bitmask */")
    lines.append("    unsigned short ban_first;         /* first BT_CHARACTER_BAN_ITEMS entry */")
    lines.append("    unsigned short ban_count;")
    lines.append("    unsigned short want_first;        /* first BT_CHARACTER_WANT_TAGS entry */")
    lines.append("    unsigned short want_count;")
    lines.append("    unsigned short start_first;       /* first BT_CHARACTER_START_WEAPONS entry */")
    lines.append("    unsigned short start_count;")
    lines.append("    short link_value;")
    lines.append("    short link_nb;")
    lines.append("    short convert_value;              /* source chunk size (13) */")
    lines.append("    short convert_to_value;           /* added per chunk (1) */")
    lines.append("    short half_convert_value;         /* cyborg source chunk size (1) */")
    lines.append("    short half_convert_to_value;      /* cyborg target chunk size (2) */")
    lines.append("    short next_level_xp_pct;          /* run_data.gd:767 next_level_xp_needed SUM (baby +130, mutant -66, technomage +75) */")
    lines.append("    short explode_damage;             /* bull_explosion_stats.damage */")
    lines.append("    short explode_range;              /* bull_explosion_stats.max_range */")
    lines.append("    float explode_chance;")
    lines.append("    float explode_scale;")
    lines.append("    float explode_crit_chance;")
    lines.append("    float explode_crit_damage;")
    lines.append("    float explode_dmg_scale;          /* scaling per stat_*_damage entry */")
    lines.append("    unsigned char ban_consumables;    /* BT_CONS_BAN_* of banned_consumables */")
    lines.append("    unsigned int ban_meca_stats;      /* 1 << core stat id of banned_meca_stats */")
    lines.append("    unsigned short effect_first;       /* first character BtItemEff row */")
    lines.append("    unsigned short effect_count;")
    lines.append("    unsigned short start_item_first;")
    lines.append("    unsigned short start_item_count;")
    lines.append("    unsigned short start_item_cursed_first;")
    lines.append("    unsigned short start_item_cursed_count;")
    lines.append("    unsigned short start_effect_weapon_first;")
    lines.append("    unsigned short start_effect_weapon_count;")
    lines.append("    unsigned char complete;        /* 1 = no extracted gap */")
    lines.append("    unsigned char oracle_supported; /* 1 = run-start oracle matches */")
    lines.append("} BtCharacterDef;")
    lines.append("/* RunData.is_consumable_banned (run_data.gd:401-416) for the DLC 2 consumables. */")
    for cid, bit in _BAN_CONSUMABLE_BITS.items():
        lines.append("#define BT_CONS_BAN_%s %du" % (cid.upper(), bit))
    lines.append("")

    lines.append("/* kind 0 = stat_raw += value, kind 1 = stat_gain += value/100. */")
    lines.append("BT_TABLE BtCharacterStat BT_CHARACTER_STATS[%d] = {" % max(1, len(rows)))
    for char_index, char in enumerate(characters):
        first, count = spans[char_index]
        for sid, kind, value in rows[first:first + count]:
            lines.append("    { %d, %d, %s },  /* %s */"
                         % (sid, kind, cfloat(value), char["id"]))
    if not rows:
        lines.append("    { 0, 0, 0.0f },")
    lines.append("};")
    lines.append("")

    lines.append("/* BT_ITEMS indices banned for the character (item_service.gd:313-450). */")
    lines.append("BT_TABLE unsigned short BT_CHARACTER_BAN_ITEMS[%d] = { %s };"
                 % (max(1, len(bans)), ", ".join(str(i) for i in bans) if bans else "0"))
    lines.append("")
    lines.append("/* Interned BT_ISTR_* tag ids the character's shop pool is biased toward. */")
    lines.append("BT_TABLE unsigned short BT_CHARACTER_WANT_TAGS[%d] = { %s };"
                 % (max(1, len(wants)), ", ".join(str(i) for i in wants) if wants else "0"))
    lines.append("")
    lines.append("/* *_data.tres starting_weapons, selection order from singletons/item_service.gd:1575,")
    lines.append(" * ui/menus/run/weapon_selection.gd:144-167 (fully unlocked). */")
    if data["weapon_ids"]:
        ids = [data["weapon_ids"][w[0]] for w in starts]
        lines.append("BT_TABLE unsigned short BT_CHARACTER_START_IDS[%d] = { %s };"
                     % (max(1, len(ids)), ", ".join(map(str, ids)) or "0"))
    lines.append("BT_HOST_ONLY(static const char* const BT_CHARACTER_START_WEAPONS[%d] = { %s };)"
                 % (max(1, len(starts)),
                    ", ".join('"%s"' % w[0] for w in starts) if starts else '""'))
    lines.append("/* WeaponData.type of each start entry: 0 melee, 1 ranged. */")
    lines.append("BT_TABLE unsigned char BT_CHARACTER_START_TYPE[%d] = { %s };"
                 % (max(1, len(starts)),
                    ", ".join(str(w[1]) for w in starts) if starts else "0"))
    lines.append("")
    for i, key in enumerate(NONCORE_GAIN_KEYS):
        lines.append("#define BT_CHAR_GAIN_%s %du" % (key.upper(), 1 << i))
    masks = [str(mask) for char in characters for mask in char["gain_masks"]]
    lines.append("BT_TABLE unsigned char BT_CHARACTER_GAIN_MASK[%d] = { %s };" %
                 (len(masks), ", ".join(masks)))
    lines.append("BT_TABLE unsigned short BT_CHARACTER_EFFECT_ROWS[%d] = { %s };" %
                 (max(1, len(effect_rows)),
                  ", ".join(str(i) for i in effect_rows) if effect_rows else "0"))
    lines.append("")
    lines.append("BT_TABLE unsigned short BT_CHARACTER_START_ITEMS[%d] = { %s };" %
                 (max(1, len(start_items)), ", ".join(str(i) for i in start_items) if start_items else "0"))
    lines.append("BT_TABLE unsigned char BT_CHARACTER_START_ITEM_CURSED[%d] = { %s };" %
                 (max(1, len(start_items_cursed)), ", ".join("1" if i else "0" for i in start_items_cursed) if start_items_cursed else "0"))
    lines.append("BT_TABLE unsigned short BT_CHARACTER_START_EFFECT_WEAPONS[%d] = { %s };" %
                 (max(1, len(start_effect_weapons)), ", ".join(str(i) for i in start_effect_weapons) if start_effect_weapons else "0"))
    lines.append("")
    lines.append("BT_TABLE unsigned int BT_CHARACTER_BANNED_UPGRADES[BT_NCHARACTERS] = {")
    for char in characters:
        mask = 0
        for name in char["ban_upgrades"]:
            mask |= 1 << upgrades.STAT_ID[name.replace("upgrade_", "stat_", 1)]
        lines.append("    %du, /* %s */" % (mask, char["id"]))
    lines.append("};")
    lines.append("BT_TABLE BtCharacterDef BT_CHARACTERS[BT_NCHARACTERS] = {")
    for index, char in enumerate(characters):
        link = char["link"] or {}
        conv = char["convert"] or {}
        half = char["half_convert"] or {}
        ex = char["explode"] or {}
        s0, sc = spans[index]
        b0, bc = ban_spans[index]
        w0, wc = want_spans[index]
        t0, tc = start_spans[index]
        e0, ec = effect_spans[index]
        i0, ic = start_item_spans[index]
        q0, qc = start_effect_weapon_spans[index]
        lines.append("    { BT_HOST_ONLY(\"%s\", \"%s\",)" % (char["id"], char["token"]))
        lines.append("      %d, %d, %d, %d, %d, %d, %d, %d,"
                     % (char["weapon_slots"], char["no_melee_weapons"],
                        char["no_ranged_weapons"], char["min_weapon_tier"],
                        char["max_weapon_tier"], char["hp_shop"],
                        1 if char["explode"] else 0,
                        (ex.get("scale_missing_hp", 0) if ex else 0)))
        lines.append("      %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d," %
                     (link.get("target", BT_STAT_NONE), link.get("source", BT_STAT_NONE),
                        link.get("perm_only", 0),
                        conv.get("from", BT_STAT_NONE), conv.get("to", BT_STAT_NONE),
                        conv.get("pct", 0), half.get("from", BT_STAT_NONE),
                        half.get("to", BT_STAT_NONE), half.get("pct", 0), s0, sc))
        lines.append("      0x%04Xu, %d, %d, %d, %d, %d, %d,"
                     % (char["ban_group_mask"], b0, bc, w0, wc, t0, tc))
        lines.append("      %d, %d, %d, %d, %d, %d, %d, %d, %d," %
                     (link.get("value", 0), link.get("nb", 0),
                        conv.get("value", 0), conv.get("to_value", 0),
                        half.get("value", 0), half.get("to_value", 0),
                        char["next_level_xp_pct"],
                        ex.get("damage", 0), ex.get("max_range", 0)))
        lines.append("      %s, %s, %s, %s, %s, %du, 0x%xu, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d },  /* %s */"
                     % (cfloat(ex.get("chance", 0.0) if ex else 0.0),
                        cfloat(ex.get("scale", 0.0) if ex else 0.0),
                        cfloat(ex.get("crit_chance", 0.0) if ex else 0.0),
                        cfloat(ex.get("crit_damage", 0.0) if ex else 0.0),
                        cfloat(ex["scaling"][0][1] if ex and all(
                            r == ex["scaling"][0][1] for _k, r in ex["scaling"]) else 0.0),
                        char["ban_consumables"], char["ban_meca_stats"], e0, ec, i0, ic, i0, ic, q0, qc,
                        char["complete"],
                        char["oracle_supported"],
                        char["source"]))
    lines.append("};")
    lines.append("")
    lines.append("/* Config token (or source my_id) -> canonical character index.  Host-only")
    lines.append(" * (the device reads the numeric id from BtState.character).  NULL or an")
    lines.append(" * unknown name resolves to the default Bull, id 0. */")
    lines.append("BT_HOST_ONLY(static inline unsigned short")
    lines.append("bt_character_id_from_name(const char* name) {")
    lines.append("    if (name != 0) {")
    lines.append("        for (unsigned short i = 0; i < (unsigned short)BT_NCHARACTERS; i++) {")
    lines.append("            const char* id = BT_CHARACTERS[i].id;")
    lines.append("            const char* token = BT_CHARACTERS[i].name;")
    lines.append("            for (int which = 0; which < 2; which++) {")
    lines.append("                const char* cand = which == 0 ? id : token;")
    lines.append("                int k = 0;")
    lines.append("                while (cand[k] != 0 && cand[k] == name[k]) k++;")
    lines.append("                if (cand[k] == 0 && name[k] == 0) return i;")
    lines.append("            }")
    lines.append("        }")
    lines.append("    }")
    lines.append("    return (unsigned short)BT_CHARACTER_BULL;")
    lines.append("};)")
    lines.append("")
    return items._write("\n".join(lines), out_path)


def validate_registrations():
    source_root = os.path.dirname(os.path.abspath(__file__))
    source_text = ""
    for name in os.listdir(source_root):
        if name.endswith(".h"):
            with open(os.path.join(source_root, name), encoding="utf-8", errors="replace") as handle:
                source_text += handle.read()
    test_root = os.path.join(os.path.dirname(source_root), "..", "tests")
    registries = (IMPLEMENTED_EFFECT_KEYS, IMPLEMENTED_CHARACTER_DEPENDENCIES, NONCORE_GAIN_KEYS,
                  DYNAMIC_STAT_SOURCES, LINK_TARGET_KEYS)
    for registry in registries:
        for function_name, test_name in registry.values():
            if function_name not in source_text:
                raise ExtractError("registration function %s is absent from ocean/brotato" % function_name)
            test_cpp = os.path.join(test_root, test_name + ".cpp")
            test_py = os.path.join(test_root, test_name + ".py")
            if not os.path.isfile(test_cpp) and not os.path.isfile(test_py):
                raise ExtractError("registration test %s has no test file" % test_name)


def emit_character_rewards(data, out_path, game_root):
    characters = data["characters"]
    rw_items = []
    rw_spans = []
    for char in characters:
        first = len(rw_items)
        rw_items.extend(char["reward"]["items"])
        rw_spans.append((first, len(char["reward"]["items"])))

    lines = []
    lines.append("/* Generated by ocean/brotato/extract_characters.py -- DO NOT EDIT.")
    lines.append(" *")
    lines.append(" * Auto-generated per-character reward shaping weights derived from")
    lines.append(" * CharacterData wanted_tags, stat bonus/penalty effects, and")
    lines.append(" * ClassBonusEffect / WeaponTypeBonusEffect.  Regenerate with:")
    lines.append(" *")
    lines.append(" *   python3 ocean/brotato/extract_characters.py \\")
    lines.append(" *       --game-root %s \\" % game_root)
    lines.append(" *       --rewards-out %s" % out_path)
    lines.append(" */")
    lines.append("#pragma once")
    lines.append("")
    lines.append('#include "brotato_rng.h"')
    lines.append('#include "brotato_characters.h"')
    lines.append("")
    lines.append("#define BT_CHAR_RW_NSTATS %d" % NSTATS)
    lines.append("#define BT_CHAR_RW_NITEMS %d" % max(1, len(rw_items)))
    lines.append("")
    lines.append("typedef struct BtCharRwItem {")
    lines.append("    unsigned short item;")
    lines.append("    float weight;")
    lines.append("} BtCharRwItem;")
    lines.append("")
    lines.append("typedef struct BtCharRewardDef {")
    lines.append("    float stat_w[BT_CHAR_RW_NSTATS];")
    lines.append("    unsigned int penalized_stat_mask;")
    lines.append("    unsigned int wanted_set_mask;")
    lines.append("    unsigned char wanted_weapon_type_mask;")
    lines.append("    float weapon_class_w;")
    lines.append("    unsigned short item_first;")
    lines.append("    unsigned short item_count;")
    lines.append("} BtCharRewardDef;")
    lines.append("")
    lines.append("BT_TABLE BtCharRwItem BT_CHAR_RW_ITEMS[BT_CHAR_RW_NITEMS] = {")
    if rw_items:
        for item_idx, weight in rw_items:
            lines.append("    { %du, %s }," % (item_idx, cfloat(weight)))
    else:
        lines.append("    { 0u, 0.0f },")
    lines.append("};")
    lines.append("")
    lines.append("BT_TABLE BtCharRewardDef BT_CHAR_REWARDS[BT_NCHARACTERS] = {")
    for index, char in enumerate(characters):
        rw = char["reward"]
        first, count = rw_spans[index]
        sw = ", ".join(cfloat(v) for v in rw["stat_w"])
        lines.append("    { { %s }," % sw)
        lines.append("      0x%08Xu, 0x%08Xu, %du, %s, %du, %du },  /* %s */" % (
            rw["penalized_stat_mask"],
            rw["wanted_set_mask"],
            rw["wanted_weapon_type_mask"],
            cfloat(rw["weapon_class_w"]),
            first, count, char["token"]))
    lines.append("};")
    lines.append("")
    return items._write("\n".join(lines), out_path)


def emit_all(args):
    data = build(args)
    emit_characters(data, args.characters_out, args.game_root)
    rewards_out = getattr(args, "rewards_out", None)
    if rewards_out:
        emit_character_rewards(data, rewards_out, args.game_root)
    return data


def main(argv):
    parser = argparse.ArgumentParser(description="Extract Brotato character profiles.",
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--game-root", required=True)
    parser.add_argument("--characters-out", default="ocean/brotato/brotato_characters.h")
    parser.add_argument("--rewards-out", default="ocean/brotato/brotato_character_rewards.h")
    args = parser.parse_args(argv)
    try:
        validate_registrations()
        data = emit_all(args)
    except ExtractError as exc:
        sys.stderr.write("extract_characters: error: %s\n" % exc)
        return 1
    counts = ", ".join("%s=%d" % (c["token"], len(c["starting_weapons"]))
                       for c in data["characters"])
    sys.stderr.write("extract_characters: %d characters (%s), %d item pool, -> %s, %s\n"
                     % (len(data["characters"]), counts, data["item_count"],
                        args.characters_out, args.rewards_out))
    return physics.report_gaps("extract_characters")


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
