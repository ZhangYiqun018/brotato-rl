#!/usr/bin/env python3
"""Extract Brotato wave spawn groups, unit kinds, stats and attack behavior
into the portable headers ``brotato_waves.h`` and ``brotato_attacks.h``.

Ground truth is the recovered single-pack v1.2 Godot 3.x project
(``--game-root``).  Every emitted row is
derived from the real ``.tres`` resources and ``.tscn`` scenes -- nothing is
hand-authored and no value is invented.  The generator is fully deterministic
(no RNG, stable sorting): rerunning it reproduces byte-identical headers.

What is resolved from source
----------------------------
* Zone definitions (the ``zones`` array of ``singletons/zone_service.tscn``,
  indexed by ``my_id``): per-wave resources, global all-wave groups, horde
  groups, loot groups, and every DLC's ``groups_in_all_zones``.
* Wave resources (``wave_N.tres``): duration, ``max_enemies`` and the group
  list (including *every* ``min_difficulty`` row -- D1/D2/D4 groups are the D5
  spawn streams and must not be dropped).
* Group resources (``wave_group_data.gd``): timing, chance, repeat count and
  interval reduction, area / edge placement, horde/boss/loot/neutral flags,
  ``min_difficulty`` and the ``min_wave``/``max_wave`` window.
* Unit resources (``wave_unit_data.gd``): resolved unit scene, ``type``,
  min/max count, spawn chance, and ``additional_min_distance_from_player``
  (extra distance added to the 300px spawn ring around the player).
* Item-granted extra groups: every ``ExtraEnemyEffect``
  (``effects/items/extra_enemy_effect.gd``) references a wave-group resource
  through ``extra_group_data`` (RunData keys them by ``resource_path``).
  Those groups are outside any zone, so they are extracted as a canonical
  tail block of ``BT_GROUPS`` (one copy per zone, like the DLC
  ``groups_in_all_zones``) and exposed as ``BT_ITEM_EXTRA_GROUPS`` -- the
  ordinal ``BtItemEff.extra_group`` holds -- with every referenced unit.
* Enemy ``stats.gd`` resources: health / health growth, speed (+ absolute
  ``speed_randomization``), damage / growth, attack cooldown, material value,
  gold spread, knockback resistance, consumable drop chances and tier bounds,
  armor / growth.
* Elite and boss registries (each zone's ``elites`` + ``meca_elites`` +
  ``mutant_elites`` and ``bosses`` arrays, in SOURCE ARRAY order) as *explicit
  index lists* so bosses can never be selected as elites.
* Elite/horde schedule constants from ``run_data.gd:init_elites_spawn``.
* Attack behaviors from each unit scene (``AttackBehavior`` node plus the
  ``States/StateN`` escalation states) -- behavior kind, projectile scene and
  its *real* collision shape (circle/rect), projectile count/speed/spread,
  charge duration/speed/target/timing, cooldown and initial cooldown, and
  spawner ``enemy_to_spawn`` references.
* The ordered GLOBAL-RNG draws a fresh enemy node makes that a pooled respawn
  does not (and vice versa): the ``Enemy._idle_playback_speed`` member
  initializer, every movement/attack behavior node's ``_ready`` (in Godot's
  final child order), the ``$MovementBehavior`` ``init()`` chain and the
  ``Unit.init`` speed jitter, versus ``Unit.respawn``'s jitter and the root
  ``AttackBehavior.reset()``.  Each row carries the real ``rand_range`` bounds
  and the base the source adds after the draw as raw IEEE-754 binary64 words
  (the pinned engine draws in FP64; MSL has no ``double``), an ADD flag for
  whether the base is applied at all, the phase (fresh/reuse/both) and the
  semantic destination member.

Anything the generator cannot prove from the sources raises ``ExtractError``
instead of silently emitting a default.

Usage::

    python3 ocean/brotato/extract_gameplay.py \\
        --game-root     /path/brotato_v1.2_recovered \\
        --waves-out     ocean/brotato/brotato_waves.h \\
        --attacks-out   ocean/brotato/brotato_attacks.h
"""

import argparse
import math
import os
import re
from pathlib import Path
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_physics as physics  # noqa: E402  (reuse the .tscn/.tres parser)
import extract_item_sets as item_sets  # noqa: E402

ExtractError = physics.ExtractError
Refs = physics._EXTREF_RE  # noqa: F841  (kept for readability)

_ANY_REF_RE = re.compile(r"ExtResource\(\s*(\d+)\s*\)")
_INNER_ARRAY_RE = re.compile(r"\[([^\[\]]*)\]")

# WaveUnitData.Type {PLAYER, ENEMY, NEUTRAL, STRUCTURE, BOSS, PET}
UNIT_TYPE_ENEMY = 1
UNIT_TYPE_NEUTRAL = 2
UNIT_TYPE_BOSS = 4

# BtSpawnGroup.is_* / schedule EliteType enum (run_data.gd)
ELITE_TYPE_ELITE = 0
ELITE_TYPE_HORDE = 1

# Attack behavior codes
BEH_NONE = 0
BEH_SHOOT = 1
BEH_CHARGE = 2
BEH_SPAWN = 3
BEH_JUMP = 4
BEH_UNKNOWN = 254

_BEH_BY_SCRIPT = {
    "attack_behavior": BEH_NONE,
    "shooting_attack_behavior": BEH_SHOOT,
    "charging_attack_behavior": BEH_CHARGE,
    # charging_attack_deflect_bullet_behavior.gd extends ChargingAttackBehavior
    "charging_attack_deflect_bullet_behavior": BEH_CHARGE,
    "spawning_attack_behavior": BEH_SPAWN,
    "jump_attack_behavior": BEH_JUMP,
}

# Projectile shape codes
SHAPE_BULLET = 0
SHAPE_PILLAR = 1
SHAPE_SLASH = 2
SHAPE_OTHER = 3
# slash_projectile_2.tscn shares slash_projectile.tscn's shoot-animation
# keyframes but puts its Hitbox node at (165,-15) instead of (0,-15), so the
# sweep origin differs and the sim carries a separate shape code.
SHAPE_SLASH2 = 4
# projectiles/laser_enemy: enemy_laser.gd follows its shooter with the Hitbox
# rectangle ahead of it (enemy_laser.tscn) or centred on it
# (enemy_laser_infinite.tscn); enemy_laser_follow.gd stays put and turns
# toward the target.  brotato_combat.h carries the geometry this validates.
SHAPE_LASER = 5
SHAPE_LASER_CENTER = 6
SHAPE_LASER_FOLLOW = 7
_LASER_HALF = (2000.0, 15.0)
_LASER_TRACKING = 1.5


# --------------------------------------------------------------------------
# Property helpers
# --------------------------------------------------------------------------
def _refs(parsed, value):
    """All ExtResource paths referenced by a property value."""
    return [parsed.ext_path(i) for i in _ANY_REF_RE.findall(value or "")]


def _one_ref(parsed, value, where):
    hits = _refs(parsed, value)
    if len(hits) != 1:
        raise ExtractError("%s: expected exactly one resource ref, got %r"
                           % (where, value))
    return hits[0]


# ProgressData.active_dlc_stats of the simulated run: every DLC is active, so
# abyssal_terrors contributes "curse" and primal_dread "evolution".
ACTIVE_DLC_STATS = ("curse", "evolution")


def get_str(props, key, default=None):
    value = props.get(key)
    if value is None:
        return default
    value = value.strip()
    if value.startswith('"') and value.endswith('"'):
        return value[1:-1]
    return value


def get_int(props, key, default):
    value = props.get(key)
    return default if value is None else int(float(value))


def get_float(props, key, default):
    value = props.get(key)
    return default if value is None else float(value)


def get_bool(props, key, default):
    value = props.get(key)
    if value is None:
        return default
    return value.strip() == "true"


# --------------------------------------------------------------------------
# stats.gd resource
# --------------------------------------------------------------------------
# Defaults mirror the `export` initializers in entities/units/unit/stats.gd.
STATS_DEFAULTS = {
    "health": 1,
    "health_increase_each_wave": 1.0,
    "speed": 300,
    "speed_randomization": 0,
    "damage": 1,
    "damage_increase_each_wave": 1.0,
    "attack_cd": 30.0,
    "value": 1,
    "knockback_resistance": 0.0,
    "gold_spread": 0,
    "can_drop_consumables": True,
    "always_drop_consumables": False,
    "base_drop_chance": 0.01,
    "item_drop_chance": 0.01,
    "min_consumable_tier": 0,
    "max_consumable_tier": 0,
    "armor": 0,
    "armor_increase_each_wave": 0.0,
    "generate_blood": True,
}


def parse_stats(resolver, ref, where):
    if not isinstance(ref, tuple):
        raise ExtractError("%s: 'stats' is not a resource reference (%r)"
                           % (where, ref))
    if ref[0] == "sub":
        _, file_path, sub_id = ref
        parsed = physics.parse_file(file_path)
        block = parsed.subs.get(sub_id)
        if block is None:
            raise ExtractError("%s: missing stats SubResource( %d )"
                               % (file_path, sub_id))
        props = block["props"]
    else:
        parsed = resolver.parse(ref[1])
        if parsed.kind != "resource":
            raise ExtractError("%s: stats %s is not a gd_resource"
                               % (where, ref[1]))
        props = parsed.root_props

    out = {}
    for key, default in STATS_DEFAULTS.items():
        if isinstance(default, bool):
            out[key] = get_bool(props, key, default)
        elif isinstance(default, int):
            out[key] = get_int(props, key, default)
        else:
            out[key] = get_float(props, key, default)
    out["_src"] = parsed.path if ref[0] != "sub" else ref[1]
    return out


# --------------------------------------------------------------------------
# Attack behavior extraction
# --------------------------------------------------------------------------
def behavior_code(script):
    if not script:
        return None
    m = re.search(r"attack_behaviors/([a-z_]+)\.gd", str(script))
    if not m:
        return BEH_UNKNOWN
    return _BEH_BY_SCRIPT.get(m.group(1), BEH_UNKNOWN)


def projectile_shape(resolver, res_path, where):
    """Return ``(code, shape_type, radius, half_x, half_y)`` for a projectile."""
    table = physics.flatten_scene(resolver, res_path, {})
    shape_ref = None
    for key in ("Hitbox/Collision", "Collision", "Hurtbox/Collision"):
        node = table.get(key)
        if node is not None and "shape" in node:
            shape_ref = node["shape"]
            break
    if shape_ref is None:
        raise ExtractError("%s: no collision shape found in %s" % (where, res_path))

    if not isinstance(shape_ref, tuple):
        raise ExtractError("%s: shape is not a resource reference (%r)"
                           % (where, shape_ref))
    if shape_ref[0] == "sub":
        _, file_path, sub_id = shape_ref
        parsed = physics.parse_file(file_path)
        block = parsed.subs.get(sub_id)
        if block is None:
            raise ExtractError("%s: missing shape SubResource( %d )" % (file_path, sub_id))
        stype = block["type"]
        props = block["props"]
    else:
        parsed = resolver.parse(shape_ref[1])
        stype = None
        props = {}
        if parsed.kind == "resource":
            props = parsed.root_props
            stype = "Resource"
        else:
            sub = physics.flatten_scene(resolver, shape_ref[1], {})
            # external shapes are plain resources in practice
            raise ExtractError("%s: external shape %s is not a gd_resource"
                               % (where, shape_ref[1]))

    radius = half_x = half_y = 0.0
    if stype == "CircleShape2D":
        radius = get_float(props, "radius", 10.0)
    elif stype == "RectangleShape2D":
        ext = props.get("extents", "Vector2( 0, 0 )")
        m = physics._VEC2_RE.match(ext.strip())
        if not m:
            raise ExtractError("%s: bad RectangleShape2D extents %r" % (where, ext))
        half_x, half_y = float(m.group(1)), float(m.group(2))
        radius = max(half_x, half_y)
    elif stype == "CapsuleShape2D":
        radius = get_float(props, "radius", 10.0)
        half_y = get_float(props, "height", 20.0) * 0.5
    else:
        # unknown / polygon shapes: keep the scene, mark as "other"
        pass

    stem = os.path.basename(res_path)
    root_script = table.get(".", {}).get("script")
    root_script = root_script[1] if isinstance(root_script, tuple) else ""
    if root_script.endswith(("/laser_enemy/enemy_laser.gd", "/laser_enemy/enemy_laser_follow.gd")):
        col = physics.parse_vec2(table.get("Hitbox/Collision", {}).get("position"), where)
        hb = physics.parse_vec2(table.get("Hitbox", {}).get("position"), where)
        if stype != "RectangleShape2D" or (half_x, half_y) != _LASER_HALF or hb != (0.0, 0.0):
            raise ExtractError("%s: laser %s geometry %s %s %s" % (where, res_path, stype,
                                                                 (half_x, half_y), hb))
        if root_script.endswith("enemy_laser_follow.gd"):
            track = float(table["."].get("tracking_speed", 0.5))
            if col != (_LASER_HALF[0], 0.0) or track != _LASER_TRACKING:
                raise ExtractError("%s: follow laser %s at %s tracking %s" % (where, res_path, col, track))
            return SHAPE_LASER_FOLLOW, stype, max(half_x, half_y), half_x, half_y
        if col == (_LASER_HALF[0], 0.0):
            return SHAPE_LASER, stype, max(half_x, half_y), half_x, half_y
        if col == (0.0, 0.0):
            return SHAPE_LASER_CENTER, stype, max(half_x, half_y), half_x, half_y
        raise ExtractError("%s: laser %s collision at %s" % (where, res_path, col))
    if "pillar" in stem:
        code = SHAPE_PILLAR
    elif stem.startswith("slash_projectile_2"):
        code = SHAPE_SLASH2
    elif "slash" in stem:
        code = SHAPE_SLASH
    elif stype in ("CircleShape2D", None):
        code = SHAPE_BULLET
    else:
        code = SHAPE_OTHER
    return code, (stype or "?"), radius, half_x, half_y


# Fields that all shooting/charging/spawning behaviors expose (defaults from
# the `export` initializers in the respective `.gd`).
_SHOOT_DEFAULTS = {
    "projectile_speed": 3000, "projectile_speed_randomization": 0,
    "speed_change_after_each_projectile": 0, "cooldown": 60.0,
    "initial_cooldown": 0, "max_cd_randomization": 10,
    "long_cooldown_every_x_shoots": 0, "long_cooldown": 0,
    "damage": 1, "damage_increase_each_wave": 1.0, "min_range": 0,
    "max_range": 500, "attack_anim_speed": 1.0,
    "base_direction_randomization": 0.0, "base_direction_constant_spread": False,
    "alternate_between_base_direction_spread": False, "random_direction": False,
    "number_projectiles": 1, "projectile_spread": 0.0,
    "spawn_projectiles_on_target": False, "projectile_spawn_spread": 0,
    "projectile_spawn_only_on_borders": False, "constant_spread": False,
    "constant_spread_rand_base_pos": 0.0, "atleast_one_projectile_on_target": False,
    "shoot_towards_unit": False, "shoot_in_unit_direction": False,
    "shoot_away_from_unit": False, "shoot_from_proj_pos_towards_player": False,
    "random_rotation": 0.0, "rotate_projectile": True,
    "delete_projectile_on_death": False,
    # v1.2 exports (shooting_attack_behavior.gd:44-55)
    "use_specific_angle": False, "parallel_slashes": False, "parallel_spacing": 40.0,
    "parallel_angle_offset": 0.0, "scale_projectiles_with_count": False,
    "min_projectile_scale": 0.5, "forward_spawn_offset": 0.0, "use_transform_offset": False,
    "move_locked": False, "aim_from_unit": False, "recovery_cooldown": 0,
}
_CHARGE_DEFAULTS = {
    "cooldown": 60.0, "long_cooldown_every_x_shoots": 0, "long_cooldown": 0.0,
    "max_cd_randomization": 10, "min_range": 0, "max_range": 300,
    "attack_anim_speed": 1.0, "charge_duration": 1.0, "charge_speed": 500.0,
    "target_calculation_timing": 0, "target": 0, "rand_target_size": -1,
    "only_positions_in_target_direction": False,
    "scale_charge_duration_with_range": False,
    "range_X": -1, "range_Y": -1, "recovery_duration": 0.05,
    "deflect_stop_before_CD": 20.0,
}
_JUMP_DEFAULTS = {
    # jump_attack_behavior.gd:4-12 (landing_radius and damage are never read)
    "cooldown": 0.5, "jump_duration": 1.2, "jump_height": 250.0, "jump_delay": 0.6,
    "landing_cooldown": 1.0, "min_range": 0, "max_range": 500,
}
_SPAWN_DEFAULTS = {
    "cooldown": 60.0, "max_cd_randomization": 10, "attack_anim_speed": 1.0,
    "nb_to_spawn": 1, "spawn_at_random_pos": False,
    "spawn_in_radius_around_unit": -1, "max_nb_of_spawns": -1,
    "spawn_random_pos_area": -1, "spawn_at_player_range": False,
    "spawn_at_player_radius": 250, "max_unit_to_spawn": -1,
}


_DEGREES_RE = re.compile(r"-?\d+(?:\.\d+)?")


def _load(node, defaults):
    out = {}
    for key, default in defaults.items():
        if isinstance(default, bool):
            out[key] = get_bool(node, key, default)
        elif isinstance(default, int):
            out[key] = get_int(node, key, default)
        else:
            out[key] = get_float(node, key, default)
    return out


_RAW_EXT_RES_RE = re.compile(
    r'\[ext_resource\s+path="([^"]+)"\s+type="(\w+)"\s+id=(\d+)\]')
_RAW_INSTANCE_RE = re.compile(r'instance\s*=\s*ExtResource\(\s*(\d+)\s*\)')
_RAW_ANIM_LINE_RE = re.compile(
    r'(?m)^\s*anims/shoot\s*=\s*(ExtResource\(\s*\d+\s*\)|'
    r'SubResource\(\s*\d+\s*\))\s*$')


def _raw_ext_paths(text):
    """``{id: (path, type)}`` for every ext_resource line of a scene/resource."""
    return {int(i): (p, t) for p, t, i in _RAW_EXT_RES_RE.findall(text)}


def _raw_anim_props(resolver, scene_res, seen=None):
    """``(props_text, description)`` of the kind scene's ``anims/shoot``.

    The shared ``.tscn`` reader drops property keys that contain ``/``
    (extract_physics ``_PROP_RE``), so ``anims/shoot`` -- and with it the whole
    shoot-animation timing -- is read here from the raw text.  The definition
    is inherited: a scene with no ``anims/shoot`` of its own uses the value of
    the base scene it instances (enemy.tscn's ``shoot.tres``)."""
    seen = set() if seen is None else seen
    if scene_res in seen:
        return None
    seen.add(scene_res)
    text = open(resolver.find(scene_res), "r", encoding="utf-8",
                errors="replace").read()
    m = _RAW_ANIM_LINE_RE.search(text)
    if m:
        value = m.group(1)
        sub = re.match(r"SubResource\(\s*(\d+)\s*\)", value)
        if sub:
            block = re.compile(
                r'(?ms)^\[sub_resource\s+type="Animation"\s+id=%d\]\s*$\n'
                r'((?:(?!\[sub_resource|\[node |\[ext_resource|\[connection|'
                r'\[editable).)*)' % int(sub.group(1)))
            sm = block.search(text)
            if sm is None:
                raise ExtractError("%s: anims/shoot SubResource(%s) is missing"
                                   % (scene_res, sub.group(1)))
            return sm.group(1), "%s SubResource(%s)" % (scene_res, sub.group(1))
        em = re.match(r"ExtResource\(\s*(\d+)\s*\)", value)
        ext = _raw_ext_paths(text).get(int(em.group(1)))
        if ext is None:
            raise ExtractError("%s: anims/shoot ExtResource(%s) is missing"
                               % (scene_res, em.group(1)))
        # an Animation .tres holds its properties after the [resource] header
        body = open(resolver.find(ext[0]), "r", encoding="utf-8",
                    errors="replace").read()
        if "[resource]" in body:
            body = body[body.index("[resource]"):]
        return body, ext[0]
    for inst in _RAW_INSTANCE_RE.finditer(text):
        base = _raw_ext_paths(text).get(int(inst.group(1)))
        if base is None or base[1] != "PackedScene":
            continue
        found = _raw_anim_props(resolver, base[0], seen)
        if found is not None:
            return found
    return None


def _raw_track_props(props_text):
    """``{track_id: {prop: value}}`` from the raw text of an Animation.

    A track's properties are one ``tracks/<id>/<prop> = value`` line each, and
    a ``keys`` value spans several lines; continuation lines are appended to
    the property they follow."""
    tracks = {}
    tid = None
    key = None
    for line in props_text.splitlines():
        m = re.match(r"tracks/(\d+)/(\S+)\s*=\s*(.*)$", line)
        if m:
            tid = int(m.group(1))
            key = m.group(2)
            tracks.setdefault(tid, {})[key] = m.group(3)
        elif tid is not None and key is not None and line.strip():
            tracks[tid][key] += " " + line.strip()
    return tracks


def _raw_animation_times(props_text, where):
    """``(shoot_time, length)`` from the raw text of one Animation resource.

    ``AnimationPlayer`` fires a ``.`` method key on the frame whose position
    reaches its time and emits ``animation_finished`` when the position reaches
    the Animation ``length`` (Godot's default 1.0 is only written when it
    differs, so an inline animation with no ``length`` line is 1.0 s)."""
    m = re.search(r'(?m)^length\s*=\s*([\d.]+)\s*$', props_text)
    length = float(m.group(1)) if m else 1.0
    found = None
    for _tid, track in sorted(_raw_track_props(props_text).items()):
        if (track.get("type") or "").strip('"') != "method":
            continue
        pm = re.search(r'NodePath\(\s*"([^"]*)"\s*\)', track.get("path", ""))
        if pm is None or pm.group(1) != ".":
            continue
        keys = track.get("keys", "")
        km = re.search(r'"times"\s*:\s*PoolRealArray\(([^)]*)\)', keys)
        names = re.findall(r'"method"\s*:\s*"([^"]+)"', keys)
        if km is None or not names:
            raise ExtractError("%s: method track without times/methods" % where)
        stamps = [float(t) for t in km.group(1).replace(",", " ").split()]
        if len(stamps) != len(names):
            raise ExtractError("%s: method track times/methods disagree" % where)
        for t, name in zip(stamps, names):
            if name == "shoot":
                if found is not None:
                    raise ExtractError("%s: two shoot method keys" % where)
                found = t
    return found, length


def _anim_frames(seconds, speed, where):
    if not speed > 0.0:
        raise ExtractError("%s: attack_anim_speed must be positive" % where)

    def f32(x):
        return struct.unpack("<f", struct.pack("<f", x))[0]

    # AnimationPlayer 在 play() 当帧已推进一次，位置按 real_t 逐次累加。
    step = f32(f32(1 / 60) * f32(speed))
    key = f32(seconds)
    pos = 0.0
    for frame in range(65536):
        pos = f32(pos + step)
        if pos >= key:
            return frame
    raise ExtractError("%s: animation time exceeds u16 frames" % where)


def _shoot_animation_frames(resolver, kind_scene, speed, where):
    """``(shoot_at_f, anim_len_f)`` for the kind scene's ``anims/shoot``."""
    found = _raw_anim_props(resolver, kind_scene)
    if found is None:
        raise ExtractError("%s: no `anims/shoot` anywhere in the scene chain"
                           % where)
    props, src = found
    at, length = _raw_animation_times(props, "%s (%s)" % (src, where))
    if at is None:
        raise ExtractError("%s: shoot animation %s has no `shoot` method key"
                           % (where, src))
    if at > length + 1e-9:
        raise ExtractError("%s: %s fires `shoot` at %.6f after length %.6f"
                           % (where, src, at, length))
    return _anim_frames(at, speed, where), _anim_frames(length, speed, where)


_SPAWN_HANDLER_RE = re.compile(
    r"func\s+_on_AttackBehavior_wanted_to_spawn_an_enemy\s*\([^)]*\)[^:]*:")


def _spawn_self_die(resolver, table, scene):
    """1 when the scene root's spawn handler dies right after the emit.

    ``slasher_egg.gd:4-6`` (and the DLC ``iron_lung.gd:27-30``) call the base
    ``_on_AttackBehavior_wanted_to_spawn_an_enemy`` -- which emits
    ``wanted_to_spawn_an_enemy`` -- and then ``die()``, so the unit dies the
    moment its spawning attack shoots."""
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return 0
    text = open(resolver.find(script[1]), "r", encoding="utf-8",
                errors="replace").read()
    m = _SPAWN_HANDLER_RE.search(text)
    if not m:
        return 0
    body = text[m.start():_loop_block(text, m.start())]
    return 1 if re.search(r"\bdie\s*\(", body) else 0


def extract_attack(resolver, node, kind_scene, where):
    """Parse one ``AttackBehavior`` node into a plain dict."""
    beh = behavior_code(node.get("script"))
    if beh is None:
        return None

    out = {
        "beh": beh,
        "nproj": 0, "cooldown_f": 0, "pspeed": 0, "initial_cd_f": 0,
        "proj_shape": SHAPE_BULLET, "proj_radius": 0.0,
        "proj_half_x": 0.0, "proj_half_y": 0.0,
        "spread": 0.0, "constant_spread_rand_base_pos": 0.0,
        "spread_const": 0, "spawn_target": 0, "rotate_proj": 1,
        "spawn_spread": 0, "random_dir": 0,
        "damage": 0.0, "damage_grow": 0.0,
        "charge_duration": 0.0, "charge_speed": 0.0,
        "charge_target": 0, "charge_timing": 0, "charge_dir_lock": 0,
        "range_x": -1, "range_y": -1, "recovery_duration": 0.0, "deflect_stop": 0.0,
        "jump_cd": 0.0, "jump_dur": 0.0, "jump_height": 0.0, "jump_delay": 0.0, "landing_cd": 0.0,
        "proj_speed_rand": 0, "speed_change_each": 0, "base_dir_rand": 0.0,
        "base_dir_const": 0, "alt_base_dir_spread": 0,
        "spawn_only_borders": 0, "atleast_one_on_target": 0,
        "shoot_towards_unit": 0, "shoot_in_unit_dir": 0,
        "shoot_away_from_unit": 0, "shoot_from_proj_pos": 0,
        "random_rotation": 0.0, "delete_on_death": 0,
        "long_cd_every": 0, "long_cooldown": 0, "max_cd_rand": 0,
        "min_range": 0, "max_range": 0, "degrees": [],
        "rand_target_size": 0, "scale_charge_with_range": 0,
        "spawn_at_random_pos": 0, "spawn_radius": 0, "max_nb_spawns": 0,
        "spawn_area": -1, "spawn_at_player": 0, "spawn_player_radius": 0, "boss_scale_spawns": 0,
        "spawn_kind": -1, "proj_scene": "",
        "n_degrees": 0, "degree_first": 0,
        "use_specific_angle": 0, "parallel": 0, "scale_with_count": 0, "use_transform_offset": 0, "move_locked": 0, "aim_from_unit": 0, "recovery_cd": 0, "par_spacing": 0.0, "par_angle_off": 0.0, "fwd_off": 0.0, "min_scale": 0.0, "node_x": 0.0, "node_y": 0.0,
        "shoot_at_f": 0, "anim_len_f": 0, "kill_self_on_spawn": 0,
    }

    if beh == BEH_SHOOT:
        p = _load(node, _SHOOT_DEFAULTS)
        out["nproj"] = p["number_projectiles"]
        out["cooldown_f"] = int(round(p["cooldown"]))
        out["pspeed"] = p["projectile_speed"]
        out["proj_speed_rand"] = p["projectile_speed_randomization"]
        out["speed_change_each"] = p["speed_change_after_each_projectile"]
        out["initial_cd_f"] = p["initial_cooldown"]
        out["spread"] = p["projectile_spread"]
        out["constant_spread_rand_base_pos"] = p["constant_spread_rand_base_pos"]
        out["spread_const"] = int(p["constant_spread"])
        out["spawn_target"] = int(p["spawn_projectiles_on_target"])
        out["rotate_proj"] = int(p["rotate_projectile"])
        out["spawn_spread"] = p["projectile_spawn_spread"]
        out["spawn_only_borders"] = int(p["projectile_spawn_only_on_borders"])
        out["random_dir"] = int(p["random_direction"])
        out["base_dir_rand"] = p["base_direction_randomization"]
        out["base_dir_const"] = int(p["base_direction_constant_spread"])
        out["alt_base_dir_spread"] = int(p["alternate_between_base_direction_spread"])
        out["atleast_one_on_target"] = int(p["atleast_one_projectile_on_target"])
        out["shoot_towards_unit"] = int(p["shoot_towards_unit"])
        out["shoot_in_unit_dir"] = int(p["shoot_in_unit_direction"])
        out["shoot_away_from_unit"] = int(p["shoot_away_from_unit"])
        out["shoot_from_proj_pos"] = int(p["shoot_from_proj_pos_towards_player"])
        out["random_rotation"] = p["random_rotation"]
        out["delete_on_death"] = int(p["delete_projectile_on_death"])
        out["long_cd_every"] = p["long_cooldown_every_x_shoots"]
        out["long_cooldown"] = int(round(p["long_cooldown"]))
        out["max_cd_rand"] = p["max_cd_randomization"]
        out["min_range"] = p["min_range"]
        out["max_range"] = p["max_range"]
        out["damage"] = p["damage"]
        out["damage_grow"] = p["damage_increase_each_wave"]
        out["use_specific_angle"] = int(p["use_specific_angle"])
        out["parallel"] = int(p["parallel_slashes"])
        out["par_spacing"] = p["parallel_spacing"]
        out["par_angle_off"] = p["parallel_angle_offset"]
        out["fwd_off"] = p["forward_spawn_offset"]
        out["scale_with_count"] = int(p["scale_projectiles_with_count"])
        out["min_scale"] = p["min_projectile_scale"]
        out["use_transform_offset"] = int(p["use_transform_offset"])
        # the behaviour node's own position (use_transform_offset reads `position`)
        out["node_x"], out["node_y"] = physics.parse_vec2(node.get("position"), where)
        out["move_locked"] = int(p["move_locked"])
        out["aim_from_unit"] = int(p["aim_from_unit"])
        out["recovery_cd"] = p["recovery_cooldown"]
        out["degrees"] = [float(x) for x in
                          _DEGREES_RE.findall(node.get("specific_degrees_spawns", ""))]
        proj = node.get("projectile_scene")
        if proj is None:
            proj = "res://projectiles/bullet_enemy/enemy_projectile.tscn"
        elif isinstance(proj, tuple):
            proj = proj[1]
        else:
            raise ExtractError("%s: projectile_scene is not a resource ref (%r)"
                               % (where, proj))
        proj = proj[len("preload:"):] if proj.startswith("preload:") else proj
        out["proj_scene"] = proj
        code, _t, r, hx, hy = projectile_shape(resolver, proj, where)
        out["proj_shape"] = code
        out["proj_radius"] = r
        out["proj_half_x"] = hx
        out["proj_half_y"] = hy
    elif beh == BEH_CHARGE:
        p = _load(node, _CHARGE_DEFAULTS)
        out["nproj"] = 1
        out["cooldown_f"] = int(round(p["cooldown"]))
        out["pspeed"] = int(round(p["charge_speed"]))
        out["long_cd_every"] = p["long_cooldown_every_x_shoots"]
        out["long_cooldown"] = int(round(p["long_cooldown"]))
        out["max_cd_rand"] = p["max_cd_randomization"]
        out["min_range"] = p["min_range"]
        out["max_range"] = p["max_range"]
        out["charge_duration"] = p["charge_duration"]
        out["charge_speed"] = p["charge_speed"]
        out["charge_target"] = p["target"]
        out["charge_timing"] = p["target_calculation_timing"]
        out["charge_dir_lock"] = int(p["only_positions_in_target_direction"])
        out["rand_target_size"] = p["rand_target_size"]
        out["scale_charge_with_range"] = int(p["scale_charge_duration_with_range"])
        out["range_x"] = p["range_X"]
        out["range_y"] = p["range_Y"]
        out["recovery_duration"] = p["recovery_duration"]
        if str(node.get("script")).find("charging_attack_deflect_bullet_behavior") >= 0:
            out["deflect_stop"] = p["deflect_stop_before_CD"]
    elif beh == BEH_JUMP:
        p = _load(node, _JUMP_DEFAULTS)
        out["min_range"] = p["min_range"]
        out["max_range"] = p["max_range"]
        out["jump_cd"] = p["cooldown"]
        out["jump_dur"] = p["jump_duration"]
        out["jump_height"] = p["jump_height"]
        out["jump_delay"] = p["jump_delay"]
        out["landing_cd"] = p["landing_cooldown"]
    elif beh == BEH_SPAWN:
        p = _load(node, _SPAWN_DEFAULTS)
        out["nproj"] = p["nb_to_spawn"]
        out["cooldown_f"] = int(round(p["cooldown"]))
        out["max_cd_rand"] = p["max_cd_randomization"]
        out["spawn_at_random_pos"] = int(p["spawn_at_random_pos"])
        out["spawn_radius"] = p["spawn_in_radius_around_unit"]
        out["max_nb_spawns"] = p["max_nb_of_spawns"]
        out["spawn_area"] = p["spawn_random_pos_area"]
        out["spawn_at_player"] = int(p["spawn_at_player_range"])
        out["spawn_player_radius"] = p["spawn_at_player_radius"]
        # spawning_attack_behavior.gd:43-46: a Boss parent scales nb_to_spawn by
        # number_of_enemies unless max_unit_to_spawn == 1.  Any other cap would
        # call RunData.get_number_of_enemies(), which v1.2 does not define.
        if p["max_unit_to_spawn"] not in (-1, 1):
            raise ExtractError("%s: max_unit_to_spawn %s" % (where, p["max_unit_to_spawn"]))
        out["boss_scale_spawns"] = 1 if p["max_unit_to_spawn"] == -1 else 0
        enemy = node.get("enemy_to_spawn")
        if isinstance(enemy, tuple):
            out["proj_scene"] = enemy[1]
        elif enemy is not None:
            raise ExtractError("%s: enemy_to_spawn is not a resource ref (%r)"
                               % (where, enemy))

    # The shoot animation of the scene the behavior belongs to (Enemy.
    # shoot_animation_name == "shoot"): the behavior plays it from
    # physics_process, the "." method track fires `shoot` at shoot_at_f and
    # `animation_finished` arms the next cooldown at anim_len_f.  All three
    # behaviors share that structure, so the frames are per-behavior data.
    if beh in (BEH_SHOOT, BEH_CHARGE, BEH_SPAWN):
        speed = get_float(node, "attack_anim_speed", 1.0)
        frames = _shoot_animation_frames(resolver, kind_scene, speed, where)
        out["shoot_at_f"], out["anim_len_f"] = frames
        # slasher_egg.gd:4-6 / iron_lung.gd:27-30: the root script dies in its
        # wanted_to_spawn handler, one frame-visible death per spawn volley.
        out["kill_self_on_spawn"] = _spawn_self_die(
            resolver, physics.flatten_scene(resolver, kind_scene, {}), where)
    return out


def scene_states(resolver, scene_res, table):
    """Ordered ``(hp_start, timer_start, attack_dict)`` for a boss/elite."""
    parsed = resolver.parse(scene_res)
    order = []
    for node in parsed.nodes:
        if node["parent"] == "States" and node["name"].startswith("State"):
            try:
                order.append((int(node["index"]), node["name"]))
            except (TypeError, ValueError):
                order.append((len(order), node["name"]))
    order.sort()
    if not order:
        # states may be inherited: fall back to flattened keys sorted numerically
        names = [k.split("/")[-1] for k in table
                 if re.match(r"States/State\d+$", k)]
        order = [(int(n[5:]), n) for n in names]
        order.sort()
    states = []
    for _idx, name in order:
        st = table.get("States/" + name, {})
        hp_start = get_float(st, "hp_start", 0.5)
        timer_start = get_float(st, "timer_start", 45.0)
        node = attack_node(table, "States/%s/AttackBehavior" % name)
        # boss_state.tscn:15-16 keeps shared exports when the shooting script is replaced.
        if behavior_code(node.get("script")) == BEH_CHARGE and "max_range" not in node:
            node = dict(node, max_range=str(_SHOOT_DEFAULTS["max_range"]))
        atk = extract_attack(resolver, node,
                             scene_res, "%s States/%s" % (scene_res, name))
        states.append({"hp_start": hp_start, "timer_start": timer_start,
                       "attack": atk, "path": "States/%s/AttackBehavior" % name})
    return states


# --------------------------------------------------------------------------
# Buffer boost (buffer.gd exports + BoostZone/BoostCollision radius) and
# spawner death-spawn (spawner.gd: 3 children of enemy_to_spawn within radius).
# --------------------------------------------------------------------------
# Defaults mirror the `export` initializers in enemies/buffer/buffer.gd.
BOOST_DEFAULTS = {
    "nb_entities_boosted_at_once": 1, "boost_cooldown": 4.0,
    "hp_boost": 150, "damage_boost": 25, "speed_boost": 50,
    "player_hp_boost": 20, "player_speed_boost": 20,
    "player_attack_speed_boost": 20, "structure_range_boost": 20,
    "structure_damage_boost": 20, "structure_attack_speed_boost": 20,
}


def parse_boost(resolver, table, scene):
    """``BtBoost`` row for a buffer-like scene, or ``None`` if it has no zone."""
    zone = table.get("BoostZone/BoostCollision")
    if zone is None:
        return None
    if "shape" not in zone:
        raise ExtractError("%s: BoostZone/BoostCollision has no shape" % scene)
    radius = physics.shape_circle(resolver, zone["shape"], scene + " BoostCollision")
    timer = table.get("BoostTimer", {})
    root = table.get(".", {})
    # map gd export names -> normalized table names
    mapping = [
        ("nb_at_once", "nb_entities_boosted_at_once", "int"),
        ("cooldown", "boost_cooldown", "float"),
        ("hp_pct", "hp_boost", "float"),
        ("dmg_pct", "damage_boost", "float"),
        ("speed_pct", "speed_boost", "float"),
        ("player_hp_pct", "player_hp_boost", "float"),
        ("player_speed_pct", "player_speed_boost", "float"),
        ("player_attack_speed_pct", "player_attack_speed_boost", "float"),
        ("structure_range_pct", "structure_range_boost", "float"),
        ("structure_damage_pct", "structure_damage_boost", "float"),
        ("structure_attack_speed_pct", "structure_attack_speed_boost", "float"),
    ]
    out = {"radius": radius}
    for name, prop, kind in mapping:
        default = BOOST_DEFAULTS[prop]
        out[name] = get_int(root, prop, default) if kind == "int" else get_float(root, prop, default)
    out["initial_cd"] = get_float(timer, "wait_time", 0.25)
    return out


# --------------------------------------------------------------------------
# Animated slash sweep (projectiles/slash/slash_projectile*.tscn anims/shoot).
# --------------------------------------------------------------------------
_VEC2_IN_RE = re.compile(r"Vector2\(\s*(-?[0-9.eE+-]+)\s*,\s*(-?[0-9.eE+-]+)\s*\)")


def _track_keys(track, where):
    """``(times, values)`` of one value track, from its raw ``keys`` text."""
    keys = track.get("keys", "")
    m = re.search(r'"times"\s*:\s*PoolRealArray\(([^)]*)\)', keys)
    if m is None:
        raise ExtractError("%s: value track without times" % where)
    times = [float(t) for t in m.group(1).replace(",", " ").split()]
    vm = re.search(r'"values"\s*:\s*\[(.*)\]', keys, re.S)
    if vm is None:
        raise ExtractError("%s: value track without values" % where)
    vecs = [(float(a), float(b)) for a, b in _VEC2_IN_RE.findall(vm.group(1))]
    if len(times) != len(vecs):
        raise ExtractError("%s: %d key times vs %d Vector2 values"
                           % (where, len(times), len(vecs)))
    return times, vecs


def _find_track(tracks, path, where):
    for _tid, track in sorted(tracks.items()):
        if (track.get("path") or "").strip() != 'NodePath("%s")' % path:
            continue
        if (track.get("type") or "").strip('"') != "value":
            continue
        return track
    raise ExtractError("%s: no value track for %s" % (where, path))


def parse_slash_sweep(resolver, scene_res, where):
    """The animated ``Hitbox/Collision`` sweep of a slash projectile scene.

    Returns ``{"keys": [(t, x, y)], "rest": (x, y), "node": (x, y),
    "extents": (x, y), "methods": [(t, name)], "length": float}``.

    The scene's AnimationPlayer autoplays ``shoot``; the ``.`` method track
    disables the hitbox at t=0, enables it at 0.48, disables it at 0.6 and calls
    ``stop`` at 0.63, while the ``Hitbox/Collision:position`` value track sweeps
    the shape linearly (interp 1 = LINEAR, update 0 = CONTINUOUS) between its
    keys.  The sibling ``Hitbox/Collision:shape:extents`` track is INERT in the
    pinned engine build -- measured by instancing this scene and sampling every
    physics frame: the RectangleShape2D extents stay at the scene value for the
    whole sweep -- so the sim must use the constant ``extents`` here."""
    found = _raw_anim_props(resolver, scene_res)
    if found is None:
        raise ExtractError("%s: %s has no anims/shoot" % (where, scene_res))
    props, src = found
    m = re.search(r"(?m)^length\s*=\s*([\d.]+)\s*$", props)
    length = float(m.group(1)) if m else 1.0
    tracks = _raw_track_props(props)
    times, pos = _track_keys(_find_track(tracks, "Hitbox/Collision:position",
                                         "%s (%s)" % (src, where)), where)
    ext_track = None
    try:
        ext_track = _find_track(tracks, "Hitbox/Collision:shape:extents",
                                "%s (%s)" % (src, where))
    except ExtractError:
        ext_track = None
    if ext_track is not None:
        # The scene DOES carry an extents track (the values animate in the text),
        # but the pinned engine never applies it to the CollisionShape2D's
        # resource property (measured).  Only the key grid is asserted here.
        e_times, _e_vals = _track_keys(ext_track, where)
        if e_times != times:
            raise ExtractError("%s: %s extents track keys are not on the position "
                               "track's grid" % (where, src))
    methods = []
    for _tid, track in sorted(tracks.items()):
        if (track.get("type") or "").strip('"') != "method":
            continue
        if (track.get("path") or "").strip() != 'NodePath(".")':
            continue
        km = re.search(r'"times"\s*:\s*PoolRealArray\(([^)]*)\)', track.get("keys", ""))
        names = re.findall(r'"method"\s*:\s*"([^"]+)"', track.get("keys", ""))
        if km is None or len(names) != len(km.group(1).replace(",", " ").split()):
            raise ExtractError("%s: %s method track times/methods disagree" % (where, src))
        for t, nm in zip((float(x) for x in km.group(1).replace(",", " ").split()), names):
            methods.append((t, nm))
    table = physics.flatten_scene(resolver, scene_res, {})
    coll = table.get("Hitbox/Collision")
    hit = table.get("Hitbox")
    if coll is None or hit is None or "shape" not in coll:
        raise ExtractError("%s: %s has no Hitbox/Collision shape" % (where, scene_res))
    rest = _VEC2_IN_RE.match((coll.get("position") or "").strip())
    node = _VEC2_IN_RE.match((hit.get("position") or "").strip())
    if rest is None or node is None:
        raise ExtractError("%s: %s Hitbox/Collision position missing" % (where, scene_res))
    _code, _stype, _radius, hx, hy = projectile_shape(resolver, scene_res, where)
    if hx <= 0.0 or hy <= 0.0:
        raise ExtractError("%s: %s collision is not a rectangle" % (where, scene_res))
    return {"keys": [(t, p[0], p[1]) for t, p in zip(times, pos)],
            "rest": (float(rest.group(1)), float(rest.group(2))),
            "node": (float(node.group(1)), float(node.group(2))),
            "extents": (hx, hy),
            "methods": methods, "length": length}


# --------------------------------------------------------------------------
# Pursuer self-boost (class_name Pursuer; v1.2 path
# entities/units/enemies/crash_zone/basic/pursuer/pursuer.gd).
# --------------------------------------------------------------------------
# The base Pursuer rule (boost_self + _on_hit_something reset) applies only to a
# scene whose ROOT script IS the Pursuer class script (pursuer, viperfish and
# velociraptor in v1.2), while subclasses such as anglerfish.gd `extends
# Pursuer` override boost_self/_physics_process with their own state machine
# and are not this rule.  The script is matched by its class_name because v1.2
# moved the enemy scripts into per-zone directories.
_PURSUER_CLASS_RE = re.compile(r"^class_name\s+Pursuer\s*$", re.M)
# A root script deriving from Pursuer (jungle baby_trex.gd) keeps the self-boost.
_EXTENDS_PURSUER_RE = re.compile(r"^extends\s+Pursuer\s*$", re.M)
_SPEED_CAP_RE = re.compile(
    r"export\s*\([^)]*\)\s*var\s+max_player_speed_multiplier\s*(?::[^=]*)?=\s*([0-9.]+)")

# (BtSelfBoost field, exported property, c type) -- pursuer.gd:5-12.
SELF_BOOST_EXPORTS = (
    ("cooldown", "boost_cooldown", "float"),
    ("max_boosts", "max_boosts", "int"),
    ("speed", "speed_on_boost", "float"),
    ("dmg_pct", "damage_on_boost", "int"),
    ("reset_on_hit", "reset_nb_times_boosted_on_hit", "bool"),
    ("size", "size_on_boost", "float"),
    ("change_after", "change_movement_behavior_after_x_boosts", "int"),
    ("bonus_on_change", "bonus_speed_on_change_movement_behavior", "float"),
)


# --------------------------------------------------------------------------
# Scene-level fresh-spawn draws outside the generated op list
# (brotato_core.h bt_enemy_init_scene_extra).
# --------------------------------------------------------------------------
# BT_KIND_INIT_REPEAT: every root `script` override above enemy.tscn re-runs the
# Enemy member initializer (`_idle_playback_speed = rand_range(1, 3)`), so a
# scripted kind repeats it once per override level.
# BT_KIND_SCENE_READY: plain children whose `_ready` draws while the instanced
# tree enters the scene, in Godot's bottom-up `_ready` order.
_ENEMY_BASE_SCENE = "res://entities/units/enemies/enemy.tscn"
SCENE_READY_RANGE = 0     # one global rand_range(a, b)
SCENE_READY_PICK = 1      # one Utils.get_rand_element over an a-element array
_CLASS_NAME_RE = re.compile(r"^class_name\s+([A-Za-z_][A-Za-z0-9_]*)", re.M)
_EXPORT_INT_RE = r"^export[^\n]*var\s+%s\s*(?::[^=\n]*)?=\s*(-?\d+)"


def kind_init_repeat(resolver, scene):
    count = 0
    res = scene
    while res != _ENEMY_BASE_SCENE:
        parsed = resolver.parse(res)
        roots = [n for n in parsed.nodes if n["parent"] is None]
        if len(roots) != 1:
            raise ExtractError("%s: expected exactly one root node" % res)
        if "script" in roots[0]["props"]:
            count += 1
        if roots[0]["instance"] is None:
            raise ExtractError("%s: root instance chain of %s never reaches %s"
                               % (res, scene, _ENEMY_BASE_SCENE))
        res = parsed.ext_path(roots[0]["instance"])
    return count


def _script_text(resolver, script_ref):
    return open(resolver.find(script_ref), "r", encoding="utf-8", errors="replace").read()


def _export_int_default(text, name, where):
    match = re.search(_EXPORT_INT_RE % name, text, re.M)
    if match is None:
        raise ExtractError("%s: no integer export default for %s" % (where, name))
    return int(match.group(1))


def kind_scene_ready(resolver, scene, table):
    ops = []
    pivots = 0
    for path in _postorder(scene_child_order(resolver, scene)):
        node = table.get(path) or {}
        script = node.get("script")
        if not isinstance(script, tuple) or script[0] != "ext":
            continue
        text = _script_text(resolver, script[1])
        match = _CLASS_NAME_RE.search(text)
        cls = match.group(1) if match else ""
        if cls == "EnemyProjectileRotating":
            # enemy_projectile.gd _ready -> shoot -> enemy_projectile_rotating.gd
            # shoot: rand_range(min_target_distance, max_target_distance).
            lo = get_int(node, "min_target_distance",
                         _export_int_default(text, "min_target_distance", script[1]))
            hi = get_int(node, "max_target_distance",
                         _export_int_default(text, "max_target_distance", script[1]))
            ops.append({"op": SCENE_READY_RANGE, "a": float(lo), "b": float(hi), "path": path,
                        "pivot": -1})
        elif cls in ("Pivot", "TyranosaurusPivots"):
            # pivot.gd / tyranosaurus_pivots.gd _ready: get_rand_element([-1, 1]).
            ops.append({"op": SCENE_READY_PICK, "a": 2.0, "b": 0.0, "path": path,
                        "pivot": pivots if cls == "Pivot" else -1})
            if cls == "Pivot":
                pivots += 1
    # giant.gd:8-11 / jellyfish.gd:12-17: the root's own _ready (after its
    # children) draws one direction and gives it to every pivot.
    script = table.get(".", {}).get("script")
    if isinstance(script, tuple) and script[0] == "ext":
        text = _script_text(resolver, script[1])
        if _ROOT_PIVOT_PICK in text:
            if text.count(".direction = specific_direction") != pivots:
                raise ExtractError("%s: specific_direction does not cover the %d pivots" % (scene, pivots))
            ops.append({"op": SCENE_READY_PICK, "a": 2.0, "b": 0.0, "path": ".", "pivot": PIVOT_ALL})
    return ops


_ROOT_PIVOT_PICK = "\tvar specific_direction = Utils.get_rand_element([ - 1, 1])\n"
PIVOT_ALL = 255
_PIVOT_SCRIPT = "res://entities/units/enemies/corrupted_tree/pivot.gd"
_ROTATING_SCRIPT = "res://projectiles/bullet_enemy/enemy_projectile_rotating.gd"


def kind_orbit(resolver, scene, table):
    """pivot.gd Pivots (root children) and their EnemyProjectileRotating
    children, in the post-order kind_scene_ready numbers the pivots in."""
    return orbit_pivots(resolver, scene, table, nested=False)[0]


_LATE_PIVOTS_LINE = "\t\tpivots = pivots_scene.instance()\n"


def kind_late_orbit(resolver, scene, table):
    """The pivots scene a root script instances in on_state_changed(n)
    (brachiosaurus.gd:107-112, eel.gd:50-55, tyranosaurus.gd:90-94):
    ``(n, pivots, ops)`` with the instancing draws in _ready order, or None."""
    ref = table.get(".", {}).get("pivots_scene")
    if ref is None:
        return None
    script = table["."]["script"]
    lines = _script_text(resolver, script[1]).split("\n")
    state, branch = None, None
    for line in lines:
        m = _STATE_BRANCH_RE.match(line.rstrip())
        if m:
            branch = int(m.group(1))
        elif line + "\n" == _LATE_PIVOTS_LINE and branch is not None:
            state = branch
    if state is None or not isinstance(ref, tuple):
        raise ExtractError("%s: pivots_scene without its instancing branch" % scene)
    path = ref[1]
    ptable = physics.flatten_scene(resolver, path, {})
    pivots, ops = orbit_pivots(resolver, path, ptable, nested=True)
    text = _script_text(resolver, ptable["."]["script"][1])
    if _ROOT_PIVOT_PICK not in text or "p.direction = specific_direction" not in text:
        raise ExtractError("%s: %s does not share one direction" % (scene, path))
    ops.append({"op": SCENE_READY_PICK, "a": 2.0, "b": 0.0, "path": ".", "pivot": PIVOT_ALL})
    return {"state": state, "pivots": pivots, "ops": ops}


def orbit_pivots(resolver, scene, table, nested):
    """``(pivots, ops)``: every pivot.gd Pivot with its bullets, and the
    bullet/pivot _ready draws in post-order (bullet ranges, then its pivot's
    pick).  Ancestors above a nested pivot must sit at the origin."""
    children = scene_child_order(resolver, scene)
    pivots, ops = [], []
    for path in _postorder(children):
        node = table.get(path) or {}
        script = node.get("script")
        if not isinstance(script, tuple) or script[1] != _PIVOT_SCRIPT:
            continue
        if "/" in path:
            if not nested:
                raise ExtractError("%s: Pivot %s is not a root child" % (scene, path))
            parts = path.split("/")
            for k in range(1, len(parts)):
                anc = "/".join(parts[:k])
                if physics.parse_vec2((table.get(anc) or {}).get("position"), scene) != (0.0, 0.0):
                    raise ExtractError("%s: %s is offset" % (scene, anc))
        x, y = physics.parse_vec2(node.get("position"), scene)
        piv = {"path": path, "x": x, "y": y,
               "speed": get_float(node, "rotation_speed", 3.141592653589793),
               "start": get_float(node, "start_rotation", 0.0), "bullets": []}
        ptext = _script_text(resolver, _ROTATING_SCRIPT)
        for child in children.get(path, []):
            cnode = table.get(child) or {}
            cscript = cnode.get("script")
            if not isinstance(cscript, tuple) or cscript[1] != _ROTATING_SCRIPT:
                raise ExtractError("%s: %s is not an EnemyProjectileRotating" % (scene, child))
            lo = get_int(cnode, "min_target_distance", _export_int_default(ptext, "min_target_distance", child))
            hi = get_int(cnode, "max_target_distance", _export_int_default(ptext, "max_target_distance", child))
            if lo != hi:
                raise ExtractError("%s: %s draws its target distance" % (scene, child))
            if cnode.get("destroy_on_hit", "false") != "false" or \
                    cnode.get("destroy_on_leaving_screen", "true") != "false":
                raise ExtractError("%s: %s leaves on hit or off screen" % (scene, child))
            cx, cy = physics.parse_vec2(cnode.get("position"), child)
            if (cx, cy) != (0.0, 0.0):
                raise ExtractError("%s: %s starts off the pivot" % (scene, child))
            parsed = resolver.parse(scene)
            leaf = child.split("/")[-1]
            decl = [n for n in parsed.nodes if n["name"] == leaf and n["parent"] == path and n["instance"]]
            if len(decl) != 1:
                raise ExtractError("%s: %s is not an instanced projectile" % (scene, child))
            proj = parsed.ext_path(decl[0]["instance"])
            code, stype, radius, _hx, _hy = projectile_shape(resolver, proj, child)
            if stype != "CircleShape2D":
                raise ExtractError("%s: %s is not a circle" % (scene, child))
            piv["bullets"].append({
                "dist": float(lo), "speed": float(get_int(cnode, "speed", 100)),
                "damage": get_float(cnode, "damage", 1.0),
                "inc": get_float(cnode, "damage_increase_each_wave", 1.0), "radius": radius})
            ops.append({"op": SCENE_READY_RANGE, "a": float(lo), "b": float(hi), "path": child, "pivot": -1})
        ops.append({"op": SCENE_READY_PICK, "a": 2.0, "b": 0.0, "path": path, "pivot": len(pivots)})
        pivots.append(piv)
    return pivots, ops


_LAND_SHOOT_RE = re.compile(r"^onready\s+var\s+landShoot\s*=\s*\$(\w+)\s*$", re.M)
_DEATH_SHOOT_RE = re.compile(
    r"^onready\s+var\s+_death_shoot_projectiles_behavior\s*=\s*\$(\w+)\s*$", re.M)
_DEATH_SHOOT_NPROJ_RE = re.compile(
    r"_death_shoot_projectiles_behavior\.number_projectiles\s*=\s*(\d+)")
# Root scripts whose die() fires the death behaviour once, gated on
# shoot_projs_on_death (dimetrodon.gd:39-55, pufferfish.gd:33-42).
_DEATH_SHOOT_GATE_RE = re.compile(r"^\s*if\s+(\w+_on_death)\s*:\s*$")
_DEATH_SHOOT_CONST_RE = re.compile(r"^\s*const\s+(\w+)\s*=\s*([0-9.]+)\s*$", re.M)
_DEATH_SHOOT_TIMER_RE = re.compile(r"create_timer\(\s*(\w+)\s*\)")


_LOCKSHOT_VAR_RE = re.compile(
    r"^onready\s+var\s+(_charging_shoot_projectiles_behavior(?:_2)?)\s*=\s*\$(\w+)\s*$", re.M)
_LOCKSHOT_EXTRA_VAR_RE = re.compile(
    r"^onready\s+var\s+(_shoot_on_charge_last_phase_behavior)\s*=\s*\$(\w+)\s*$", re.M)
_LOCKSHOT_CHANGE_VAR_RE = re.compile(
    r"^onready\s+var\s+(_shoot_on_change_phase_behavior)\s*=\s*\$(\w+)\s*$", re.M)
_LOCKSHOT_EXTRA_INIT_RE = re.compile(
    r"^var\s+shoot_on_charge_last_phase_behavior_cd\s*=\s*([0-9.]+)\s*$", re.M)
_LOCKSHOT_CHANGE_INIT_RE = re.compile(
    r"^var\s+shoot_on_change_phase_behavior_cd\s*=\s*([0-9.]+)\s*$", re.M)
_LOCKSHOT_CONST_RE = re.compile(r"^var\s+CHARGING_PROJECTILES_COOLDOWN\s*=\s*([0-9.]+)\s*$", re.M)
_LOCKSHOT_DECAY = ("current_projectiles_cooldown = max(0.0, current_projectiles_cooldown"
                   " - 60 * delta * get_time_factor())")
_LOCKSHOT_PERIODIC_RE = re.compile(
    r"\tif _move_locked and current_projectiles_cooldown <= 0\.0 and not dead:\n"
    r"\t\tcurrent_projectiles_cooldown = ([\w.]+)\n"
    r"\t\t(\w+)\.shoot\(\)\n")
_LOCKSHOT_LAST_PHASE_RE = re.compile(
    r"\tif \(_move_locked or is_in_last_phase\) and current_projectiles_cooldown <= 0\.0 and not dead:\n"
    r"\t\tcurrent_projectiles_cooldown = ([\w.]+)\n"
    r"\t\t(\w+)\.shoot\(\)\n")
_LOCKSHOT_ONCE_RE = re.compile(
    r"\tif _move_locked and not shot and not dead:\n"
    r"\t\tshot = true\n"
    r"\t\t(\w+)\.shoot\(\)\n"
    r"\telif not _move_locked:\n"
    r"\t\tshot = false\n")
_LOCKSHOT_SWITCH_RE = re.compile(
    r"\t(?:if|elif) new_state == (\d+):\n"
    r"(?:\t.*\n)*?"
    r"\t\tcurrent_charging_projectile_behavior = _charging_shoot_projectiles_behavior_2\n")
_LOCKSHOT_CURRENT_INIT = "current_charging_projectile_behavior = _charging_shoot_projectiles_behavior\n"
_LOCKSHOT_PHASE_RE = re.compile(
    r"\t(?:if|elif) new_state == (\d+):\n"
    r"(?:\t.*\n)*?"
    r"\t\tis_in_last_phase = true\n"
    r"(?:\t.*\n)*?"
    r"\t\tcurrent_projectiles_cooldown = ([\w.]+)\n")
LOCKSHOT_PERIODIC = 1
LOCKSHOT_ONCE = 2


def extract_lockshot(resolver, table, scene, attacks):
    """The secondary volley a root script fires while ``_move_locked``
    (crab.gd/lamprey.gd/mantis.gd/quetzalcoatlus.gd and the two-behaviour
    croc.gd/rhino.gd/spinosaurus.gd/impaled_worm.gd: every ``cooldown`` frames;
    narwhal.gd: once per lock).  ``attacks`` are the kind's root and state
    attack rows: the core reads the lock as a running charge, so none of them
    may lock movement another way."""
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return None
    if script[1].endswith(_BRACHIO_SCRIPT):
        return None   # its charging spawner is extract_brachio's
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    nodes = dict(_LOCKSHOT_VAR_RE.findall(text))
    if "_charging_shoot_projectiles_behavior" not in nodes or "_move_locked" not in text:
        return None   # walrus.gd / cool_walrus.gd register the node and never fire it
    extra = _LOCKSHOT_EXTRA_VAR_RE.search(text)
    once = _LOCKSHOT_ONCE_RE.search(text)
    periodic = _LOCKSHOT_PERIODIC_RE.search(text) or _LOCKSHOT_LAST_PHASE_RE.search(text)
    n_reads = text.count("_move_locked")
    if once and n_reads == 2:
        mode, cd_expr, shooter = LOCKSHOT_ONCE, None, once.group(1)
    elif periodic and _LOCKSHOT_DECAY in text:
        mode, cd_expr, shooter = LOCKSHOT_PERIODIC, periodic.group(1), periodic.group(2)
    else:
        record_gap("lockshot", script[1], scene)
        return None
    phase = None
    branch_matches = list(re.finditer(r"^\t(?:if|elif) new_state == (\d+):$", text, re.M))
    for branch_match in branch_matches:
        next_start = next((m.start() for m in branch_matches
                           if m.start() > branch_match.start()), len(text))
        segment = text[branch_match.end():next_start]
        marker = re.search(r"\t\tis_in_last_phase = true", segment)
        cooldown = re.search(r"\t\tcurrent_projectiles_cooldown = ([\w.]+)", segment)
        if marker and cooldown:
            phase = (int(branch_match.group(1)), cooldown.group(1))
            break
    switch = -1
    names = ["_charging_shoot_projectiles_behavior"]
    if shooter == "current_charging_projectile_behavior":
        m = _LOCKSHOT_SWITCH_RE.search(text)
        if not m or _LOCKSHOT_CURRENT_INIT not in text or "_charging_shoot_projectiles_behavior_2" not in nodes:
            raise ExtractError("%s: current_charging_projectile_behavior without its switch" % scene)
        switch = int(m.group(1))
        names.append("_charging_shoot_projectiles_behavior_2")
    elif shooter != "_charging_shoot_projectiles_behavior":
        raise ExtractError("%s: lock volley fired by %s" % (scene, shooter))
    for a in attacks:
        if a and (a["beh"] == BEH_JUMP or (a["beh"] == BEH_SHOOT and a["move_locked"])):
            raise ExtractError("%s: lock volley on a kind that locks without charging" % scene)
    rows, cds = [], []
    for k, name in enumerate(names):
        node = table.get(nodes[name], {})
        row = extract_attack(resolver, node, scene, "%s %s" % (scene, nodes[name]))
        if row is None or row["beh"] != BEH_SHOOT:
            raise ExtractError("%s: %s is not a ShootingAttackBehavior" % (scene, nodes[name]))
        rows.append(row)
        if cd_expr is None:
            cds.append(0.0)
        elif cd_expr == "CHARGING_PROJECTILES_COOLDOWN":
            m = _LOCKSHOT_CONST_RE.search(text)
            if not m:
                raise ExtractError("%s: CHARGING_PROJECTILES_COOLDOWN undefined" % scene)
            cds.append(float(m.group(1)))
        elif cd_expr in ("current_charging_projectile_behavior.cooldown",
                         "%s.cooldown" % name):
            cds.append(float(node.get("cooldown", _SHOOT_DEFAULTS["cooldown"])))
        elif cd_expr == "_charging_shoot_projectiles_behavior.cooldown":
            first = table.get(nodes["_charging_shoot_projectiles_behavior"], {})
            cds.append(float(first.get("cooldown", _SHOOT_DEFAULTS["cooldown"])))
        else:
            raise ExtractError("%s: lock volley cooldown %s" % (scene, cd_expr))
    phase_state = phase[0] if phase else -1
    phase_cd = float(phase[1]) if phase else 0.0
    extra_row = None
    extra_cd = 0.0
    extra_initial = 0.0
    if extra and ("%s.shoot()" % extra.group(1)) in text:
        extra_node = table.get(extra.group(2), {})
        extra_row = extract_attack(resolver, extra_node, scene,
                                   "%s %s" % (scene, extra.group(2)))
        if extra_row is None or extra_row["beh"] != BEH_SHOOT:
            raise ExtractError("%s: %s is not a ShootingAttackBehavior" % (scene, extra.group(2)))
        extra_cd = float(extra_node.get("cooldown", _SHOOT_DEFAULTS["cooldown"]))
        initial = _LOCKSHOT_EXTRA_INIT_RE.search(text)
        if not initial:
            raise ExtractError("%s: second lockshot timer has no initial value" % scene)
        extra_initial = float(initial.group(1))
    change = _LOCKSHOT_CHANGE_VAR_RE.search(text)
    change_row = None
    change_initial = 0.0
    if change and ("%s.shoot()" % change.group(1)) in text:
        change_node = table.get(change.group(2), {})
        change_row = extract_attack(resolver, change_node, scene,
                                    "%s %s" % (scene, change.group(2)))
        if change_row is None or change_row["beh"] != BEH_SHOOT:
            raise ExtractError("%s: change phase behavior is not a ShootingAttackBehavior" % scene)
        initial = _LOCKSHOT_CHANGE_INIT_RE.search(text)
        if not initial:
            raise ExtractError("%s: change phase timer has no initial value" % scene)
        change_initial = float(initial.group(1))
    return {"mode": mode, "switch": switch, "rows": rows, "cds": cds,
            "phase_state": phase_state, "phase_cd": phase_cd,
            "extra_row": extra_row, "extra_cd": extra_cd,
            "extra_initial": extra_initial, "change_row": change_row,
            "change_initial": change_initial}


def death_shoot_node(resolver, table):
    """``(path, script_text)`` of the node a root script binds to
    ``_death_shoot_projectiles_behavior``, or ``(None, None)``."""
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return None, None
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    m = _DEATH_SHOOT_RE.search(text)
    if not m:
        return None, None
    return m.group(1), text


def death_shoot_specs(resolver, table, scene):
    """Extract all death-shot rounds and their source gates/timing."""
    dpath, text = death_shoot_node(resolver, table)
    if dpath is None:
        return None
    death = extract_attack(resolver, attack_node(table, dpath), scene,
                           "%s %s" % (scene, dpath))
    if death is None or death["beh"] != BEH_SHOOT:
        raise ExtractError("%s: %s is not a ShootingAttackBehavior" % (scene, dpath))

    lines = text.splitlines()
    gates = []
    for line_no, line in enumerate(lines):
        match = _DEATH_SHOOT_GATE_RE.match(line)
        if match:
            gates.append((line_no, match.group(1)))
    assignments = []
    for match in _DEATH_SHOOT_NPROJ_RE.finditer(text):
        line_no = text.count("\n", 0, match.start())
        gate = None
        for prior_line, prior_gate in reversed(gates):
            if prior_line < line_no:
                gate = prior_gate
                break
        assignments.append((match.start(), int(match.group(1)), gate))

    timer = _DEATH_SHOOT_TIMER_RE.search(text)
    delay_frames = 0
    boundary = len(text)
    if timer:
        constants = {name: float(value) for name, value in
                     _DEATH_SHOOT_CONST_RE.findall(text)}
        if timer.group(1) not in constants:
            raise ExtractError("%s: death-shot timer constant is undefined" % scene)
        delay_frames = int(round(constants[timer.group(1)] * 60.0))
        boundary = timer.start()

    immediate = [item for item in assignments if item[0] < boundary]
    delayed = [item for item in assignments if item[0] >= boundary]
    if not immediate and not delayed:
        immediate = [(0, death["nproj"], None)]
    if not immediate:
        raise ExtractError("%s: delayed death shot has no initial volley" % scene)

    def row(nproj):
        result = dict(death)
        result["nproj"] = nproj
        return result

    first = row(immediate[0][1])
    cross = None
    if len(immediate) > 1 and immediate[1][2] != immediate[0][2]:
        cross = row(immediate[1][1])
    elif len(immediate) > 1:
        raise ExtractError("%s: several death shots share gate %r" %
                           (scene, immediate[0][2]))
    delayed_row = row(delayed[0][1]) if delayed else None
    return {"first": first, "cross": cross, "delayed": delayed_row,
            "delay_frames": delay_frames}


def land_shoot_path(resolver, table):
    """The node a root script binds to ``landShoot`` (dimetrodon.gd:7,
    carnotaurus.gd:5): JumpAttackBehavior._land calls its shoot() directly."""
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return None
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    m = _LAND_SHOOT_RE.search(text)
    return m.group(1) if m else None


_STATE_BRANCH_RE = re.compile(
    r"^\t(?:if|elif) new_state == (\d+)(?: and pivot != null and is_instance_valid\(pivot\))?:$")
_STATE_ORBIT_RE = re.compile(r"^\t\tpivot\.rotation_speed \*= ([0-9.]+)$")
_STATE_SPEED_RE = re.compile(r"^\t\treset_speed_stat\(\s*(-?\s*\d+)\)$")
# on_state_changed statements the core models elsewhere: the Boss base call
# and the lock-volley switch (extract_lockshot).
_STATE_KNOWN = (
    "\t.on_state_changed(new_state)",
    "\t\tcurrent_charging_projectile_behavior = _charging_shoot_projectiles_behavior_2",
)
STATE_SPEED_KEEP = -32768

_STATE_VALUE_RE = re.compile(
    r"^\t\t(current_projectiles_cooldown|shoot_on_change_phase_behavior_cd|"
    r"_current_attack_behavior\._current_cd)\s*=\s*([0-9.]+)$")
_STATE_PIVOTS = "\t\tpivots = pivots_scene.instance()"
_STATE_ADD_PIVOTS = "\t\tadd_child(pivots)"
_STATE_PIVOT_LOOP = "\t\tfor child in pivots.get_bullets():"
_STATE_REGISTER_PIVOT = "\t\t\tregister_additional_projectile(child)"


def parse_state_changed(resolver, table, scene):
    """Extract every statement in a root script's on_state_changed body."""
    out = {"speed": [STATE_SPEED_KEEP] * 8,
           "lock_cd": [None] * 8,
           "change_cd": [None] * 8,
           "attack_cd": [None] * 8}
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return out
    if script[1].endswith(("/enemy.gd", "/boss.gd")):
        return out
    lines = _script_text(resolver, script[1]).split("\n")
    start = next((i for i, l in enumerate(lines) if l.startswith("func on_state_changed(")), None)
    if start is None:
        return out
    end = next((i for i in range(start + 1, len(lines)) if lines[i].startswith("func ")), len(lines))
    branch = None
    pivot_step = 0
    unknown = False
    for line in (l.rstrip() for l in lines[start + 1:end] if l.strip()):
        m = _STATE_BRANCH_RE.match(line)
        if m:
            branch = int(m.group(1))
            pivot_step = 0
            continue
        m = _STATE_SPEED_RE.match(line)
        if m and branch is not None:
            out["speed"][branch] = int(m.group(1).replace(" ", ""))
            continue
        m = _STATE_VALUE_RE.match(line)
        if m and branch is not None:
            value = float(m.group(2))
            if m.group(1) == "current_projectiles_cooldown":
                out["lock_cd"][branch] = value
            elif m.group(1) == "shoot_on_change_phase_behavior_cd":
                out["change_cd"][branch] = value
            else:
                out["attack_cd"][branch] = value
            continue
        if line in _STATE_KNOWN or line == "\t\tis_in_last_phase = true" or _STATE_ORBIT_RE.match(line):
            continue
        if line == _STATE_PIVOTS and branch is not None:
            pivot_step = 1
            continue
        if line == _STATE_ADD_PIVOTS and pivot_step == 1:
            pivot_step = 2
            continue
        if line == _STATE_PIVOT_LOOP and pivot_step == 2:
            pivot_step = 3
            continue
        if line == _STATE_REGISTER_PIVOT and pivot_step == 3:
            pivot_step = 4
            continue
        unknown = True
    if pivot_step not in (0, 4):
        unknown = True
    if unknown and (parse_finish_shot(resolver, table, scene) is not None or
                    extract_trex(resolver, table, scene) is not None or
                    script[1].endswith(_BRACHIO_SCRIPT)):
        unknown = False
    if unknown:
        record_gap("on_state_changed", script[1], scene)
    return out


def parse_state_speed(resolver, table, scene):
    return parse_state_changed(resolver, table, scene)["speed"]

def parse_speed_events(resolver, table, scene):
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return None
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    if "func on_entered_long_cooldown" not in text or "func on_shot" not in text:
        return None
    entered = re.search(r"func on_entered_long_cooldown\(\).*?\n\s*reset_speed_stat\(\s*(-?\s*\d+)\s*\)", text, re.S)
    shot = re.search(r"func on_shot\(\).*?\n\s*if is_on_long_cooldown:.*?\n\s*if _current_state\s*==\s*-\s*1:\n\s*reset_speed_stat\(\s*(-?\s*\d+)\s*\).*?\n\s*else:\n\s*reset_speed_stat\(\s*(-?\s*\d+)\s*\)", text, re.S)
    if not entered or not shot:
        return None
    return {"long": int(entered.group(1).replace(" ", "")),
            "idle": int(shot.group(1).replace(" ", "")),
            "state": int(shot.group(2).replace(" ", ""))}


def parse_orbit_state_mul(resolver, table, scene):
    """predator.gd:10-13: on_state_changed(n) multiplies $Pivot.rotation_speed."""
    out = [1.0] * 8
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext" or script[1].endswith(("/enemy.gd", "/boss.gd")):
        return out
    lines = _script_text(resolver, script[1]).split("\n")
    branch = None
    for line in lines:
        m = _STATE_BRANCH_RE.match(line.rstrip())
        if m:
            branch = int(m.group(1))
            continue
        m = _STATE_ORBIT_RE.match(line.rstrip())
        if m and branch is not None:
            out[branch] *= float(m.group(1))
    return out


def parse_script_shot(resolver, table, scene, member, trigger):
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return None
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    if member + ".shoot()" not in text:
        return None
    m = re.search(r"onready\s+var\s+" + member + r"\s*=\s*\$(\w+)", text)
    if not m or trigger not in text:
        raise ExtractError("%s: unexpected trigger or missing node for %s" % (scene, member))
    row = extract_attack(resolver, table.get(m.group(1), {}), scene, "%s %s" % (scene, m.group(1)))
    if row is None or row["beh"] != BEH_SHOOT:
        raise ExtractError("%s: %s is not ShootingAttackBehavior" % (scene, member))
    return row


def parse_finish_shot(resolver, table, scene):
    return parse_script_shot(resolver, table, scene, "second_phase_shooting_behavior", "finished_shooting")


STATE_TIMER_BOSS = 0
STATE_TIMER_LANDING = 1
STATE_TIMER_BRACHIO = 2
_CARNO_TIMEOUT = ("func _on_CheckStateTimer_timeout() -> void :\n\n"
                  "\t_should_start_nextState = true\n\treturn\n")
_CARNO_SWITCH = (
    "\tif not _current_attack_behavior is JumpAttackBehavior:\n\t\treturn\n"
    "\tif _should_start_nextState and _current_attack_behavior._has_landed and "
    "_current_attack_behavior._is_jumping == false:\n")
_CARNO_ENTER = (
    "\t\t_current_state = 0\n"
    "\t\t_current_movement_behavior = _states[_current_state][2]\n"
    "\t\t_current_attack_behavior = _states[_current_state][3]\n"
    "\t\ton_state_changed(_current_state)\n"
    "\t\t_should_start_nextState = false\n")


def parse_state_timer(resolver, table, scene, root_attack, n_states):
    """``(wait_time, mode)`` of the CheckStateTimer.  STATE_TIMER_BOSS is
    boss.gd:113-127 (elapsed_time += 1 per timeout, then the hp/timer test);
    STATE_TIMER_LANDING is carnotaurus.gd:10-30 (the timeout only raises
    _should_start_nextState, and State1 starts on the next frame the root
    JumpAttack has landed and is not jumping); STATE_TIMER_BRACHIO is
    brachiosaurus.gd:86-89 (on_state_changed(current_state), then
    current_state += 1, without the BossStates)."""
    if n_states == 0:
        return None
    node = table.get("CheckStateTimer", {})
    wait = float(node.get("wait_time", 1.0))
    script = table.get(".", {}).get("script")
    text = ""
    if isinstance(script, tuple) and script[0] == "ext" and not script[1].endswith("/boss.gd"):
        text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    if "func _on_CheckStateTimer_timeout(" not in text:
        return wait, STATE_TIMER_BOSS
    if _CARNO_TIMEOUT in text and _CARNO_SWITCH in text and _CARNO_ENTER in text:
        if not root_attack or root_attack["beh"] != BEH_JUMP:
            raise ExtractError("%s: landing state switch without a root JumpAttack" % scene)
        return wait, STATE_TIMER_LANDING
    if script[1].endswith(_BRACHIO_SCRIPT):
        return wait, STATE_TIMER_BRACHIO   # extract_brachio checks the handler
    record_gap("state_timer", script[1], scene)
    return wait, STATE_TIMER_BOSS


_TREX_LINES = (
    "\tvar distance = abs(target_pos.x - global_position.x) + abs(target_pos.y - global_position.y)\n",
    "\tif shoot_on_change_phase_behavior_cd <= 5.0 and charge_lock == false and not dead:\n"
    "\t\t_current_attack_behavior = _shoot_on_change_phase_behavior\n"
    "\t\t_shoot_on_change_phase_behavior.shoot()\n",
    "\t\tcharge_lock = true\n\t\t_move_locked = false\n\t\treturn\n",
    "\tif shoot_on_change_phase_behavior_cd <= 0.0 and not dead and distance < "
    "_shoot_on_change_phase_behavior2.max_range:\n"
    "\t\t_shoot_on_change_phase_behavior2.shoot()\n"
    "\t\tshoot_on_change_phase_behavior_cd = 30.0\n"
    "\t\tcharge_lock = false\n\t\t_move_locked = false\n\t\tcount_crocs += 1\n"
    "\t\tif count_crocs > max_crocs_pattern:\n\t\t\tcount_crocs = 0\n"
    "\t\t\tshoot_on_change_phase_behavior_cd = 250\n"
    "\t\t\t_current_attack_behavior = _laser_attack_behavior\n"
    "\t\t\t_current_attack_behavior.reset()\n\t\t\treturn\n",
    "\tif (shoot_on_charge_last_phase_behavior_cd <= 0.0 or current_stats.health <= "
    "(max_stats.health * 0.5)) and not dead and _move_locked:\n"
    "\t\tcharge_lock = true\n"
    "\t\t_current_attack_behavior = _shoot_on_charge_last_phase_behavior\n\t\treturn\n",
    "\tif new_state == 0:\n\t\treset_speed_stat(50)\n\t\tshoot_on_change_phase_behavior_cd = 30.0\n",
)
_TREX_NODES = ("ShootOnChangePhaseBehavior", "ShootOnChangePhaseBehavior2",
               "ShootOnChargeLastPhaseBehavior")


def extract_trex(resolver, table, scene):
    """tyranosaurus.gd:39-80: the script's three extra shooting behaviours and
    its counters.  Every control-flow line the core mirrors is checked
    verbatim; the counters' initial values come from the member declarations."""
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or not script[1].endswith("/tyranosaurus.gd"):
        return None
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    for line in _TREX_LINES:
        if line not in text:
            raise ExtractError("%s: tyranosaurus.gd drifted at %r" % (scene, line[:60]))
    consts = {}
    for name in ("shoot_on_change_phase_behavior_cd", "shoot_on_charge_last_phase_behavior_cd",
                 "max_crocs_pattern"):
        m = re.search(r"^var %s = (\d+)$" % name, text, re.M)
        if not m:
            raise ExtractError("%s: tyranosaurus.gd %s" % (scene, name))
        consts[name] = int(m.group(1))
    rows = []
    for name in _TREX_NODES:
        node = table.get(name, {})
        row = extract_attack(resolver, node, scene, "%s %s" % (scene, name))
        if row is None or row["beh"] != BEH_SHOOT:
            raise ExtractError("%s: %s is not a ShootingAttackBehavior" % (scene, name))
        # _ready's get_cd() is a rand_range(cd, cd) the init ops discard
        if int(node.get("max_cd_randomization", 10)) != 0:
            raise ExtractError("%s: %s draws a random _ready cooldown" % (scene, name))
        rows.append(row)
    return {"rows": rows, "change_cd0": consts["shoot_on_change_phase_behavior_cd"],
            "last_cd0": consts["shoot_on_charge_last_phase_behavior_cd"],
            "max_count": consts["max_crocs_pattern"]}


_BRACHIO_SCRIPT = "/brachiosaurus.gd"
_FOOT_SCRIPT = "/brachiosaurus_foot.gd"
_STAY_EDGES_SCRIPT = "res://entities/units/movement_behaviors/stay_edges_of_map_movement_behavior.gd"


def _func_lines(text, name, where):
    """The non-blank, right-stripped lines of ``func name(``'s body."""
    lines = text.split("\n")
    start = next((i for i, l in enumerate(lines) if l.startswith("func %s(" % name)), None)
    if start is None:
        raise ExtractError("%s: no func %s" % (where, name))
    end = next((i for i in range(start + 1, len(lines)) if lines[i].startswith("func ")), len(lines))
    return [l.rstrip() for l in lines[start + 1:end] if l.strip()]


def _require_lines(text, name, want, where):
    """``want`` must appear, in order, among the body lines of ``name``: the
    statements the core mirrors, checked verbatim so a drifted script fails."""
    got = _func_lines(text, name, where)
    k = 0
    for line in got:
        if k < len(want) and line == want[k]:
            k += 1
    if k != len(want):
        raise ExtractError("%s: %s() drifted at %r" % (where, name, want[k]))


# brachiosaurus.gd:44-117 (the statements brotato_core.h bt_brachio_* mirror;
# the three cooldowns besides laser_cd are never read back)
_BRACHIO_BODIES = {
    "_ready": (
        "\t_move_locked = true",
        "\t_prevent_targeting = true",
        "\t_prevent_contact_damage = true",
    ),
    "_physics_process": (
        "\tif _current_attack_behavior != null and first_attack_done == false:",
        "\t\tfirst_attack_done = true",
        "\t\t_current_attack_behavior.shoot()",
        "\tlaser_cd = max(0.0, laser_cd - 60 * delta * get_time_factor())",
        "\tif is_laser_attack and laser_cd <= 50.0 and did_move_edge == false:",
        "\t\tdid_move_edge = true",
        "\t\tnb_move_done += 1",
        "\t\tif nb_move_done > 2:",
        "\t\t\t_charging_shoot_projectiles_behavior.shoot()",
        "\t\t\tnb_move_done = 0",
        "\tif is_laser_attack and laser_cd <= 0.0:",
        "\t\t_current_movement_behavior.get_movement()",
        "\t\t_laser_phase_behavior.force_evolution()",
        "\t\t_current_attack_behavior.shoot()",
        "\t\tlaser_cd = 200",
        "\t\tdid_move_edge = false",
    ),
    "_on_CheckStateTimer_timeout": (
        "\ton_state_changed(current_state)",
        "\tcurrent_state += 1",
    ),
    "on_state_changed": (
        "\t_current_movement_behavior.move_to_new_edge()",
        "\tif new_state == 0:",
        "\t\tis_laser_attack = true",
        "\t\tdid_move_edge = false",
        "\t\t_laser_phase_behavior.force_evolution()",
        "\t\t_current_attack_behavior.shoot()",
        "\t\tlaser_cd = 200",
        "\telif new_state == 1:",
        "\t\tis_laser_attack = false",
        "\t\tdid_move_edge = false",
        "\t\tpivots = pivots_scene.instance()",
        "\t\t_current_attack_behavior._current_cd = 75.0",
    ),
    "die": (
        "\tif pivots:",
        "\t\tpivots.free_pivots()",
    ),
}

# stay_edges_of_map_movement_behavior.gd:22-114, 164-195
_STAY_EDGES_BODIES = {
    "init": ("\t\t_parent._move_locked = true",),
    "move_to_new_edge": (
        "\tif is_appearing:", "\t\treturn",
        "\tif is_at_edge:", "\t\tshould_respawn = true", "\t\tmove_away()", "\t\treturn",
        "\tis_appearing = true",
        "\t_spawn_position = get_edge_near_player()",
        "\tvar start_position = _spawn_position",
        "\tif _spawned_on_left:", "\t\tstart_position.x -= appear_distance",
        "\telse:", "\t\tstart_position.x += appear_distance",
        "\t_parent.global_position = start_position",
        "\t\tstart_position,", "\t\t_spawn_position,", "\t\tappear_duration,",
        "\t\tTween.TRANS_LINEAR,",
        '\ttween.connect("tween_all_completed", self, "_on_tween_finished")',
    ),
    "_on_tween_finished": ("\tis_appearing = false", "\tis_at_edge = true"),
    "move_away": (
        "\tif is_disappearing:", "\t\treturn",
        "\tis_disappearing = true",
        "\tvar end_position = _parent.global_position",
        "\tif _spawned_on_left:", "\t\tend_position.x -= disappear_distance",
        "\telse:", "\t\tend_position.x += disappear_distance",
        "\t\t_parent.global_position,", "\t\tend_position,", "\t\tdisappear_duration,",
        "\t\tTween.TRANS_LINEAR,",
        '\ttween.connect("tween_all_completed", self, "_on_disappear_finished")',
    ),
    "_on_disappear_finished": (
        "\tis_disappearing = false", "\tis_at_edge = false",
        "\tif should_respawn:", "\t\tmove_to_new_edge()",
    ),
    "get_edge_near_player": (
        "\t\t_parent._min_pos.x + border_offset,",
        "\t\t\tplayer_pos.y,",
        "\t\t\t_parent._min_pos.y + corner_margin,",
        "\t\t\t_parent._max_pos.y - corner_margin",
        "\t\t_parent._max_pos.x - border_offset,",
        "\tif player_pos.distance_squared_to(left_edge) < player_pos.distance_squared_to(right_edge):",
        "\t\t_spawned_on_left = true",
        "\t\treturn left_edge",
        "\t\t_spawned_on_left = false",
        "\t\treturn right_edge",
    ),
}

# brachiosaurus_foot.gd:27-211
_FOOT_BODIES = {
    "_ready": (
        '\tdino_mom = get_tree().current_scene.find_node("Brachiosaurus", true, false)',
        "\tshoot()",
        "\tif is_instance_valid(dino_mom):",
        "\t\tdino_mom._current_movement_behavior.move_away()",
        "\t_move_locked = false",
        "\t_can_move = true",
        "\t_hitbox.disable()",
        "\t_collision.disabled = true",
    ),
    "respawn": (
        "\ttimer = chase_time + lock_time",
        "\tset_foot_state_chase()",
        "\tis_frozen = false",
        "\tstomp_end_bool = false",
        "\t_move_locked = false",
        "\t_can_move = true",
        "\t_collision.disabled = true",
        "\tshoot()",
    ),
    "take_damage": (
        "\tif prevent_damage:",
        "\t\treturn [0, 0, false]",
        "\tvar damage_taken: = .take_damage(value, args)",
        "\targs.hide_feedback = true",
        "\tif is_instance_valid(dino_mom):",
        "\t\tdino_mom.take_damage(value, args)",
    ),
    "shoot": (
        "\tif is_frozen:", "\t\treturn",
        "\ttimer = chase_time + lock_time",
        "\tset_foot_state_chase()",
        "\tdelay_after_shot = 1.5",
        "\t_sprite_release.hide()",
    ),
    "_physics_process": (
        "\tif not is_instance_valid(dino_mom) or dino_mom.dead:",
        "\t\tdespawn()",
        "\tif state == State.STOMP:",
        "\t\tdelay_after_shot -= delta",
        "\t\tif delay_after_shot <= 0.25 and stomp_end_bool == false:",
        "\t\t\tstomp_end_bool = true",
        "\t\tif delay_after_shot <= 0:",
        "\t\t\tdespawn()",
        "\tif is_frozen:",
        "\t\tglobal_position = frozen_position",
        "\t\treturn",
        "\tif is_hidden:",
        "\t\ttimer -= delta",
        "\t\tif timer <= lock_time and state == State.CHASE:",
        "\t\t\tstate = State.LOCKED",
        "\t\t_hitbox.disable()",
        "\t\tif timer <= 0.1 and stomp_end_bool == false:",
        "\t\t\tif not _sprite_release.is_visible_in_tree():",
        "\t\t\t\t\tlandShootNormal.shoot()",
        "\t\t\t_sprite_release.show()",
        "\t\tif timer <= 0.25 and stomp_end_bool == false:",
        "\t\t\t_hitbox.enable()",
        "\t\tif timer <= 0.4 and state != State.STOMP and not _audiostream.playing:",
        "\t\t\t_audiostream.pitch_scale = rand_range(0.8, 1.2)",
        "\t\tif timer <= 0 and state != State.STOMP:",
        "\t\t\tset_foot_state_stomp()",
        "\t\t\t_stomp()",
        "\t\t\treturn",
        "\t\tif state == State.CHASE:",
        "\t\t\tglobal_position = global_position.move_toward(",
        "\t\t\t\tfollow_speed * delta",
    ),
    "set_foot_state_chase": ("\t_hitbox.disable()", "\tprevent_damage = true"),
    "set_foot_state_stomp": ("\t_hitbox.enable()", "\tprevent_damage = false"),
    "_stomp": (
        "\t_collision.disabled = false",
        "\tfrozen_position = global_position",
        "\tis_frozen = true",
        "\tUtils.get_scene_node()._gpe_spawner.spawn_single_hole_at_position(frozen_position)",
    ),
}


def _script_float(text, name, where):
    m = re.search(r"^var %s: = (-?[0-9.]+)$" % name, text, re.M)
    if not m:
        raise ExtractError("%s: no float member %s" % (where, name))
    return float(m.group(1))


def extract_brachio(resolver, table, scene, kind_index):
    """brachiosaurus.gd: the laser and charging behaviours its script drives,
    laser_cd's member value and the StayEdges node's exports; None for any
    other root script."""
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or not script[1].endswith(_BRACHIO_SCRIPT):
        return None
    text = _script_text(resolver, script[1])
    for name, want in _BRACHIO_BODIES.items():
        _require_lines(text, name, want, scene)
    m = re.search(r"^var laser_cd = (\d+)$", text, re.M)
    if not m:
        raise ExtractError("%s: brachiosaurus.gd laser_cd member" % scene)
    mov = table.get("MovementBehavior", {})
    mscript = mov.get("script")
    if not isinstance(mscript, tuple) or mscript[1] != _STAY_EDGES_SCRIPT:
        raise ExtractError("%s: root MovementBehavior is not StayEdgesOfMap" % scene)
    mtext = _script_text(resolver, mscript[1])
    for name, want in _STAY_EDGES_BODIES.items():
        _require_lines(mtext, name, want, mscript[1])
    edge = {}
    for key, default in (("corner_margin", 100.0), ("border_offset", -800.0),
                         ("appear_distance", 800.0), ("appear_duration", 0.75),
                         ("disappear_distance", 800.0), ("disappear_duration", 0.75)):
        edge[key] = get_float(mov, key, default)
    for key in ("appear_duration", "disappear_duration"):
        edge[key + "_f"] = _anim_frames(edge[key], 1.0, scene) + 1
    laser = extract_attack(resolver, table.get("LaserPhaseBehavior/AttackBehaviorNormal", {}), scene,
                           "%s LaserPhaseBehavior/AttackBehaviorNormal" % scene)
    if laser is None or laser["beh"] != BEH_SHOOT:
        raise ExtractError("%s: LaserPhaseBehavior Normal is not a ShootingAttackBehavior" % scene)
    variants = evo_variant_rows(resolver, table, "LaserPhaseBehavior", scene)
    if variants is None or variants[2:] != [1, 1] or any(r["beh"] != BEH_SHOOT for r in variants[:2]):
        raise ExtractError("%s: LaserPhaseBehavior lacks shooting Meca/Mutant children" % scene)
    charging = extract_attack(resolver, table.get("ChargingShootProjectilesBehavior", {}), scene,
                              "%s ChargingShootProjectilesBehavior" % scene)
    if charging is None or charging["beh"] != BEH_SPAWN or charging.get("proj_scene") not in kind_index:
        raise ExtractError("%s: ChargingShootProjectilesBehavior is not a known-kind spawner" % scene)
    charging["spawn_kind"] = kind_index[charging["proj_scene"]]
    return {"rows": [laser, charging] + variants[:2], "laser_cd0": int(m.group(1)), "edge": edge}


def extract_foot(resolver, table, scene):
    """brachiosaurus_foot.gd: its timings and the Normal landing volley; None
    for any other root script."""
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or not script[1].endswith(_FOOT_SCRIPT):
        return None
    text = _script_text(resolver, script[1])
    for name, want in _FOOT_BODIES.items():
        _require_lines(text, name, want, scene)
    consts = {k: _script_float(text, k, scene)
              for k in ("chase_time", "lock_time", "delay_after_shot", "follow_speed")}
    rows = []
    for leaf in ("AttackBehaviorNormal", "AttackBehaviorMeca", "AttackBehaviorMutant"):
        land = extract_attack(resolver, table.get(leaf, {}), scene, "%s %s" % (scene, leaf))
        if land is None or land["beh"] != BEH_SHOOT:
            raise ExtractError("%s: %s is not a ShootingAttackBehavior" % (scene, leaf))
        # _ready only init()s the landing behaviours: set_attack_behavior_damage
        # (enemy.gd:206-219) never runs for them, so projectile_damage keeps
        # its member default 0.
        land["damage"] = 0.0
        land["damage_grow"] = 0.0
        rows.append(land)
    if "register_attack_behavior" in text:
        raise ExtractError("%s: brachiosaurus_foot.gd now registers a behaviour" % scene)
    consts["rows"] = rows
    return consts


def parse_skip_on_hurt(resolver, table, scene):
    """1 when the root script overrides Enemy._on_hurt without calling the base
    (ankylosaurus.gd:14-16, pachycephalosaurus.gd:21-23)."""
    script = table.get(".", {}).get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return 0
    if script[1] == "res://entities/units/enemies/enemy.gd":
        return 0          # the base definition itself
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    return 1 if "func _on_hurt(" in text and "._on_hurt(" not in text else 0


def parse_speed_cap(resolver, table, scene):
    """baby_trex.gd:5-21: speed capped at max_player_speed_multiplier times the
    target player's get_move_speed(); 0.0 for an uncapped kind."""
    root = table.get(".", {})
    script = root.get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return 0.0
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    m = _SPEED_CAP_RE.search(text)
    if m is None or "func _get_capped_speed(" not in text:
        return 0.0
    return get_float(root, "max_player_speed_multiplier", float(m.group(1)))


def parse_self_boost(resolver, table, scene):
    """``BtSelfBoost`` row for a base-Pursuer scene, or ``None``."""
    root = table.get(".", {})
    script = root.get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return None
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    base = _PURSUER_CLASS_RE.search(text)
    if not base and not _EXTENDS_PURSUER_RE.search(text):
        return None
    if base and "func boost_self(" not in text:
        raise ExtractError("%s: %s defines no boost_self" % (scene, script[1]))
    # pursuer.gd:50-52 relies on BoostTimer's timeout signal; scenes without that
    # connection (velociraptor.tscn) never boost in retail, while Pursuer subclasses
    # calling boost_self() directly from _physics_process (anglerfish.gd) still read
    # their boost exports from BT_KIND_SELFBOOST.
    self_driven = (not base) and ("boost_self(" in text)
    if not self_driven and not physics.scene_has_connection(
            resolver, scene, "timeout", "BoostTimer", ".", "_on_BoostTimer_timeout"):
        return None
    timer = table.get("BoostTimer")
    if timer is None:
        raise ExtractError("%s: pursuer.gd without a BoostTimer node" % scene)
    if get_bool(timer, "autostart", False) is not True:
        raise ExtractError("%s: BoostTimer is not autostart" % scene)
    # Timer autostart runs start() at NOTIFICATION_READY (the child's _ready
    # precedes the root script's, which only then sets wait_time = boost_cooldown
    # -- and set_wait_time does not touch time_left), so the FIRST timeout is the
    # scene's own wait_time (the engine's Timer default 1.0 when unset).
    out = {"initial_cd": get_float(timer, "wait_time", 1.0)}
    for field, prop, kind in SELF_BOOST_EXPORTS:
        if prop not in root:
            raise ExtractError("%s: root has no %s export" % (scene, prop))
        if kind == "float":
            out[field] = get_float(root, prop, 0.0)
        elif kind == "int":
            out[field] = get_int(root, prop, 0)
        else:
            out[field] = 1 if get_bool(root, prop, False) else 0
    return out


def parse_anglerfish_state(resolver, table, scene):
    """Extract the Pursuer subclass state machine from its source structure."""
    root = table.get(".", {})
    script = root.get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return None
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    if "enum State{CHILLING, CHASING, CHARGING, RECOVERING, DECIDING}" not in text:
        return None
    required = ("func on_detected_player()", "func on_started_charging()",
                "func on_entered_long_cooldown()", "func on_finished_charging()",
                "func reset_boost_timers()", "func reset_attack_data()")
    if any(marker not in text for marker in required):
        raise ExtractError("%s: incomplete pursuer state machine" % scene)
    attack = table.get("AttackBehavior", {})
    movement = table.get("MovementBehavior", {})
    def number(pattern, label):
        match = re.search(pattern, text)
        if match is None:
            raise ExtractError("%s: no anglerfish %s" % (scene, label))
        return float(match.group(1))
    return {
        "boost_cd": number(r"const BOOST_CD:\s*float\s*=\s*(-?[0-9.]+)", "BOOST_CD"),
        "delay_frames": number(r"const DELAY_START_TICKING_BOOST_TIMER:\s*float\s*=\s*(-?[0-9.]+)", "delay"),
        "recover_seconds": get_float(attack, "long_cooldown", 0.0) / 60.0,
        "deciding_seconds": number(r"deciding_timer\s*=\s*create_timer\(([0-9.]+)", "deciding timer"),
        "charge_speed_mul": number(r"charge_speed\s*\+=\s*speed_on_boost\s*\*\s*([0-9.]+)", "charge speed multiplier"),
        "charge_duration_divisor": number(r"charge_duration\s*\+=\s*speed_on_boost\s*/\s*([0-9.]+)", "charge duration divisor"),
        "max_range_mul": number(r"max_range\s*\+=\s*speed_on_boost\s*\*\s*([0-9.]+)", "max range multiplier"),
        "initial_max_range": get_float(attack, "max_range", 0.0),
        "initial_charge_duration": get_float(attack, "charge_duration", 0.0),
        "initial_charge_speed": get_float(attack, "charge_speed", 0.0),
        "detect_speed": get_float(movement, "speed_bonus_on_target_detection", 300.0),
    }


# --------------------------------------------------------------------------
# Hurtbox-entry reaction chance (fly.gd:3,6-11).
# --------------------------------------------------------------------------
_REACT_CHANCE_RE = re.compile(
    r"export\s*\([^)]*\)\s*var\s+proj_chance\s*(?::[^=]*)?=\s*([0-9.]+)")


def parse_react_chance(resolver, table, scene):
    """Proj chance of a kind that reacts to a hurtbox entry, or ``None``.

    ``fly.gd:3`` declares ``export (float) var proj_chance = 0.25`` and
    ``fly.tscn:24`` overrides it to 0.5; a kind whose root script has no such
    export never reacts (the row stays 0.0)."""
    root = table.get(".", {})
    script = root.get("script")
    if not isinstance(script, tuple) or script[0] != "ext":
        return None
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    m = _REACT_CHANCE_RE.search(text)
    if m is None:
        return None
    # pterosaur.gd declares the export but its hurtbox handler only calls the
    # base, so a reaction also needs the chance roll in the script.
    if "get_chance_success(proj_chance)" not in text:
        return None
    return get_float(root, "proj_chance", float(m.group(1)))


def _resolve_script_int(text, name):
    """Follow simple ``var a = b`` / ``var a = 3`` chains to an int."""
    seen = set()
    while name not in seen:
        seen.add(name)
        m = re.search(r"var\s+%s\s*=\s*([A-Za-z_][A-Za-z0-9_]*|\d+)" % re.escape(name), text)
        if not m:
            return None
        value = m.group(1)
        if value.isdigit():
            return int(value)
        name = value
    return None


def _loop_block(text, for_pos):
    """End offset of the ``for`` block starting at ``for_pos`` (indent-based)."""
    line_start = text.rfind("\n", 0, for_pos) + 1
    indent = len(text[line_start:for_pos]) - len(text[line_start:for_pos].lstrip())
    pos = text.find("\n", for_pos) + 1
    while pos < len(text):
        nxt = text.find("\n", pos)
        if nxt == -1:
            nxt = len(text)
        line = text[pos:nxt]
        if line.strip():
            cur = len(line) - len(line.lstrip())
            if cur <= indent:
                return pos
        pos = nxt + 1
    return len(text)


_DEATH_EMIT_RE = re.compile(r'emit_signal\(\s*"wanted_to_spawn_an_enemy"\s*,\s*([A-Za-z_]\w*)')
_DEATH_RADIUS_RE = re.compile(r"get_rand_pos_in_area\([^;]*?,\s*([0-9.]+)\s*\)")
_FOR_RE = re.compile(r"for\s+i\s+in\s+([A-Za-z_]\w*|\d+)")


def parse_death_spawn(resolver, table, scene):
    """List of ``{scene, count, radius}`` death-spawns for a spawner-like scene.

    Driven by each ``emit_signal("wanted_to_spawn_an_enemy", ...)`` inside the
    unit's ``die()``: the child kind comes from the matching root ``*_to_spawn``
    property, the radius from ``get_rand_pos_in_area`` and the count from the
    enclosing ``for i in N`` loop (following simple ``var`` chains)."""
    root = table.get(".", {})
    if not isinstance(root.get("enemy_to_spawn"), tuple):
        return None
    script = root.get("script")
    if not isinstance(script, tuple):
        raise ExtractError("%s: root enemy_to_spawn but no script" % scene)
    text = open(resolver.find(script[1]), "r", encoding="utf-8", errors="replace").read()
    if "func die(" not in text:
        return None
    die = text[text.index("func die("):]
    var_scene = {p: root[p][1] for p in root
                 if p.endswith("_to_spawn") and isinstance(root[p], tuple)}

    loops = [(m.start(), _loop_block(die, m.start()), m.group(1))
             for m in _FOR_RE.finditer(die)]
    entries = []
    for m in _DEATH_EMIT_RE.finditer(die):
        pos = m.start()
        target = var_scene.get(m.group(1))
        if target is None:
            raise ExtractError("%s: death-spawn target %r is not a root property"
                               % (scene, m.group(1)))
        rm = _DEATH_RADIUS_RE.search(die, pos)
        radius = float(rm.group(1)) if rm else 0.0
        count = 1
        for start, end, var in loops:
            if start <= pos < end:
                count = int(var) if var.isdigit() else (_resolve_script_int(text, var) or 1)
        entries.append({"scene": target, "count": count, "radius": radius})
    if not entries:
        raise ExtractError("%s: root enemy_to_spawn but no death-spawn emit found" % scene)
    return entries


# --------------------------------------------------------------------------
# Wave / group / unit resources
# --------------------------------------------------------------------------
def parse_unit(parsed, rp, res_path):
    if get_str(rp, "unit_scene_name", "") == "" and "unit_scene" not in rp:
        raise ExtractError("%s: not a wave unit resource" % res_path)
    scene = _one_ref(parsed, rp.get("unit_scene"), res_path)
    return {
        "type": get_int(rp, "type", UNIT_TYPE_ENEMY),
        "scene": scene,
        "min_n": get_int(rp, "min_number", 1),
        "max_n": get_int(rp, "max_number", 1),
        "chance": get_float(rp, "spawn_chance", 1.0),
        # WaveUnitData export (wave_unit_data.gd:13); source default 0.0.
        "additional_min_distance_from_player":
            get_float(rp, "additional_min_distance_from_player", 0.0),
        "src": res_path,
    }


def parse_group(resolver, res_path):
    parsed = resolver.parse(res_path)
    rp = parsed.root_props
    units = []
    # zone_1_crash/012/d2_group_1.tres:31 混用外部与内嵌资源，入队顺序取决于原数组顺序。
    for kind, index in re.findall(r"(Ext|Sub)Resource\(\s*(\d+)\s*\)", rp.get("wave_units_data", "")):
        if kind == "Ext":
            path = parsed.ext_path(index)
            unit = resolver.parse(path)
            units.append(parse_unit(unit, unit.root_props, path))
            continue
        block = parsed.subs.get(int(index))
        if block is None:
            raise ExtractError(f"{res_path}: missing WaveUnitData SubResource({index})")
        units.append(parse_unit(parsed, block["props"], f"{res_path}::{index}"))
    return {
        "timing": get_int(rp, "spawn_timing", 1),
        "chance": get_float(rp, "spawn_chance", 1.0),
        "repeat": get_int(rp, "repeating", 999),
        "repeat_interval": get_float(rp, "repeating_interval", 3),
        "reduce_interval": get_float(rp, "reduce_repeating_interval", 0),
        "min_interval": get_float(rp, "min_repeating_interval", 1),
        "area": get_int(rp, "area", -1),
        "spawn_edge": get_bool(rp, "spawn_edge_of_map", False),
        "spawn_together": get_bool(rp, "spawn_edge_of_map_together", False),
        "spawn_at_player_v": get_bool(rp, "spawn_at_player_vertically", False),
        "spawn_dist": get_int(rp, "spawn_dist_away_from_edges", 0),
        "is_neutral": get_bool(rp, "is_neutral", False),
        "is_boss": get_bool(rp, "is_boss", False),
        "is_horde": get_bool(rp, "is_horde", False),
        "is_loot": get_bool(rp, "is_loot", False),
        "min_difficulty": get_int(rp, "min_difficulty", 0),
        "max_difficulty": get_int(rp, "max_difficulty", 9999),
        "prevent_if_elite": get_bool(rp, "prevent_if_elite", False),
        "prevent_if_horde": get_bool(rp, "prevent_if_horde", False),
        "required_dlc_stat": get_str(rp, "required_dlc_stat", ""),
        "min_wave": get_int(rp, "min_wave", 0),
        "max_wave": get_int(rp, "max_wave", 99999),
        "units": units,
        "src": res_path,
    }


def parse_unit_template(resolver, res_path):
    """A WaveUnitData used as a TEMPLATE: unit_endless.tres has no unit_scene
    (get_additional_groups assigns it at runtime), so parse_unit's
    exactly-one-scene requirement cannot be used."""
    parsed = resolver.parse(res_path)
    rp = parsed.root_props
    return {
        "type": get_int(rp, "type", UNIT_TYPE_ENEMY),
        "min_n": get_int(rp, "min_number", 1),
        "max_n": get_int(rp, "max_number", 1),
        "chance": get_float(rp, "spawn_chance", 1.0),
        "additional_min_distance_from_player":
            get_float(rp, "additional_min_distance_from_player", 0.0),
        "src": res_path,
    }


def parse_wave(resolver, res_path):
    parsed = resolver.parse(res_path)
    rp = parsed.root_props
    groups = [parse_group(resolver, g) for g in _refs(parsed, rp.get("groups_data"))]
    conditional = []
    cond_value = rp.get("conditional_groups_data", "[  ]")
    for block in _INNER_ARRAY_RE.findall(cond_value):
        refs = _ANY_REF_RE.findall(block)
        if not refs:
            continue
        conditional.append(parse_group(resolver,
                                       _refs(parsed, block)[0]))
    return {
        "duration": get_int(rp, "wave_duration", 60),
        "max_enemies": get_int(rp, "max_enemies", 100),
        "spawn_holes": get_bool(rp, "spawn_holes", False),
        "groups": groups,
        "conditional": conditional,
        "src": res_path,
    }


def parse_zone(resolver, res_path, zone_id):
    parsed = resolver.parse(res_path)
    rp = parsed.root_props
    waves = [parse_wave(resolver, w)
             for w in _refs(parsed, rp.get("waves_data", ""))]
    def groups_of(key):
        return [parse_group(resolver, r) for r in _refs(parsed, rp.get(key, ""))]
    return {
        "zone_id": zone_id,
        "res_path": res_path,
        "waves": waves,
        "all_waves": groups_of("groups_data_in_all_waves"),
        "hordes": groups_of("horde_groups"),
        "loot": groups_of("loot_alien_groups"),
        # zone_service.gd:74/85: the scene pool get_additional_groups draws from.
        "endless_scenes": _refs(parsed, rp.get("endless_enemy_scenes", "")),
        # zone_service.gd:151-153: current_difficulty > 5 draws from this roster.
        "endless_nm_scenes": _refs(parsed, rp.get("endless_nightmare_enemy_scenes", "")),
    }


# v1.2 moved the elite/boss registries into each zone resource:
# get_elites_from_zone returns elites + meca_elites + mutant_elites and
# get_bosses_from_zone returns bosses (zone_service.gd:337-377).
# get_random_elite_id_hash_from_zone picks with Array.pick_random over that
# concatenation, so the array order is observable through the RNG stream.
ZONE_SERVICE_SCENE = "res://singletons/zone_service.tscn"
ELITE_CAMP_ARRAYS = (("elites", "neutral"), ("meca_elites", "meca"),
                     ("mutant_elites", "mutant"))


def zone_paths(resolver):
    table = physics.flatten_scene(resolver, ZONE_SERVICE_SCENE, {})
    raw = table.get(".", {}).get("zones", "")
    paths = _refs(resolver.parse(ZONE_SERVICE_SCENE), raw)
    by_id = {}
    for path in paths:
        zone_id = get_int(resolver.parse(path).root_props, "my_id", -1)
        if zone_id in by_id:
            raise ExtractError("zone my_id %d listed twice (%s, %s)" % (zone_id, by_id[zone_id], path))
        by_id[zone_id] = path
    if sorted(by_id) != list(range(len(by_id))):
        raise ExtractError("zone ids %s are not contiguous from 0" % sorted(by_id))
    return [by_id[z] for z in range(len(by_id))]


def _registry_entry(resolver, ref):
    entry = resolver.parse(ref)
    rp = entry.root_props
    return (get_str(rp, "my_id"), _one_ref(entry, rp.get("scene"), ref), ref)


def zone_registry(resolver, zone_res):
    parsed = resolver.parse(zone_res)
    rp = parsed.root_props
    elites, camps = [], []
    for prop, camp in ELITE_CAMP_ARRAYS:
        for ref in _refs(parsed, rp.get(prop, "")):
            elites.append(_registry_entry(resolver, ref))
            camps.append(camp)
    bosses = [_registry_entry(resolver, ref) for ref in _refs(parsed, rp.get("bosses", ""))]
    return elites, camps, bosses


# --------------------------------------------------------------------------
# Item-granted extra groups
# --------------------------------------------------------------------------
# ExtraEnemyEffect (effects/items/extra_enemy_effect.gd) grants extra enemies
# for the next wave through a wave-group resource stored in `extra_group_data`
# (apply/unapply key the player's effect list by that resource's path).  Those
# groups live outside any zone -- e.g. zones/common/bait/group_bait.tres -- so
# they are unreachable from a zone resource and must be discovered from the
# effect resources themselves.
_EXTRA_GROUP_PROP = "extra_group_data"


def discover_extra_groups(resolver):
    """Canonical sorted item-granted wave groups.

    Scans every ``.tres`` under the recovered roots for an
    ``extra_group_data`` property, resolves the referenced wave-group resource
    and returns a sorted list of ``{"path", "sources"}`` (``sources`` = the
    effect resources referencing it).  Deterministic: unique paths sorted
    lexically, so ``BT_ITEM_EXTRA_GROUPS`` ordinal 0 is stable across runs.
    """
    found = {}
    for root in resolver.roots:
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = sorted(d for d in dirnames if not d.startswith("."))
            for name in sorted(filenames):
                if not name.endswith(".tres"):
                    continue
                absolute = os.path.join(dirpath, name)
                with open(absolute, "rb") as handle:
                    if b"extra_group_data" not in handle.read():
                        continue
                res_path = ("res://"
                            + os.path.relpath(absolute, root).replace(os.sep, "/"))
                if resolver.find(res_path) != absolute:
                    continue          # shadowed by an earlier root
                parsed = resolver.parse(res_path)
                if _EXTRA_GROUP_PROP not in parsed.root_props:
                    raise ExtractError(
                        "%s: extra_group_data is not a root property; inline "
                        "ExtraEnemyEffect resources are not supported" % res_path)
                ref = _one_ref(parsed, parsed.root_props[_EXTRA_GROUP_PROP], res_path)
                found.setdefault(ref, []).append(res_path)
    return [{"path": p, "sources": sorted(found[p])} for p in sorted(found)]


def item_extra_group_ordinals(resolver):
    """``{group resource path: BT_ITEM_EXTRA_GROUPS ordinal}``.

    Shared by ``extract_items.py`` so the effect row and the wave table can
    never disagree about an ordinal.
    """
    return {spec["path"]: i for i, spec in enumerate(discover_extra_groups(resolver))}


# --------------------------------------------------------------------------
# Fresh-instance RNG initialization (scene.instance()/_ready/init vs respawn)
# --------------------------------------------------------------------------
# EntitySpawner.spawn_entity (entity_spawner.gd:346-420) either pops a pooled
# node and calls ``entity.respawn()`` or builds a *fresh* node:
#
#     entity = scene.instance()         # member initializers run here
#     _main.add_entity(entity)          # add_child -> _ready() on the subtree
#     entity.init(...)                  # Unit.init -> movement.init + jitter
#
# Only the fresh branch runs the member initializers and the ``_ready``
# callbacks; only the reuse branch re-rolls the speed jitter (unit.gd:88) and
# calls ``AttackBehavior.reset()`` (enemy.gd:71-86).  Every ``rand_range`` on
# either branch is one draw on the GLOBAL GDScript stream (brotato_rng.h), so
# the two branches consume different word counts and the parent must know
# exactly which one ran.  The rows below are those draws, in source order.
#
# ORDER = the order the source evaluates them:
#   * the ``Enemy._idle_playback_speed`` member initializer (enemy.gd:25);
#   * every movement/attack behaviour node's ``_ready`` in Godot post-order
#     (children before parents, siblings in the final child order the scene
#     instantiation produces -- see ``scene_child_order``);
#   * the ``$MovementBehavior`` chain's ``init()`` (Unit.init, then Boss.init's
#     per-state ``state.movement_behavior.init``);
#   * ``Unit.init``'s speed jitter, which the source evaluates *after*
#     ``_movement_behavior.init(self)`` (unit.gd:76-77).
# On reuse the order is speed jitter first (Unit.respawn, unit.gd:88) and then
# the root ``AttackBehavior``'s ``reset()`` (enemy.gd:73).  Bosses/elites are
# never pooled (Boss.death_animation_finished queue_frees, boss.gd:81-83, and
# Boss.respawn asserts false), so boss kinds carry no reuse rows.

# BtEnemyInitOp.op
BT_INIT_OP_RANGE = 1

# BtEnemyInitOp.phase -- which spawn branch runs the draw
BT_INIT_PHASE_FRESH = 0     # only scene.instance()/_ready/init (fresh node)
BT_INIT_PHASE_REUSE = 1     # only respawn()/reset() (pooled node)
BT_INIT_PHASE_BOTH = 2      # Unit speed jitter: both branches re-roll it

# BtEnemyInitOp.site -- where in the source the draw happens
BT_INITSITE_MEMBER = 0      # member initializer (enemy.gd:25)
BT_INITSITE_MOV_READY = 1   # MovementBehavior._ready
BT_INITSITE_MOV_INIT = 2    # MovementBehavior.init
BT_INITSITE_ATK_READY = 3   # AttackBehavior._ready -> get_cd()
BT_INITSITE_ATK_RESET = 4   # AttackBehavior.reset -> get_cd()
BT_INITSITE_SPEED = 5       # Unit speed jitter (unit.gd:77 / unit.gd:88)

# BtEnemyInitOp.dest -- the member the draw writes (semantic destination).
# INT-typed destinations store the truncated integer, exactly like the source's
# typed assignment: ``var _actual: int`` / ``... as int`` (Godot's typed
# assignment converts the double with a toward-zero truncation).
BT_INITDEST_IDLE_PLAYBACK = 0   # Enemy._idle_playback_speed  (float)
BT_INITDEST_SPEED_RAND = 1      # Unit._speed_rand_value       (int, `as int`)
BT_INITDEST_ATK_CD = 2          # AttackBehavior._current_cd   (float, frames)
BT_INITDEST_MOV_ACTUAL = 3      # movement behavior `_actual`  (var _actual: int)
BT_INITDEST_MOV_ACTUAL_RANGE = 4  # stay_in_range `_actual_target_range` (float)
BT_INITDEST_MOV_PHASE = 5       # patrol_around_the_map `_phase` (float)
BT_INITDEST_MOV_DIST_X = 6      # follow_rand_pos `_distance_from_player.x`
BT_INITDEST_MOV_DIST_Y = 7      # follow_rand_pos `_distance_from_player.y`
BT_INITDEST_ATK_CD_MUTANT = 8   # AttackBehaviorMutant._current_cd (evolution variant)
BT_INITDEST_ATK_CD_MECA = 9     # AttackBehaviorMeca._current_cd (evolution variant)
BT_INITDEST_DISCARD = 10        # drawn by a node the core does not run

# BtEnemyInitOp.behavior -- the node/script the draw belongs to (provenance)
BT_INITBEH_UNIT = 0xFF
BT_INITBEH_MOV_BASE = 0
BT_INITBEH_MOV_STAY_IN_RANGE = 1
BT_INITBEH_MOV_FOLLOW_RAND_AROUND = 2
BT_INITBEH_MOV_PATROL_AROUND_MAP = 3
BT_INITBEH_MOV_PATROL_EDGES = 4
BT_INITBEH_MOV_TARGET_RAND_AROUND = 5
BT_INITBEH_MOV_DETECT_TARGET = 6
BT_INITBEH_MOV_FOLLOW_TARGET = 7
BT_INITBEH_MOV_GO_MAP_CENTER = 8
BT_INITBEH_MOV_PLAYER = 9
BT_INITBEH_MOV_COPY_NEARBY = 10
BT_INITBEH_MOV_TARGET_RAND_GOLD = 11
BT_INITBEH_MOV_TARGET_RAND_POS = 12
BT_INITBEH_MOV_STARGAZER = 13
BT_INITBEH_MOV_ANTICIPATE = 14
BT_INITBEH_MOV_BORDER_OPPOSITE = 15
BT_INITBEH_MOV_ANTICIPATE_AVOID = 16
BT_INITBEH_MOV_STAY_EDGES = 17
BT_INITBEH_ATK_BASE = 32
BT_INITBEH_ATK_SHOOTING = 33
BT_INITBEH_ATK_CHARGING = 34
BT_INITBEH_ATK_SPAWNING = 35

BT_INITFLAG_NEG_LO = 1        # lo = -value[lo_ref]
BT_INITFLAG_NEG_HI = 2        # hi = -value[hi_ref]
BT_INITFLAG_TRUNC = 4         # store trunc(value) (int-typed destination)
BT_INITFLAG_COND_SHOTS = 8    # draw happens only if _shots_taken >= cond
BT_INITFLAG_ADD = 16          # value = add + draw (base applied, FP64 order)

BT_INIT_ROOT_STATE = 0xFF     # op belongs to the kind's root, not a boss state
BT_INIT_NO_REF = 0xFFFF       # lo/hi/lo_ref is a literal, not a prior op

_INIT_PHASE_NAMES = {BT_INIT_PHASE_FRESH: "fresh", BT_INIT_PHASE_REUSE: "reuse",
                     BT_INIT_PHASE_BOTH: "both"}
_INIT_SITE_NAMES = {
    BT_INITSITE_MEMBER: "member", BT_INITSITE_MOV_READY: "mov_ready",
    BT_INITSITE_MOV_INIT: "mov_init", BT_INITSITE_ATK_READY: "atk_ready",
    BT_INITSITE_ATK_RESET: "atk_reset", BT_INITSITE_SPEED: "speed"}
_INIT_DEST_NAMES = {
    BT_INITDEST_IDLE_PLAYBACK: "idle_playback", BT_INITDEST_SPEED_RAND: "speed_rand",
    BT_INITDEST_ATK_CD: "atk_cd", BT_INITDEST_MOV_ACTUAL: "mov_actual",
    BT_INITDEST_MOV_ACTUAL_RANGE: "mov_actual_range",
    BT_INITDEST_MOV_PHASE: "mov_phase", BT_INITDEST_MOV_DIST_X: "mov_dist_x",
    BT_INITDEST_MOV_DIST_Y: "mov_dist_y", BT_INITDEST_ATK_CD_MUTANT: "atk_cd_mutant",
    BT_INITDEST_ATK_CD_MECA: "atk_cd_meca", BT_INITDEST_DISCARD: "discard"}
_INIT_BEH_NAMES = {
    BT_INITBEH_UNIT: "unit", BT_INITBEH_MOV_BASE: "mov_base",
    BT_INITBEH_MOV_STAY_IN_RANGE: "mov_stay_in_range",
    BT_INITBEH_MOV_FOLLOW_RAND_AROUND: "mov_follow_rand_around",
    BT_INITBEH_MOV_PATROL_AROUND_MAP: "mov_patrol_around_map",
    BT_INITBEH_MOV_PATROL_EDGES: "mov_patrol_edges",
    BT_INITBEH_MOV_TARGET_RAND_AROUND: "mov_target_rand_around",
    BT_INITBEH_MOV_DETECT_TARGET: "mov_detect_target",
    BT_INITBEH_MOV_FOLLOW_TARGET: "mov_follow_target",
    BT_INITBEH_MOV_GO_MAP_CENTER: "mov_go_map_center",
    BT_INITBEH_MOV_PLAYER: "mov_player",
    BT_INITBEH_MOV_COPY_NEARBY: "mov_copy_nearby",
    BT_INITBEH_MOV_TARGET_RAND_GOLD: "mov_target_rand_gold",
    BT_INITBEH_MOV_TARGET_RAND_POS: "mov_target_rand_pos",
    BT_INITBEH_MOV_STARGAZER: "mov_stargazer",
    BT_INITBEH_MOV_ANTICIPATE: "mov_anticipate",
    BT_INITBEH_MOV_ANTICIPATE_AVOID: "mov_anticipate_avoid",
    BT_INITBEH_MOV_STAY_EDGES: "mov_stay_edges",
    BT_INITBEH_MOV_BORDER_OPPOSITE: "mov_border_opposite",
    BT_INITBEH_ATK_BASE: "atk_base", BT_INITBEH_ATK_SHOOTING: "atk_shooting",
    BT_INITBEH_ATK_CHARGING: "atk_charging", BT_INITBEH_ATK_SPAWNING: "atk_spawning"}

# Fresh-path draws per MovementBehavior script.  ``defaults`` mirror the
# ``export`` initializers in the ``.gd`` (so a scene that never overrides a
# property still resolves to the source default); ``ready``/``init`` hold the
# draws in the order the script evaluates them.  ``lo``/``hi`` are the *actual*
# ``rand_range`` arguments as binary64 functions of the resolved exports and
# ``add`` is the base the source adds to the drawn value afterwards
# (``_actual = range_around_player + rand_range(...)`` draws first, then adds);
# keeping the two apart preserves the source's FP64 rounding order, and a draw
# that names ``add`` raises BT_INITFLAG_ADD (even for a zero base) so the
# replay always applies it.  A row may
# instead set ``lo_ref``/``hi_ref`` to ``-1``/``1`` when its bound is the value
# the *previous* draw of the same list produced (negated / as-is), which is how
# follow_rand_pos reuses its int-typed ``_actual``.
_MOVEMENT_SPECS = {
    "stay_in_range_from_player_movement_behavior": {
        "code": BT_INITBEH_MOV_STAY_IN_RANGE,
        "defaults": {"target_range": 300, "target_range_randomization": 100},
        "ready": [{
            "dest": BT_INITDEST_MOV_ACTUAL_RANGE,
            "src": "entities/units/movement_behaviors/stay_in_range_from_player_movement_behavior.gd:11",
            "lo": lambda p: -p["target_range_randomization"],
            "hi": lambda p: p["target_range_randomization"],
            "add": lambda p: p["target_range"],
        }],
    },
    "follow_rand_pos_around_player_movement_behavior": {
        "code": BT_INITBEH_MOV_FOLLOW_RAND_AROUND,
        "defaults": {"range_around_player": 200, "range_randomization": 0,
                     "allow_within": True},
        "init": [
            {"dest": BT_INITDEST_MOV_ACTUAL, "trunc": True,
             "src": "entities/units/movement_behaviors/follow_rand_pos_around_player_movement_behavior.gd:14",
             "lo": lambda p: -p["range_randomization"],
             "hi": lambda p: p["range_randomization"],
             "add": lambda p: p["range_around_player"]},
            {"dest": BT_INITDEST_MOV_DIST_X,
             "src": "entities/units/movement_behaviors/follow_rand_pos_around_player_movement_behavior.gd:15",
             "lo_ref": -1, "hi_ref": 1},
            {"dest": BT_INITDEST_MOV_DIST_Y,
             "src": "entities/units/movement_behaviors/follow_rand_pos_around_player_movement_behavior.gd:15",
             "lo_ref": -1, "hi_ref": 1},
        ],
    },
    "patrol_around_the_map_movement_behavior": {
        "code": BT_INITBEH_MOV_PATROL_AROUND_MAP,
        "defaults": {"radius_factor": 0.8},
        "init": [{
            "dest": BT_INITDEST_MOV_PHASE,
            "src": "entities/units/movement_behaviors/patrol_around_the_map_movement_behavior.gd:16",
            # rand_range(0.0, 2 * PI): PI is a binary64 engine constant.
            "lo": lambda p: 0.0, "hi": lambda p: 2.0 * math.pi,
        }],
    },
    "patrol_edges_of_map_movement_behavior": {
        "code": BT_INITBEH_MOV_PATROL_EDGES,
        "defaults": {"edge_distance": 300, "edge_randomization": 100,
                     "max_target_distance": 300},
        "init": [{
            "dest": BT_INITDEST_MOV_ACTUAL, "trunc": True,
            "src": "entities/units/movement_behaviors/patrol_edges_of_map_movement_behavior.gd:14",
            "lo": lambda p: -p["edge_randomization"],
            "hi": lambda p: p["edge_randomization"],
            "add": lambda p: p["edge_distance"],
        }],
    },
    "target_rand_pos_around_player_movement_behavior": {
        "code": BT_INITBEH_MOV_TARGET_RAND_AROUND,
        "defaults": {"range_around_player": 300, "range_randomization": 100,
                     "update_every_x_frames": -1},
        "init": [{
            "dest": BT_INITDEST_MOV_ACTUAL, "trunc": True,
            "src": "entities/units/movement_behaviors/target_rand_pos_around_player_movement_behavior.gd:16",
            "lo": lambda p: -p["range_randomization"],
            "hi": lambda p: p["range_randomization"],
            "add": lambda p: p["range_around_player"],
        }],
    },
    # detect_target.init forwards to these two children, in this order
    # (detect_target_movement_behavior.gd:17-21).
    "detect_target_movement_behavior": {
        "code": BT_INITBEH_MOV_DETECT_TARGET,
        "defaults": {"detection_range": 300, "speed_bonus_on_target_detection": 300},
        "init_recursive": ["MovementBehaviorBeforeTargetDetection",
                           "MovementBehaviorAfterTargetDetection"],
    },
    # MovementBehavior subclasses with no fresh-path draw:
    "movement_behavior": {"code": BT_INITBEH_MOV_BASE},
    "follow_target_movement_behavior": {
        "code": BT_INITBEH_MOV_FOLLOW_TARGET,
        "defaults": {"stop_close_to_target": False, "distance_to_target": 30.0}},
    "go_towards_map_center_movement_behavior": {"code": BT_INITBEH_MOV_GO_MAP_CENTER},
    "target_rand_pos_movement_behavior": {"code": BT_INITBEH_MOV_TARGET_RAND_POS},
    "target_rand_gold_pos_behavior": {"code": BT_INITBEH_MOV_TARGET_RAND_GOLD},
    "copy_nearby_entities_movement_behavior": {"code": BT_INITBEH_MOV_COPY_NEARBY},
    "player_movement_behavior": {"code": BT_INITBEH_MOV_PLAYER},
    # DLC stargazer subclass of target_rand_pos (dlcs/dlc_1/enemies/stargazer).
    "stargazer_movement_behavior": {"code": BT_INITBEH_MOV_STARGAZER},
    # v1.2 verbatim copy of stargazer_movement_behavior.gd (only the lung type differs).
    "scaled_stargazer_movement_behavior": {"code": BT_INITBEH_MOV_STARGAZER},
    "anticipate_target_movement_behavior": {"code": BT_INITBEH_MOV_ANTICIPATE},
    "go_towards_border_opposite_movement_behavior": {"code": BT_INITBEH_MOV_BORDER_OPPOSITE},
    "follow_target_avoid_forbidden_zones_movement_behavior": {"code": BT_INITBEH_MOV_ANTICIPATE_AVOID},
    "stay_edges_of_map_movement_behavior": {"code": BT_INITBEH_MOV_STAY_EDGES},
}

_ATTACK_INIT_CODE = {
    BEH_SHOOT: BT_INITBEH_ATK_SHOOTING,
    BEH_CHARGE: BT_INITBEH_ATK_CHARGING,
    BEH_SPAWN: BT_INITBEH_ATK_SPAWNING,
}
# `_ready` sets _current_cd = get_cd() (spawning skips it when
# max_nb_of_spawns == 0); `reset` re-rolls it (reuse only).
_ATK_READY_SRC = {
    BEH_SHOOT: "entities/units/enemies/attack_behaviors/shooting_attack_behavior.gd:56",
    BEH_CHARGE: "entities/units/enemies/attack_behaviors/charging_attack_behavior.gd:36",
    BEH_SPAWN: "entities/units/enemies/attack_behaviors/spawning_attack_behavior.gd:20",
}
_ATK_RESET_SRC = {
    BEH_SHOOT: "entities/units/enemies/attack_behaviors/shooting_attack_behavior.gd:63",
    BEH_CHARGE: "entities/units/enemies/attack_behaviors/charging_attack_behavior.gd:52",
    BEH_SPAWN: "entities/units/enemies/attack_behaviors/spawning_attack_behavior.gd:24",
}


def movement_stem(script):
    """MovementBehavior script stem, or None when the path is not one."""
    if not script:
        return None
    text = str(script)
    match = re.search(r"/movement_behaviors/([a-z_]+)\.gd", text)
    if match:
        # detect_evolution_attack_behavior.gd sits in movement_behaviors/ but
        # extends AttackBehavior.
        return None if match.group(1).endswith("_attack_behavior") else match.group(1)
    match = re.search(r"/([a-z_]+_movement_behavior)\.gd", text)
    return match.group(1) if match else None


# DetectEvolutionAttackBehavior (movement_behaviors/detect_evolution_attack_
# behavior.gd): force_evolution makes AttackBehaviorNormal current unless the
# unit is meca/mutant, so with evolution off the Normal child is the attack.
EVOLUTION_WRAPPER = "detect_evolution_attack_behavior.gd"
EVOLUTION_VARIANT_DEST = {"AttackBehaviorNormal": BT_INITDEST_ATK_CD,
                          "AttackBehaviorMutant": BT_INITDEST_ATK_CD_MUTANT,
                          "AttackBehaviorMeca": BT_INITDEST_ATK_CD_MECA}


def is_evolution_wrapper(node):
    script = (node or {}).get("script")
    text = script[1] if isinstance(script, tuple) else script
    return bool(text) and str(text).endswith(EVOLUTION_WRAPPER)


def evo_variant_rows(resolver, table, path, scene):
    """``[meca, mutant, has_meca, has_mutant]`` of the evolution wrapper at
    ``path`` (detect_evolution_attack_behavior.gd:15-36: an evolved unit's
    force_evolution makes its camp's child current, the Normal one where that
    child is absent), or None when ``path`` holds no wrapper."""
    if not is_evolution_wrapper(table.get(path)):
        return None
    rows, has = [], []
    for leaf in ("AttackBehaviorMeca", "AttackBehaviorMutant"):
        child = table.get(path + "/" + leaf)
        has.append(1 if child is not None else 0)
        if child is None:
            child = table.get(path + "/AttackBehaviorNormal")
        row = extract_attack(resolver, child, scene, "%s %s/%s" % (scene, path, leaf))
        if row is None:
            raise ExtractError("%s: %s/%s is no attack behaviour" % (scene, path, leaf))
        rows.append(row)
    return rows + has


def attack_node(table, path):
    """The AttackBehavior that runs at ``path``: the Normal child of a wrapper."""
    node = table.get(path, {})
    if not is_evolution_wrapper(node):
        return node
    child = table.get(path + "/AttackBehaviorNormal")
    if child is None:
        raise ExtractError("%s: evolution wrapper without AttackBehaviorNormal" % path)
    return child


def attack_behavior_code(script):
    """``behavior_code`` restricted to real ``attack_behaviors/*`` scripts.

    ``behavior_code`` answers ``BEH_UNKNOWN`` for *any* path that is not an
    attack behaviour, so every caller that walks a whole node tree needs this
    filter to tell "not an attack behaviour" apart from "unknown script".
    """
    if not script or "attack_behaviors/" not in str(script):
        return None
    return behavior_code(script)


def scene_child_order(resolver, scene_res):
    """Ordered child lists of a flattened scene (``parent path -> [children]``).

    Emulates ``PackedScene.instance``: the base scene's nodes are added first,
    then the deriving scene's nodes in file order, and a node declared with an
    ``index`` is moved there (``move_child``) right after it is added.  Godot
    fires ``_ready`` bottom-up over *this* final order, which is what fixes the
    order of behaviour ``_ready`` draws.  The sibling ``index`` Godot records is
    the editor's arrangement at save time, so a node re-declared without an
    index keeps its inherited position.
    """
    children = {}
    guard = set()

    def join(prefix, rel):
        if rel == ".":
            return prefix
        return rel if prefix == "." else prefix + "/" + rel

    def child_path(parent_path, name):
        return name if parent_path == "." else parent_path + "/" + name

    def place(parent_path, path, index):
        lst = children.setdefault(parent_path, [])
        if path in lst:
            if index is None:
                return                      # inherited override: keep position
            lst.remove(path)
        if index is None or index >= len(lst):
            lst.append(path)
        else:
            lst.insert(index, path)

    def walk(res, prefix):
        parsed = resolver.parse(res)
        roots = [n for n in parsed.nodes if n["parent"] is None]
        if len(roots) != 1:
            raise ExtractError("%s: expected exactly one root node" % res)
        if roots[0]["instance"] is not None:
            walk(parsed.ext_path(roots[0]["instance"]), prefix)
        # Sub-instances first (so their subtree keys exist), then placement of
        # every node of this file in file order.
        for node in parsed.nodes:
            if node["instance"] is None or node["parent"] is None:
                continue
            path = child_path(join(prefix, node["parent"]), node["name"])
            sub = parsed.ext_path(node["instance"])
            if (sub, path) in guard:
                continue
            guard.add((sub, path))
            walk(sub, path)
        for node in parsed.nodes:
            if node["parent"] is None:
                continue                    # the root node is `prefix` itself
            parent_path = join(prefix, node["parent"])
            path = child_path(parent_path, node["name"])
            index = node["index"]
            place(parent_path, path, int(index) if index is not None else None)

    walk(scene_res, ".")
    return children


def _postorder(children, root="."):
    """Node paths below ``root``, children before parents, siblings in order."""
    out = []

    def rec(path):
        for child in children.get(path, []):
            rec(child)
        out.append(path)

    rec(root)
    return [path for path in out if path != root]   # drop the root node itself


def _init_op(phase, site, dest, behavior, state, src, lo=0.0, hi=0.0, add=0.0,
             lo_ref=None, hi_ref=None, trunc=False, cond=0, has_add=False):
    flags = 0
    if lo_ref is not None and lo_ref < 0:
        flags |= BT_INITFLAG_NEG_LO
    if hi_ref is not None and hi_ref < 0:
        flags |= BT_INITFLAG_NEG_HI
    if trunc:
        flags |= BT_INITFLAG_TRUNC
    if cond:
        flags |= BT_INITFLAG_COND_SHOTS
    if has_add:
        flags |= BT_INITFLAG_ADD
    return {"op": BT_INIT_OP_RANGE, "phase": phase, "site": site, "dest": dest,
            "behavior": behavior, "state": state, "flags": flags, "cond": cond,
            "lo": float(lo), "hi": float(hi), "add": float(add),
            "lo_ref": lo_ref, "hi_ref": hi_ref, "src": src}


GAPS = physics.GAPS
record_gap = physics.record_gap


def _is_movement_node(node):
    script = node.get("script")
    return movement_stem(script[1] if isinstance(script, tuple) else script) is not None


def _movement_spec(node, where):
    """The MovementBehavior spec of a node, or None when the node is not one."""
    script = node.get("script")
    text = script[1] if isinstance(script, tuple) else script
    stem = movement_stem(text)
    if stem is None:
        return None
    spec = _MOVEMENT_SPECS.get(stem)
    if spec is None:
        record_gap("movement_behavior", text, where)
    return spec


def _attack_cd_bounds(node, beh, fresh):
    """``(lo, hi, long_cd_every)`` of ``get_cd()``; ``lo`` None if it is skipped.

    The bounds are the real ``rand_range`` arguments of the behaviour's
    ``get_cd()`` -- ``max(1, cooldown - max_cd_randomization)`` and
    ``cooldown + max_cd_randomization`` -- evaluated in binary64 (the pinned
    build's Variant REAL is a double, so no narrowing happens on the way in),
    with the per-behaviour ``export`` defaults.  These draws have no post-add
    base: the returned value IS ``_current_cd``.  A fresh ``_ready`` always
    rolls (its ``_shots_taken`` is 0); on ``reset`` the shooting/charging
    long-cooldown branch returns ``long_cooldown`` *without* a draw once
    ``_shots_taken >= long_cooldown_every_x_shoots``.  A spawning behaviour with
    ``max_nb_of_spawns == 0`` skips the draw on ``_ready`` only.
    """
    if beh == BEH_SHOOT:
        p = _load(node, _SHOOT_DEFAULTS)
        every = p["long_cooldown_every_x_shoots"]
    elif beh == BEH_CHARGE:
        p = _load(node, _CHARGE_DEFAULTS)
        every = p["long_cooldown_every_x_shoots"]
    else:
        p = _load(node, _SPAWN_DEFAULTS)
        every = 0
        if fresh and p["max_nb_of_spawns"] == 0:
            return None, None, 0
    cd = p["cooldown"]
    rand = p["max_cd_randomization"]
    return max(1.0, cd - rand), cd + rand, every


_SITE_KEY = {BT_INITSITE_MOV_READY: "ready", BT_INITSITE_MOV_INIT: "init"}


def _movement_draws(table, path, spec, site, state, ops):
    """Append the ``_ready``/``init`` draws of the node at ``path`` to ``ops``."""
    if site == BT_INITSITE_MOV_INIT:
        for name in spec.get("init_recursive", []):
            child = path + "/" + name
            child_spec = _movement_spec(table.get(child, {}), child)
            if child_spec is None and not _is_movement_node(table.get(child, {})):
                raise ExtractError("%s: missing nested movement behavior" % child)
            if child_spec is not None:
                _movement_draws(table, child, child_spec, site, state, ops)
    props = _load(table.get(path, {}), spec.get("defaults", {}))
    for draw in spec.get(_SITE_KEY[site], []):
        ops.append(_init_op(
            BT_INIT_PHASE_FRESH, site, draw["dest"], spec["code"], state, draw["src"],
            lo=draw["lo"](props) if "lo" in draw else 0.0,
            hi=draw["hi"](props) if "hi" in draw else 0.0,
            add=draw["add"](props) if "add" in draw else 0.0,
            lo_ref=draw.get("lo_ref"), hi_ref=draw.get("hi_ref"),
            trunc=draw.get("trunc", False), has_add="add" in draw))


def extract_kind_init(resolver, scene, table, is_boss, speed_rand):
    """``{"fresh": [...], "reuse": [...]}`` ordered init draws for one kind."""
    children = scene_child_order(resolver, scene)
    state_paths = list(children.get("States", []))
    state_ordinal = {p: i for i, p in enumerate(state_paths)}
    if state_paths and not is_boss:
        raise ExtractError("%s: has BossState children but is not an elite/boss"
                           % scene)
    for path in state_paths:
        script = table.get(path, {}).get("script")
        text = script[1] if isinstance(script, tuple) else script
        if not text or not text.endswith("boss_state.gd"):
            raise ExtractError("%s: States child %s is not a BossState" % (scene, path))

    def state_of(path):
        parts = path.split("/")
        if len(parts) >= 2 and parts[0] == "States":
            ordinal = state_ordinal.get(parts[0] + "/" + parts[1])
            if ordinal is not None:
                return ordinal
        return BT_INIT_ROOT_STATE

    fresh = []
    reuse = []

    # 1. Enemy._idle_playback_speed member initializer (all Enemy-derived kinds).
    fresh.append(_init_op(
        BT_INIT_PHASE_FRESH, BT_INITSITE_MEMBER, BT_INITDEST_IDLE_PLAYBACK,
        BT_INITBEH_UNIT, BT_INIT_ROOT_STATE,
        "entities/units/enemies/enemy.gd:25", lo=1.0, hi=3.0))

    # 2. Every behavior node's `_ready`, in the scene's final post-order.
    death_path, _death_text = death_shoot_node(resolver, table)
    for path in _postorder(children):
        node = table.get(path)
        if node is None:
            continue
        script = node.get("script")
        text = script[1] if isinstance(script, tuple) else script
        spec = _movement_spec(node, path)
        if spec is not None:
            _movement_draws(table, path, spec, BT_INITSITE_MOV_READY,
                            state_of(path), fresh)
            continue
        beh = attack_behavior_code(text)
        if beh is None:
            continue
        if beh == BEH_UNKNOWN:
            record_gap("attack_behavior", text, path)
            continue
        if beh not in _ATTACK_INIT_CODE:
            continue
        lo, hi, _every = _attack_cd_bounds(node, beh, fresh=True)
        if lo is None:
            continue
        dest = BT_INITDEST_ATK_CD
        parent, _sep, leaf = path.rpartition("/")
        if not re.match(r"^(States/State\d+/)?AttackBehavior(/AttackBehavior(Normal|Mutant|Meca))?$", path):
            # e.g. Land_shoot_behavior / LandShoot: shoot() is called directly by
            # a script, so its _current_cd never gates anything.
            dest = BT_INITDEST_DISCARD
        elif is_evolution_wrapper(table.get(parent)):
            if re.match(r"^(States/State\d+/)?AttackBehavior$", parent) and leaf in EVOLUTION_VARIANT_DEST:
                dest = EVOLUTION_VARIANT_DEST[leaf]
            elif parent == death_path:
                dest = BT_INITDEST_DISCARD
            else:
                record_gap("evolution_wrapper", parent, scene)
                dest = BT_INITDEST_DISCARD
        fresh.append(_init_op(
            BT_INIT_PHASE_FRESH, BT_INITSITE_ATK_READY, dest,
            _ATTACK_INIT_CODE[beh], state_of(path), _ATK_READY_SRC[beh],
            lo=lo, hi=hi))

    # 3. `$MovementBehavior.init` (Unit.init -> movement.init), then the speed
    #    jitter Unit.init rolls straight after it (unit.gd:76-77).  The source
    #    scales both bounds by RunData.current_run_accessibility_settings.speed
    #    (a runtime accessibility setting, 1.0 in the oracle); the row stores the
    #    unscaled +/-stats.speed_randomization, matching the `as int` destination.
    root_node = table.get("MovementBehavior", {})
    root_spec = _movement_spec(root_node, "MovementBehavior")
    if root_spec is None and not _is_movement_node(root_node):
        raise ExtractError("%s: no MovementBehavior node" % scene)
    if root_spec is not None:
        _movement_draws(table, "MovementBehavior", root_spec, BT_INITSITE_MOV_INIT,
                        BT_INIT_ROOT_STATE, fresh)
    fresh.append(_init_op(
        BT_INIT_PHASE_BOTH, BT_INITSITE_SPEED, BT_INITDEST_SPEED_RAND,
        BT_INITBEH_UNIT, BT_INIT_ROOT_STATE, "entities/units/unit/unit.gd:77",
        lo=-float(speed_rand), hi=float(speed_rand), trunc=True))

    # 4. `Boss.init` loops the States calling `state.movement_behavior.init`
    #    (boss.gd:16-23) -- after Enemy.init, i.e. after the speed jitter.
    for ordinal, spath in enumerate(state_paths):
        mv = spath + "/MovementBehavior"
        spec = _movement_spec(table.get(mv, {}), mv)
        if spec is None and not _is_movement_node(table.get(mv, {})):
            raise ExtractError("%s: %s has no MovementBehavior" % (scene, spath))
        if spec is not None:
            _movement_draws(table, mv, spec, BT_INITSITE_MOV_INIT, ordinal, fresh)

    # Reuse: Unit.respawn's jitter (unit.gd:88) then the root AttackBehavior's
    # reset() (enemy.gd:73).  Bosses/elites never pool, so they have no reuse.
    if not is_boss:
        reuse.append(_init_op(
            BT_INIT_PHASE_BOTH, BT_INITSITE_SPEED, BT_INITDEST_SPEED_RAND,
            BT_INITBEH_UNIT, BT_INIT_ROOT_STATE, "entities/units/unit/unit.gd:88",
            lo=-float(speed_rand), hi=float(speed_rand), trunc=True))
        script = table.get("AttackBehavior", {}).get("script")
        text = script[1] if isinstance(script, tuple) else script
        beh = attack_behavior_code(text)
        if beh is not None and beh != BEH_UNKNOWN and beh in _ATTACK_INIT_CODE:
            lo, hi, every = _attack_cd_bounds(
                table.get("AttackBehavior", {}), beh, fresh=False)
            reuse.append(_init_op(
                BT_INIT_PHASE_REUSE, BT_INITSITE_ATK_RESET, BT_INITDEST_ATK_CD,
                _ATTACK_INIT_CODE[beh], BT_INIT_ROOT_STATE, _ATK_RESET_SRC[beh],
                lo=lo, hi=hi, cond=every))
    # bt_enemy_init_find keys a retained value by (dest, state) only, so the two
    # detect_target children of one node must not draw into the same dest.
    keys = [(op["dest"], op["state"]) for op in fresh
            if op["site"] in (BT_INITSITE_MOV_READY, BT_INITSITE_MOV_INIT)]
    if len(keys) != len(set(keys)):
        raise ExtractError("%s: movement init draws share a (dest, state) key: %s"
                           % (scene, sorted(keys)))
    return {"fresh": fresh, "reuse": reuse}


# --------------------------------------------------------------------------
# Emission
# --------------------------------------------------------------------------
# Canonical field order for BtAttack -- the struct declaration and every row
# initializer are generated from these lists so they can never drift apart.
_ATTACK_INT_FIELDS = [
    ("beh", "unsigned char"), ("nproj", "unsigned char"),
    ("cooldown_f", "unsigned int"), ("pspeed", "unsigned int"),
    ("initial_cd_f", "unsigned int"), ("proj_shape", "unsigned char"),
    ("spread_const", "unsigned char"), ("spawn_target", "unsigned char"),
    ("rotate_proj", "unsigned char"), ("random_dir", "unsigned char"),
    ("charge_target", "unsigned char"), ("charge_timing", "unsigned char"),
    ("charge_dir_lock", "unsigned char"), ("spawn_spread", "unsigned int"),
    ("spawn_kind", "short"), ("proj_speed_rand", "unsigned short"),
    ("speed_change_each", "short"), ("rand_target_size", "short"),
    ("base_dir_const", "unsigned char"), ("alt_base_dir_spread", "unsigned char"),
    ("spawn_only_borders", "unsigned char"), ("atleast_one_on_target", "unsigned char"),
    ("shoot_towards_unit", "unsigned char"), ("shoot_in_unit_dir", "unsigned char"),
    ("shoot_away_from_unit", "unsigned char"), ("shoot_from_proj_pos", "unsigned char"),
    ("delete_on_death", "unsigned char"), ("long_cd_every", "unsigned char"),
    ("long_cooldown", "unsigned int"), ("max_cd_rand", "unsigned char"),
    ("min_range", "unsigned int"), ("max_range", "unsigned int"),
    ("spawn_at_random_pos", "unsigned char"), ("spawn_radius", "short"),
    ("max_nb_spawns", "short"), ("n_degrees", "unsigned char"),
    ("spawn_area", "short"), ("spawn_at_player", "unsigned char"),
    ("spawn_player_radius", "short"), ("boss_scale_spawns", "unsigned char"),
    ("degree_first", "unsigned short"),
    # shoot-animation timing + spawn-handler death (see _animation_method /
    # _spawn_self_die): frames at 60 fps after attack_anim_speed.
    ("shoot_at_f", "unsigned short"), ("anim_len_f", "unsigned short"),
    ("kill_self_on_spawn", "unsigned char"),
    # Animated-sweep row (projectiles/slash/*.tscn); 0 for every other shape.
    ("proj_sweep", "unsigned char"),
    # ChargingAttackBehavior range_X / range_Y (-1 = off).
    ("range_x", "short"), ("range_y", "short"),
    # v1.2 ShootingAttackBehavior flags; recovery_cooldown in frames.
    ("use_specific_angle", "unsigned char"), ("parallel", "unsigned char"),
    ("scale_with_count", "unsigned char"), ("use_transform_offset", "unsigned char"),
    ("move_locked", "unsigned char"), ("aim_from_unit", "unsigned char"),
    ("recovery_cd", "unsigned short"),
]
_ATTACK_FLOAT_FIELDS = [
    "spread", "constant_spread_rand_base_pos", "base_dir_rand", "random_rotation", "proj_radius", "proj_half_x",
    "proj_half_y", "damage", "damage_grow", "charge_duration", "charge_speed",
    "scale_charge_with_range", "recovery_duration",
    "par_spacing", "par_angle_off", "fwd_off", "min_scale", "node_x", "node_y",
    "jump_cd", "jump_dur", "jump_height", "jump_delay", "landing_cd", "deflect_stop",
]


def _attack_struct_lines():
    lines = ["typedef struct {"]
    for name, ctype in _ATTACK_INT_FIELDS:
        lines.append("    %s %s;" % (ctype, name))
    for name in _ATTACK_FLOAT_FIELDS:
        lines.append("    %s %s;" % ("double" if name == "damage_grow" else "float", name))
    lines.append("} BtAttack;")
    return lines


def fmt_float(v):
    """C float literal that always keeps a decimal point (`8` -> `8.0`)."""
    s = "%.6g" % float(v)
    if "e" in s or "E" in s:
        return s
    if "." not in s:
        s += ".0"
    return s


def _f64_words(v):
    """``(low, high)`` 32-bit words of the IEEE-754 binary64 pattern of ``v``.

    ``rand_range`` bounds and the additive base are binary64 in the pinned
    engine, so a value such as ``2 * PI`` or ``0.1`` MUST NOT be narrowed to a
    ``float`` literal.  MSL has no ``double``, so the init table carries each
    binary64 as its exact bit pattern, split into the low then the high word
    (little-endian, matching ``struct.pack("<d", ...)`` and the bit-word RNG
    API).  The pattern also preserves the sign of ``-0.0``, which a textual
    literal would not.
    """
    low, high = struct.unpack("<II", struct.pack("<d", float(v)))
    return low, high


def fmt_u32(v):
    """C/MSL `unsigned int` literal of one 32-bit word (unsigned suffix)."""
    return "%du" % (v & 0xFFFFFFFF)


def _num(value):
    if isinstance(value, bool):
        return 1 if value else 0
    return value


_MAX = {
    "u8": 0xFF, "u16": 0xFFFF, "u32": 0xFFFFFFFF,
    "s16": 0x7FFF, "s16min": -0x8000,
}


def _check(value, kind, where):
    """Fail loudly rather than silently truncating a C integer field."""
    value = _num(value)
    if kind == "s16":
        if not (_MAX["s16min"] <= value <= _MAX["s16"]):
            raise ExtractError("%s: %d does not fit signed short" % (where, value))
    elif value < 0 or value > _MAX[kind]:
        raise ExtractError("%s: %d does not fit %s" % (where, value, kind))
    return value


def _validate_attack(a, where):
    if a is None:
        return
    _check(a["beh"], "u8", where + ".beh")
    _check(a["nproj"], "u8", where + ".nproj")
    _check(a["cooldown_f"], "u32", where + ".cooldown_f")
    _check(a["pspeed"], "u32", where + ".pspeed")
    _check(a["initial_cd_f"], "u32", where + ".initial_cd_f")
    _check(a["proj_shape"], "u8", where + ".proj_shape")
    _check(a["spawn_spread"], "u32", where + ".spawn_spread")
    _check(a["spawn_kind"], "s16", where + ".spawn_kind")
    _check(a["charge_target"], "u8", where + ".charge_target")
    _check(a["charge_timing"], "u8", where + ".charge_timing")
    _check(a["proj_speed_rand"], "u16", where + ".proj_speed_rand")
    _check(a["speed_change_each"], "s16", where + ".speed_change_each")
    _check(a["rand_target_size"], "s16", where + ".rand_target_size")
    _check(a["long_cooldown"], "u32", where + ".long_cooldown")
    _check(a["max_cd_rand"], "u8", where + ".max_cd_rand")
    _check(a["long_cd_every"], "u8", where + ".long_cd_every")
    _check(a["min_range"], "u32", where + ".min_range")
    _check(a["max_range"], "u32", where + ".max_range")
    _check(a["spawn_radius"], "s16", where + ".spawn_radius")
    _check(a["max_nb_spawns"], "s16", where + ".max_nb_spawns")
    _check(a["spawn_area"], "s16", where + ".spawn_area")
    _check(a["spawn_player_radius"], "s16", where + ".spawn_player_radius")
    _check(a["spawn_at_player"], "u8", where + ".spawn_at_player")
    _check(a["boss_scale_spawns"], "u8", where + ".boss_scale_spawns")
    _check(a["shoot_at_f"], "u16", where + ".shoot_at_f")
    _check(a["anim_len_f"], "u16", where + ".anim_len_f")
    _check(a["kill_self_on_spawn"], "u8", where + ".kill_self_on_spawn")
    _check(a["range_x"], "s16", where + ".range_x")
    _check(a["range_y"], "s16", where + ".range_y")
    _check(a["recovery_cd"], "u16", where + ".recovery_cd")
    for key in ("use_specific_angle", "parallel", "scale_with_count", "use_transform_offset",
                "move_locked", "aim_from_unit"):
        _check(a[key], "u8", "%s.%s" % (where, key))
    if a["beh"] == BEH_SHOOT and a["anim_len_f"] <= 0:
        raise ExtractError("%s: a shooting behaviour must have its shoot "
                           "animation frames" % where)
    if a["beh"] == BEH_SPAWN and a["anim_len_f"] <= 0:
        raise ExtractError("%s: a spawning behaviour must have its shoot "
                           "animation frames" % where)
    if a["beh"] == BEH_CHARGE and a["shoot_at_f"] <= 0:
        raise ExtractError("%s: a charging behaviour must wind up for at least "
                           "one frame" % where)
    if a["kill_self_on_spawn"] and a["beh"] != BEH_SPAWN:
        raise ExtractError("%s: kill_self_on_spawn on a non-spawning behaviour"
                           % where)
    for key in ("base_dir_const", "alt_base_dir_spread", "spawn_only_borders",
                "atleast_one_on_target", "shoot_towards_unit", "shoot_in_unit_dir",
                "shoot_away_from_unit", "shoot_from_proj_pos", "delete_on_death",
                "scale_charge_with_range", "spawn_at_random_pos", "spread_const",
                "spawn_target", "rotate_proj", "random_dir", "charge_dir_lock"):
        _check(a[key], "u8", "%s.%s" % (where, key))


def validate(data):
    for scene in data["enemy_kinds"] + data["neutral_kinds"]:
        s = data["kind_stats"][scene]
        for key in ("speed_randomization", "value", "gold_spread"):
            _check(s[key], "u16", "%s.%s" % (scene, key))
        for key in ("min_consumable_tier", "max_consumable_tier"):
            _check(s[key], "u8", "%s.%s" % (scene, key))
    for scene in data["enemy_kinds"]:
        _validate_attack(data["kind_attack"][scene], scene + " root")
        for i, st in enumerate(data["kind_states"][scene]):
            _validate_attack(st["attack"], "%s state%d" % (scene, i))
    # Fresh/reuse init rows: every field fits its C width, every referenced
    # bound points at an EARLIER row of the same sequence, and the per-kind
    # spans stay inside the flat op table.
    for scene in data["enemy_kinds"]:
        init = data["kind_init"][scene]
        for seq in ("fresh", "reuse"):
            ops = init[seq]
            if len(ops) > 0xFF:
                raise ExtractError("%s.%s: more than 255 init ops" % (scene, seq))
            for i, op in enumerate(ops):
                where = "%s.%s[%d]" % (scene, seq, i)
                for key in ("op", "phase", "site", "dest", "behavior", "state", "flags"):
                    _check(op[key], "u8", where + "." + key)
                _check(op["cond"], "u16", where + ".cond")
                if not (math.isfinite(op["lo"]) and math.isfinite(op["hi"])
                        and math.isfinite(op["add"])):
                    raise ExtractError("%s: non-finite rand_range bound/base" % where)
                for key in ("lo_ref", "hi_ref"):
                    ref = op[key]
                    if ref is None:
                        continue
                    if ref not in (-1, 1) or i == 0 or seq == "reuse":
                        raise ExtractError(
                            "%s: %s must name an earlier row of the same sequence"
                            % (where, key))
    groups = []
    for zone in data["zones"]:
        for wave in zone["waves"]:
            groups += wave["groups"] + wave["conditional"]
        groups += zone["all_waves"] + zone["hordes"] + zone["loot"]
    groups += data["all_zone_groups"]
    # Item-granted extra groups must be disjoint from the zone group space so
    # their BT_ITEM_EXTRA_GROUPS ordinals index unique rows.
    zone_paths = set(g["src"] for g in groups)
    for g in data["extra_groups"]:
        if g["src"] in zone_paths:
            raise ExtractError(
                "item extra group %s is already a zone group; it cannot also "
                "carry a stable BT_ITEM_EXTRA_GROUPS ordinal" % g["src"])
    groups = groups + data["extra_groups"]
    for g in groups:
        where = g["src"]
        _check(g["timing"], "u16", where + ".timing")
        _check(g["repeat"], "s16", where + ".repeat")
        _check(g["area"], "s16", where + ".area")
        _check(g["spawn_dist"], "u32", where + ".spawn_dist")
        _check(g["min_difficulty"], "u8", where + ".min_difficulty")
        _check(g["min_wave"], "u32", where + ".min_wave")
        _check(g["max_wave"], "u32", where + ".max_wave")
        for u in g["units"]:
            _check(u["type"], "u8", u["src"] + ".type")
            _check(u["min_n"], "u8", u["src"] + ".min")
            _check(u["max_n"], "u8", u["src"] + ".max")


# Difficulty effect keys the run reads (run_data.gd:944-948 applies the chosen
# difficulty's effects to player 0).  The null_effect markers only carry UI text.
_DIFFICULTY_KEYS = {
    "danger_enemy_health": "enemy_health",     # entity_service.gd:80
    "danger_enemy_damage": "enemy_damage",     # entity_service.gd:53
    "danger_enemy_speed": "enemy_speed",       # entity_service.gd:106
    "inflation_modifier": "inflation_modifier",  # item_service.gd:1091-1094
    "double_boss": "double_boss",              # run_data.gd:603-621
    "bullet_hell_event": "bullet_hell_event",  # main.gd:248
    "fog_of_war_event": "fog_of_war_event",    # main.gd:249
}
_DIFFICULTY_MARKERS = {"EFFECT_NEW_ENEMIES", "effect_elites", "effect_more_elites",
                       "effect_no_modifiers"}


_HOLE_SETS = ("holes_scene", "holes_old_scene", "holes_explorer_scene")
_HOLE_SCENE = "res://entities/gpe/hole/hole.tscn"
_GPE_SCRIPT = "res://global/gpe_spawner.gd"


def read_hole_layouts(resolver):
    """main.tscn's GPESpawner layout arrays (gpe_spawner.gd:8-10, 151-163): per
    set the layouts in array order, per layout its Hole children in scene order
    (their _ready appends the forbidden circles in that order).  The layout
    instance sits at Vector2.ONE.  hole.tscn's capsule is checked against the
    constants the core carries."""
    main = resolver.parse("res://main.tscn")
    spawner = None
    for node in main.nodes:
        script = node["props"].get("script", "")
        refs = _refs(main, script)
        if refs == [_GPE_SCRIPT]:
            spawner = node
    if spawner is None:
        raise ExtractError("main.tscn: no GPESpawner node")
    sets = []
    for name in _HOLE_SETS:
        layouts = []
        for path in _refs(main, spawner["props"].get(name, "")):
            scene = resolver.parse(path)
            holes = []
            for node in scene.nodes:
                if node["parent"] is None:
                    continue
                inst = node.get("instance")
                if not inst or scene.ext_path(inst) != _HOLE_SCENE:
                    raise ExtractError("%s: child %s is not a hole" % (path, node["name"]))
                x, y = physics.parse_vec2(node["props"].get("position"), path)
                holes.append((x + 1.0, y + 1.0))
            layouts.append((path.split("/")[-1], holes))
        if not layouts:
            raise ExtractError("main.tscn: empty %s" % name)
        sets.append(layouts)
    hole = resolver.parse(_HOLE_SCENE)
    shape = [b for b in hole.subs.values() if b["type"] == "CapsuleShape2D"]
    col = [n for n in hole.nodes if n["name"] == "CollisionShape2D"]
    if (len(shape) != 1 or get_float(shape[0]["props"], "radius", 0.0) != 70.0 or
            get_float(shape[0]["props"], "height", 0.0) != 70.0 or len(col) != 1 or
            col[0]["props"].get("rotation") != "1.5708" or
            hole.nodes[0]["props"].get("collision_layer") != "192"):
        raise ExtractError("hole.tscn: capsule or layer drifted")
    return sets


def read_difficulties(resolver, game_root):
    """ItemService.difficulties as rows indexed by DifficultyData.value."""
    svc, props = item_sets.item_service_props(game_root)
    rows = {}
    for path in item_sets.array_refs(svc, props, "difficulties"):
        parsed = resolver.parse(path)
        rp = parsed.root_props
        value = get_int(rp, "value", -1)
        row = {v: 0 for v in _DIFFICULTY_KEYS.values()}
        row["src"] = path
        for eff_path in _refs(parsed, rp.get("effects", "")):
            ep = resolver.parse(eff_path).root_props
            key = get_str(ep, "key", "")
            if key in _DIFFICULTY_MARKERS:
                continue
            if key not in _DIFFICULTY_KEYS:
                raise ExtractError("%s: unmodelled difficulty effect %r" % (eff_path, key))
            row[_DIFFICULTY_KEYS[key]] = get_int(ep, "value", 0)
        if value in rows:
            raise ExtractError("%s: duplicate difficulty value %d" % (path, value))
        rows[value] = row
    if sorted(rows) != list(range(len(rows))):
        raise ExtractError("difficulty values are not 0..N-1: %s" % sorted(rows))
    return [rows[v] for v in range(len(rows))]


def build(args):
    resolver = physics.Resolver([args.game_root])
    sets = item_sets.read_item_sets(resolver, args.game_root)
    difficulties = read_difficulties(resolver, args.game_root)
    hole_sets = read_hole_layouts(resolver)
    zone_res = zone_paths(resolver)
    zones = [parse_zone(resolver, path, z) for z, path in enumerate(zone_res)]
    zone_ids = range(len(zones))

    # Endless wave templates (zone_service.tscn: endless_groups /
    # endless_unit_groups are single-element arrays).
    endless_group = parse_group(resolver, "res://zones/common/endless/group_endless.tres")
    endless_unit = parse_unit_template(resolver, "res://zones/common/endless/unit_endless.tres")

    # DLC-wide groups that appear in every zone (wave_manager.gd:152-160).
    all_zone_groups = []
    for item_set in sets:
        if item_set.update_type != item_sets.UPDATE_TYPE_DLC:
            continue
        dlc_parsed = resolver.parse(item_set.dlc_data)
        all_zone_groups += [parse_group(resolver, r)
                            for r in _refs(dlc_parsed,
                                           dlc_parsed.root_props.get("groups_in_all_zones", ""))]
    # wave_manager.gd:155 skips a group whose required_dlc_stat is inactive; the
    # simulated run enables every DLC, so every stat in ACTIVE_DLC_STATS is on.
    for g in all_zone_groups:
        if g["required_dlc_stat"] not in ("",) + ACTIVE_DLC_STATS:
            raise ExtractError("%s: required_dlc_stat %r is not an active DLC stat"
                               % (g["src"], g["required_dlc_stat"]))

    # Item-granted extra groups (ExtraEnemyEffect.extra_group_data).  They are
    # emitted as a zone-paired tail block of BT_GROUPS so BtItemEff.extra_group
    # can hold a small ordinal instead of a host path string.
    extra_group_specs = discover_extra_groups(resolver)
    extra_groups = [parse_group(resolver, spec["path"])
                    for spec in extra_group_specs]

    elites, elite_camps, bosses = {}, {}, {}
    for z in zone_ids:
        elites[z], elite_camps[z], bosses[z] = zone_registry(resolver, zone_res[z])
    for z in zone_ids:
        if not elites[z]:
            raise ExtractError("zone %d: no elites found" % z)
        if not bosses[z]:
            raise ExtractError("zone %d: no bosses found" % z)

    # ---- collect the kind (scene) space ------------------------------------
    # Enemies: every scene spawned by any wave/global/horde/loot group, plus
    # every spawner's enemy_to_spawn target.  Elites/bosses: registry scenes.
    scene_units = {}   # res:// path -> unit type (1 enemy / 2 neutral)
    for zone in zones:
        for wave in zone["waves"]:
            for grp in wave["groups"] + wave["conditional"]:
                for u in grp["units"]:
                    scene_units.setdefault(u["scene"], u["type"])
        for grp in zone["all_waves"] + zone["hordes"] + zone["loot"]:
            for u in grp["units"]:
                scene_units.setdefault(u["scene"], u["type"])
    for grp in all_zone_groups:
        for u in grp["units"]:
            scene_units.setdefault(u["scene"], u["type"])
    for zone in zones:
        for scene in zone["endless_scenes"] + zone["endless_nm_scenes"]:
            scene_units.setdefault(scene, UNIT_TYPE_ENEMY)
    for grp in extra_groups:
        for u in grp["units"]:
            scene_units.setdefault(u["scene"], u["type"])

    elite_scenes = {}   # scene -> (zone, my_id)
    boss_scenes = {}
    for z in zone_ids:
        for my_id, scene, _p in elites[z]:
            elite_scenes.setdefault(scene, (z, my_id))
        for my_id, scene, _p in bosses[z]:
            boss_scenes.setdefault(scene, (z, my_id))

    # Attack behaviors are parsed before the kind space is frozen because
    # spawners reference further kinds (e.g. stargazer -> iron_lung).  Iterate to
    # a fixpoint so every spawner target becomes a real kind.
    scene_cache = {}
    def scene_info(res_path):
        if res_path not in scene_cache:
            scene_cache[res_path] = {
                "table": physics.flatten_scene(resolver, res_path, {})}
        return scene_cache[res_path]

    for scene in list(elite_scenes) + list(boss_scenes):
        scene_units.setdefault(scene, UNIT_TYPE_ENEMY)

    while True:
        added = False
        for scene in list(scene_units):
            if scene_units[scene] == UNIT_TYPE_NEUTRAL:
                continue
            table = scene_info(scene)["table"]
            nodes = [table.get("AttackBehavior", {})]
            nodes += [table[k] for k in table
                      if re.match(r"States/State\d+/AttackBehavior$", k)]
            nodes += [table[k] for k in table
                      if re.match(r"(States/State\d+/)?AttackBehavior/AttackBehavior(Normal|Mutant|Meca)$", k)]
            for node in nodes:
                if behavior_code(node.get("script")) == BEH_SPAWN:
                    target = node.get("enemy_to_spawn")
                    if isinstance(target, tuple):
                        target = target[1]
                        target = target[len("preload:"):] if target.startswith("preload:") else target
                        if target not in scene_units:
                            scene_units[target] = UNIT_TYPE_ENEMY
                            added = True
            # v1.2 death spawners (bloated_spawner -> dire_junkie) reach kinds
            # no wave group lists directly.
            for d in (parse_death_spawn(resolver, table, scene) or []):
                if d["scene"] not in scene_units:
                    scene_units[d["scene"]] = UNIT_TYPE_ENEMY
                    added = True
        if not added:
            break

    # ---- enemy / neutral kinds (deterministic order) -----------------------
    # Class 0 = plain enemies (sorted), then class 1 elites, then class 2
    # bosses, so BT_KIND_CLASS is grouped and bosses are the trailing block.
    neutral_kinds = []
    plain = []
    for scene in sorted(scene_units):
        if scene_units[scene] == UNIT_TYPE_NEUTRAL:
            neutral_kinds.append(scene)
        elif scene not in elite_scenes and scene not in boss_scenes:
            plain.append(scene)
    enemy_kinds = plain + sorted(elite_scenes) + sorted(boss_scenes)
    seen = set()
    deduped = []
    for scene in enemy_kinds:
        if scene not in seen:
            seen.add(scene)
            deduped.append(scene)
    enemy_kinds = deduped

    def scene_stem(res_path):
        return os.path.basename(res_path)[:-len(".tscn")]

    # BT_KINDS must expose unique stems so extract_physics.py can resolve each
    # name back to exactly one scene file.  Neutrals are not physics kinds, so
    # two neutral stems may coincide (the two zone trees); they stay distinct by
    # BT_NEUTRAL_SCENE path.
    stems = {}
    for scene in enemy_kinds:
        stems.setdefault(scene_stem(scene), []).append(scene)
    duplicates = {k: v for k, v in stems.items() if len(v) > 1}
    if duplicates:
        raise ExtractError("duplicate enemy scene stems require a source stem map: %s"
                           % duplicates)

    kind_index = {scene: i for i, scene in enumerate(enemy_kinds)}
    kind_class = {}
    kind_zone = {}
    kind_id = {}
    for scene in enemy_kinds:
        cls, zone, kid = 0, 255, None
        if scene in elite_scenes:
            cls, zone, kid = 1, elite_scenes[scene][0], elite_scenes[scene][1]
        if scene in boss_scenes:
            cls, zone, kid = 2, boss_scenes[scene][0], boss_scenes[scene][1]
        kind_class[scene] = cls
        kind_zone[scene] = zone
        kind_id[scene] = kid
        if kid is None:
            table = scene_info(scene)["table"]
            kid = get_str(table.get(".", {}), "enemy_id", scene_stem(scene))
        kind_id[scene] = kid

    # entity_spawner.gd:151-165 culls over-cap PLAIN enemies by picking from
    # `enemies_to_remove_in_priority` when it is non-empty, else from
    # `enemies`.  That list holds every enemy whose scene sets the exported
    # Enemy.to_be_removed_in_priority (entities/units/enemies/enemy.gd:13,
    # overridden per .tscn; entity_spawner.gd:405 pushes to it on spawn).  The
    # scan is source-derived: only scenes that declare the override are 1.
    # Unit root body filter and border clamp (unit.gd:16 should_collide_with_
    # borders; enemy.tscn layer 4 / mask 132, neutral.tscn 1 / 2177), resolved
    # through scene inheritance.  Godot's CollisionObject2D defaults are 1/1.
    kind_body = {}
    for scene in enemy_kinds + neutral_kinds:
        root = scene_info(scene)["table"].get(".", {})
        kind_body[scene] = (get_int(root, "collision_layer", 1),
                            get_int(root, "collision_mask", 1),
                            1 if get_bool(root, "should_collide_with_borders", True) else 0)

    kind_prio = {}
    for scene in enemy_kinds:
        table = scene_info(scene)["table"]
        kind_prio[scene] = 1 if get_bool(table.get(".", {}),
                                        "to_be_removed_in_priority", False) else 0

    # ---- stats + attacks per enemy kind -----------------------------------
    kind_stats = {}
    kind_attack = {}
    kind_states = {}
    attack_scene = {}
    for scene in enemy_kinds + neutral_kinds:
        table = scene_info(scene)["table"]
        root = table.get(".", {})
        kind_stats[scene] = parse_stats(resolver, root.get("stats"), scene)

    kind_land_shot = {}
    kind_death_shot = {}
    kind_death_cross_shot = {}
    kind_death_delayed_shot = {}
    kind_death_delay = {}
    kind_finish_shot = {}
    kind_spawn_shot = {}
    kind_lockshot = {}
    kind_trex_rows = {}
    kind_evo_atk = {}
    kind_brachio = {}
    kind_foot = {}
    for scene in enemy_kinds:
        table = scene_info(scene)["table"]
        atk = extract_attack(resolver, attack_node(table, "AttackBehavior"), scene, scene)
        kind_attack[scene] = atk
        lpath = land_shoot_path(resolver, table)
        if lpath is not None:
            land = extract_attack(resolver, table.get(lpath, {}), scene, "%s %s" % (scene, lpath))
            if land is None or land["beh"] != BEH_SHOOT:
                raise ExtractError("%s: landShoot %s is not a ShootingAttackBehavior" % (scene, lpath))
            kind_land_shot[scene] = land
        elif atk and atk["beh"] == BEH_JUMP:
            raise ExtractError("%s: JumpAttackBehavior without a landShoot node" % scene)
        death = death_shoot_specs(resolver, table, scene)
        if death is not None:
            kind_death_shot[scene] = death["first"]
            if death["cross"] is not None:
                kind_death_cross_shot[scene] = death["cross"]
            if death["delayed"] is not None:
                kind_death_delayed_shot[scene] = death["delayed"]
                kind_death_delay[scene] = death["delay_frames"]
        kind_states[scene] = scene_states(resolver, scene, table)
        kind_finish_shot[scene] = parse_finish_shot(resolver, table, scene)
        kind_spawn_shot[scene] = parse_script_shot(
            resolver, table, scene, "_spawning_shooting_behavior",
            "if _current_state == 0:\n\t\t_spawning_shooting_behavior.shoot()")
        if kind_spawn_shot[scene] and (not kind_states[scene] or
                                      kind_states[scene][0]["attack"]["beh"] != BEH_SPAWN):
            raise ExtractError("%s: expected spawning behavior in state 0" % scene)
        kind_evo_atk[scene] = {
            "root": evo_variant_rows(resolver, table, "AttackBehavior", scene),
            "states": [evo_variant_rows(resolver, table, st["path"], scene)
                       for st in kind_states[scene]]}
        lock = extract_lockshot(resolver, table, scene,
                                [atk] + [st["attack"] for st in kind_states[scene]])
        if lock is not None:
            kind_lockshot[scene] = lock
        if atk and atk.get("proj_scene"):
            attack_scene[scene] = atk["proj_scene"]
        for st in kind_states[scene]:
            if st["attack"] and st["attack"].get("proj_scene"):
                attack_scene[scene] = st["attack"]["proj_scene"]

    # Spawner references must resolve to a known enemy kind.
    for scene in enemy_kinds:
        entries = [kind_attack[scene]] + [s["attack"] for s in kind_states[scene]]
        for ev in [kind_evo_atk[scene]["root"]] + kind_evo_atk[scene]["states"]:
            entries += ev[:2] if ev else []
        for a in entries:
            if a and a["beh"] == BEH_SPAWN and a.get("proj_scene"):
                if a["proj_scene"] not in kind_index:
                    raise ExtractError("%s: spawner enemy_to_spawn %s is not a known kind"
                                       % (scene, a["proj_scene"]))
                a["spawn_kind"] = kind_index[a["proj_scene"]]

    # ---- buffer boost + spawner death-spawn --------------------------------
    kind_boost = {}
    kind_death = {}
    for scene in enemy_kinds + neutral_kinds:
        table = scene_info(scene)["table"]
        kind_boost[scene] = parse_boost(resolver, table, scene)
        kind_death[scene] = parse_death_spawn(resolver, table, scene)
    for scene in enemy_kinds:
        for d in (kind_death.get(scene) or []):
            if d["scene"] not in kind_index:
                raise ExtractError("%s: death-spawn target %s is not a known kind"
                                   % (scene, d["scene"]))
            d["kind"] = kind_index[d["scene"]]

    # ---- self-boost, hurtbox reaction, slash sweep --------------------------
    kind_selfboost = {}
    kind_anglerfish = {}
    kind_react = {}
    for scene in enemy_kinds + neutral_kinds:
        table = scene_info(scene)["table"]
        kind_selfboost[scene] = parse_self_boost(resolver, table, scene)
        kind_anglerfish[scene] = parse_anglerfish_state(resolver, table, scene)
        kind_react[scene] = parse_react_chance(resolver, table, scene)
    kind_init_repeats = {scene: kind_init_repeat(resolver, scene) for scene in enemy_kinds}
    kind_orbits = {scene: kind_orbit(resolver, scene, scene_info(scene)["table"])
                   for scene in enemy_kinds}
    kind_scene_ready_ops = {scene: kind_scene_ready(resolver, scene, scene_info(scene)["table"])
                            for scene in enemy_kinds}

    # One sweep row per DISTINCT slash projectile scene any attack uses.  The
    # keyframe arrays are emitted once, so every row must share them (verified).
    slash_rows = []                 # list of (res_path, stem, spec)
    slash_index = {}                # res_path -> row index
    slash_keys = None
    for scene in enemy_kinds:
        entries = [kind_attack[scene]] + [s["attack"] for s in kind_states[scene]]
        for ev in [kind_evo_atk[scene]["root"]] + kind_evo_atk[scene]["states"]:
            entries += ev[:2] if ev else []
        for a in entries:
            if not a or a.get("proj_shape") not in (SHAPE_SLASH, SHAPE_SLASH2):
                continue
            res = a.get("proj_scene")
            if res is None:
                raise ExtractError("%s: slash attack without a projectile scene" % scene)
            if res in slash_index:
                continue
            spec = parse_slash_sweep(resolver, res, scene)
            if slash_keys is None:
                slash_keys = spec["keys"]
            elif spec["keys"] != slash_keys:
                raise ExtractError("%s: %s slash keyframes differ from %s; the flat "
                                   "keyframe table cannot carry both"
                                   % (scene, res, slash_rows[0][0]))
            slash_index[res] = len(slash_rows)
            slash_rows.append((res, os.path.basename(res)[:-len(".tscn")], spec))

    def sweep_of(a):
        if not a or a.get("proj_shape") not in (SHAPE_SLASH, SHAPE_SLASH2):
            return 0
        return slash_index[a["proj_scene"]]

    # Row order IS the shape-code order the sim indexes with (BT_SHAPE_SLASH = 2
    # -> row 0, BT_SHAPE_SLASH2 = 4 -> row 1), so a third slash projectile scene
    # must extend the sim's mapping explicitly instead of silently aliasing.
    slash_rows.sort(key=lambda r: 0 if "slash_projectile_2" not in r[1] else 1)
    if len(slash_rows) > 2:
        raise ExtractError("more than two slash projectile scenes: %s"
                           % [r[1] for r in slash_rows])
    slash_index = {res: i for i, (res, _lbl, _spec) in enumerate(slash_rows)}

    # Every attack row carries the sweep row its projectiles must animate with
    # (0 for everything that is not a slash).
    for scene in enemy_kinds:
        if kind_attack[scene]:
            kind_attack[scene]["proj_sweep"] = sweep_of(kind_attack[scene])
        if scene in kind_land_shot:
            kind_land_shot[scene]["proj_sweep"] = sweep_of(kind_land_shot[scene])
        if kind_spawn_shot[scene]:
            kind_spawn_shot[scene]["proj_sweep"] = sweep_of(kind_spawn_shot[scene])
        if scene in kind_death_shot:
            kind_death_shot[scene]["proj_sweep"] = sweep_of(kind_death_shot[scene])
        if scene in kind_death_cross_shot:
            kind_death_cross_shot[scene]["proj_sweep"] = sweep_of(kind_death_cross_shot[scene])
        if scene in kind_death_delayed_shot:
            kind_death_delayed_shot[scene]["proj_sweep"] = sweep_of(kind_death_delayed_shot[scene])
        if kind_finish_shot.get(scene):
            kind_finish_shot[scene]["proj_sweep"] = sweep_of(kind_finish_shot[scene])
        for row in kind_lockshot.get(scene, {}).get("rows", []):
            row["proj_sweep"] = sweep_of(row)
        extra_row = kind_lockshot.get(scene, {}).get("extra_row")
        if extra_row is not None:
            extra_row["proj_sweep"] = sweep_of(extra_row)
        change_row = kind_lockshot.get(scene, {}).get("change_row")
        if change_row is not None:
            change_row["proj_sweep"] = sweep_of(change_row)
        trex_spec = extract_trex(resolver, scene_info(scene)["table"], scene)
        if trex_spec:
            kind_trex_rows[scene] = trex_spec
            for row in trex_spec["rows"]:
                row["proj_sweep"] = sweep_of(row)
        br = extract_brachio(resolver, scene_info(scene)["table"], scene, kind_index)
        if br:
            kind_brachio[scene] = br
            for row in br["rows"]:
                row["proj_sweep"] = sweep_of(row)
        ft = extract_foot(resolver, scene_info(scene)["table"], scene)
        if ft:
            kind_foot[scene] = ft
            for row in ft["rows"]:
                row["proj_sweep"] = sweep_of(row)
        for st in kind_states[scene]:
            if st["attack"]:
                st["attack"]["proj_sweep"] = sweep_of(st["attack"])
        if kind_finish_shot.get(scene):
            kind_finish_shot[scene]["proj_sweep"] = sweep_of(kind_finish_shot[scene])
        for ev in [kind_evo_atk[scene]["root"]] + kind_evo_atk[scene]["states"]:
            for row in (ev[:2] if ev else []):
                row["proj_sweep"] = sweep_of(row)

    kind_state_changed = {s: parse_state_changed(resolver, scene_info(s)["table"], s)
                          for s in enemy_kinds}

    # ---- fresh/reuse RNG initialization ------------------------------------
    # One ordered op list per enemy kind (neutrals extend Unit, not Enemy, so
    # they have no idle member draw / `_ready` attack draw; their only init
    # draw is the shared speed jitter already covered by BT_KINDS).
    kind_init = {}
    for scene in enemy_kinds:
        table = scene_info(scene)["table"]
        kind_init[scene] = extract_kind_init(
            resolver, scene, table, kind_class[scene] != 0,
            kind_stats[scene]["speed_randomization"])

    return {
        "game_root": str(args.game_root),
        "resolver": resolver,
        "zones": zones,
        "elite_camps": elite_camps,
        "gaps": list(GAPS),
        "all_zone_groups": all_zone_groups,
        "extra_groups": extra_groups,
        "extra_group_specs": extra_group_specs,
        "enemy_kinds": enemy_kinds,
        "neutral_kinds": neutral_kinds,
        "kind_index": kind_index,
        "neutral_index": {s: i for i, s in enumerate(neutral_kinds)},
        "single_boss": [next((scene for _, scene, ref in bosses[z]
                              if get_bool(resolver.parse(ref).root_props, "force_single_boss", False)), None)
                        for z in zone_ids],
        "elite_group": parse_group(resolver, "res://zones/common/elite/group_elite.tres"),
        "endless_group": endless_group,
        "endless_unit": endless_unit,
        "kind_class": kind_class,
        "kind_zone": kind_zone,
        "kind_prio": kind_prio,
        "difficulties": difficulties,
        "hole_sets": hole_sets,
        "kind_body": kind_body,
        "kind_land_shot": kind_land_shot,
        "kind_death_shot": kind_death_shot,
        "kind_death_cross_shot": kind_death_cross_shot,
        "kind_death_delayed_shot": kind_death_delayed_shot,
        "kind_death_delay": kind_death_delay,
        "kind_lockshot": kind_lockshot,
        "kind_speed_cap": {s: parse_speed_cap(resolver, scene_info(s)["table"], s)
                           for s in enemy_kinds},
        "kind_state_speed": {s: kind_state_changed[s]["speed"] for s in enemy_kinds},
        "kind_state_lock_cd": {s: kind_state_changed[s]["lock_cd"] for s in enemy_kinds},
        "kind_state_change_cd": {s: kind_state_changed[s]["change_cd"] for s in enemy_kinds},
        "kind_state_attack_cd": {s: kind_state_changed[s]["attack_cd"] for s in enemy_kinds},
        "kind_speed_events": {s: parse_speed_events(resolver, scene_info(s)["table"], s)
                              for s in enemy_kinds},
        "kind_finish_shot": kind_finish_shot,
        "kind_spawn_shot": kind_spawn_shot,
        "kind_trex": kind_trex_rows,
        "kind_evo_atk": kind_evo_atk,
        "kind_brachio": kind_brachio,
        "kind_foot": kind_foot,
        "kind_state_timer": {s: parse_state_timer(resolver, scene_info(s)["table"], s,
                                                  kind_attack[s], len(kind_states[s]))
                             for s in enemy_kinds},
        "kind_skip_on_hurt": {s: parse_skip_on_hurt(resolver, scene_info(s)["table"], s)
                              for s in enemy_kinds},
        "kind_atk_evo": {s: 1 if is_evolution_wrapper(scene_info(s)["table"].get("AttackBehavior"))
                         else 0 for s in enemy_kinds},
        "kind_id": kind_id,
        "kind_stats": kind_stats,
        "kind_attack": kind_attack,
        "kind_states": kind_states,
        "kind_boost": kind_boost,
        "kind_death": kind_death,
        "kind_selfboost": kind_selfboost,
        "kind_anglerfish": kind_anglerfish,
        "kind_init_repeat": kind_init_repeats,
        "kind_scene_ready": kind_scene_ready_ops,
        "kind_orbits": kind_orbits,
        "kind_late_orbit": {s: kind_late_orbit(resolver, s, scene_info(s)["table"]) for s in enemy_kinds},
        "kind_orbit_mul": {s: parse_orbit_state_mul(resolver, scene_info(s)["table"], s)
                           for s in enemy_kinds},
        "kind_react": kind_react,
        "slash_rows": slash_rows,
        "slash_keys": slash_keys or [],
        "sweep_of": sweep_of,
        "kind_init": kind_init,
        "scene_stem": scene_stem,
        "elites": elites,
        "bosses": bosses,
        "elite_scenes": elite_scenes,
        "boss_scenes": boss_scenes,
    }


def _unit_rows(data, group):
    """Render a group's units and return (rows, count)."""
    rows = []
    for u in group["units"]:
        scene = u["scene"]
        if scene in data["kind_index"]:
            domain, index = 0, data["kind_index"][scene]
        elif scene in data["neutral_index"]:
            domain, index = 1, data["neutral_index"][scene]
        else:
            raise ExtractError("unit scene %s is not a known kind" % scene)
        rows.append("    { %d, %d, %d, %d, %d, %sf, %sf },  /* %s */"
                    % (domain, u["type"], index, u["min_n"], u["max_n"],
                       fmt_float(u["chance"]),
                       fmt_float(u["additional_min_distance_from_player"]),
                       data["scene_stem"](scene)))
    return rows


def emit_waves(data, out_path):
    """Emit brotato_waves.h: device-portable (BT_TABLE) numeric tables plus
    BT_HOST_ONLY name tables."""
    stem = data["scene_stem"]
    kinds = data["enemy_kinds"]
    neutrals = data["neutral_kinds"]
    nwaves = max(len(z["waves"]) for z in data["zones"])

    zone_ids = range(len(data["zones"]))
    groups = []                                  # flat BtSpawnGroup rows (dicts)
    zone_units = {z: [] for z in zone_ids}       # per-zone flat BtSpawnUnit C lines
    zone_unit_count = {z: 0 for z in zone_ids}
    zone_wave_rows = {z: [] for z in zone_ids}
    all_wave_idx = {z: [] for z in zone_ids}
    horde_idx = {z: [] for z in zone_ids}
    loot_idx = {z: [] for z in zone_ids}
    allzone_idx = {z: [] for z in zone_ids}

    def add_group(zone, g):
        gid = len(groups)
        rows = _unit_rows(data, g)
        first = zone_unit_count[zone]
        zone_units[zone].extend(rows)
        zone_unit_count[zone] += len(rows)
        groups.append({"row": g, "zone": zone, "unit_first": first,
                       "unit_count": len(rows), "id": gid})
        return gid

    for zone in data["zones"]:
        zi = zone["zone_id"]
        for wave in zone["waves"]:
            gfirst = len(groups)
            for g in wave["groups"]:
                add_group(zi, g)
            if wave["conditional"]:
                cfirst = len(groups)
                for g in wave["conditional"]:
                    add_group(zi, g)
            else:
                cfirst = 0
            zone_wave_rows[zi].append((wave["duration"], wave["max_enemies"],
                                       gfirst, len(wave["groups"]), cfirst,
                                       len(wave["conditional"]),
                                       1 if wave["spawn_holes"] else 0))
        all_wave_idx[zi] = [add_group(zi, g) for g in zone["all_waves"]]
        horde_idx[zi] = [add_group(zi, g) for g in zone["hordes"]]
        loot_idx[zi] = [add_group(zi, g) for g in zone["loot"]]
        # DLC groups_in_all_zones spawn in EVERY zone: one copy per zone so the
        # per-zone unit spans stay valid.
        allzone_idx[zi] = [add_group(zi, g) for g in data["all_zone_groups"]]

    # Item-granted extra groups (ExtraEnemyEffect).  Emitted AFTER every zone
    # group so all existing BT_GROUPS indices stay frozen; one copy per zone
    # (like the DLC all-zone groups) keeps each copy's unit span valid inside
    # that zone's BtSpawnUnit slice.
    item_extra_idx = {}
    for ordinal, g in enumerate(data["extra_groups"]):
        item_extra_idx[ordinal] = {z: add_group(z, g) for z in zone_ids}

    unit_lines = []
    unit_off = []
    for z in zone_ids:
        unit_off.append(len(unit_lines))
        unit_lines += zone_units[z]

    L = []
    L.append("/* Generated by ocean/brotato/extract_gameplay.py from the decompiled")
    L.append(" * Brotato project (v1.2).  Zones follow zone_service.tscn my_id order")
    L.append(" * (%s).  Every row is source-derived;"
             % ", ".join("%d = %s" % (z["zone_id"], z["res_path"]) for z in data["zones"]))
    L.append(" * rerunning the generator reproduces this file byte-for-byte.")
    L.append(" *")
    L.append(" * DEVICE PORTABILITY: numeric tables use BT_TABLE (static const on the")
    L.append(" * host, constant/device storage on MSL/nvcc).  Every string/pointer")
    L.append(" * lives in a BT_HOST_ONLY(...) table, which the device prelude expands")
    L.append(" * away -- so CUDA/MSL translation units contain no names and no")
    L.append(" * pointers.  Per-zone unit rosters are flattened into BT_ZONE_UNITS_ALL")
    L.append(" * + BT_ZONE_UNITS_OFF (index via BT_ZONE_UNIT(zone, i) in")
    L.append(" * brotato_state.h); the host also gets the legacy pointer array")
    L.append(" * BT_ZONE_UNITS[BT_ZONES] under BT_HOST_ONLY.")
    L.append(" */")
    L.append("#ifndef BROTATO_WAVES_H")
    L.append("#define BROTATO_WAVES_H")
    L.append("#include \"brotato_rng.h\"   /* BT_TABLE / BT_HOST_ONLY */")
    L.append("")
    L.append("#define BT_ZONES %d" % len(data["zones"]))
    L.append("#define BT_WAVES_MAX %d" % nwaves)
    L.append("")

    # ---- unit kind stats ---------------------------------------------------
    L.append("/* Enemy/elite/boss kind stats (entities/units/unit/stats.gd).")
    L.append(" * speed_rand is the ABSOLUTE speed jitter (unit.gd:81 adds")
    L.append(" * rand_range(-r, +r) to stats.speed -- it is not a percentage). */")
    L.append("typedef struct {")
    L.append("    double hp, hp_grow;             /* health, health_increase_each_wave */")
    L.append("    float speed;                   /* stats.speed (absolute units/s) */")
    L.append("    unsigned short speed_rand;     /* stats.speed_randomization (absolute) */")
    L.append("    double dmg, dmg_grow;           /* damage, damage_increase_each_wave */")
    L.append("    float attack_cd;               /* stats.attack_cd (frames) */")
    L.append("    unsigned short value;          /* material value per kill */")
    L.append("    unsigned short gold_spread;    /* extra material spread */")
    L.append("    float knockback_res;           /* knockback_resistance (0..1 factor) */")
    L.append("    double base_drop_chance, item_drop_chance;")
    L.append("    float armor, armor_grow;       /* armor, armor_increase_each_wave */")
    L.append("    unsigned char can_drop_consumables, always_drop_consumables;")
    L.append("    unsigned char min_tier, max_tier; /* consumable tier bounds */")
    L.append("} BtUnitKind;")
    L.append("")
    L.append("#define BT_NKINDS %d" % len(kinds))
    L.append("BT_TABLE BtUnitKind BT_KINDS[BT_NKINDS] = {")
    for scene in kinds:
        s = data["kind_stats"][scene]
        L.append("    { %s, %s, %sf, %d, %s, %s, %sf, %d, %d, %sf, %s, %s, %sf, %sf, %d, %d, %d, %d },  /* %s */"
                 % (fmt_float(s["health"]), fmt_float(s["health_increase_each_wave"]),
                    fmt_float(s["speed"]), s["speed_randomization"],
                    fmt_float(s["damage"]), fmt_float(s["damage_increase_each_wave"]),
                    fmt_float(s["attack_cd"]), s["value"], s["gold_spread"],
                    fmt_float(s["knockback_resistance"]),
                    repr(float(s["base_drop_chance"])), repr(float(s["item_drop_chance"])),
                    fmt_float(s["armor"]), fmt_float(s["armor_increase_each_wave"]),
                    1 if s["can_drop_consumables"] else 0,
                    1 if s["always_drop_consumables"] else 0,
                    s["min_consumable_tier"], s["max_consumable_tier"], stem(scene)))
    L.append("};")
    L.append("")
    L.append("/* class: 0 = enemy, 1 = elite, 2 = boss;  zone: 0/1 or 255 = any */")
    L.append("#define BT_KIND_CLASS_N BT_NKINDS")
    L.append("BT_TABLE unsigned char BT_KIND_CLASS[BT_KIND_CLASS_N] = {")
    L.append("    " + ", ".join(str(data["kind_class"][s]) for s in kinds))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_ZONE[BT_NKINDS] = {")
    L.append("    " + ", ".join(str(data["kind_zone"][s]) for s in kinds))
    L.append("};")
    L.append("/* Enemy.to_be_removed_in_priority (entities/units/enemies/enemy.gd:13,")
    L.append(" * overridden per .tscn: baby_alien/chaser/fin_alien/helmet_alien + the DLC")
    L.append(" * lobster/plankton/shrimp).  1 = the kind joins")
    L.append(" * entity_spawner.enemies_to_remove_in_priority on spawn (:405), the list")
    L.append(" * the over-cap cull draws from first (:151-165). */")
    L.append("#define BT_KIND_PRIORITY_REMOVE_N BT_NKINDS")
    L.append("BT_TABLE unsigned char BT_KIND_PRIORITY_REMOVE[BT_KIND_PRIORITY_REMOVE_N] = {")
    L.append("    " + ", ".join(str(data["kind_prio"][s]) for s in kinds))
    L.append("};")
    L.append("/* 1 = the root AttackBehavior is a DetectEvolutionAttackBehavior: a fresh unit")
    L.append(" * runs force_evolution on its first frame, so the chosen variant ticks from the")
    L.append(" * second (detect_evolution_attack_behavior.gd:11-14). */")
    L.append("BT_TABLE unsigned char BT_KIND_ATK_EVO[BT_NKINDS] = {")
    L.append("    " + ", ".join(str(data["kind_atk_evo"][s]) for s in kinds))
    L.append("};")
    L.append("/* 1 = the root script replaces Enemy._on_hurt (enemy.gd:364-386) without the")
    L.append(" * base call: remove_speed and the on-hit slows never touch the kind. */")
    L.append("BT_TABLE unsigned char BT_KIND_SKIP_ON_HURT[BT_NKINDS] = {")
    L.append("    " + ", ".join(str(data["kind_skip_on_hurt"][s]) for s in kinds))
    L.append("};")
    L.append("/* baby_trex.gd _get_capped_speed: speed + bonus_speed is capped at this")
    L.append(" * fraction of the player's get_move_speed(); 0 = uncapped. */")
    L.append("BT_TABLE float BT_KIND_SPEED_CAP[BT_NKINDS] = {")
    L.append("    " + ", ".join(fmt_float(data["kind_speed_cap"][s]) + "f" for s in kinds))
    L.append("};")
    L.append("/* Unit root collision_layer / collision_mask and should_collide_with_borders")
    L.append(" * (unit.gd:16, _integrate_forces:219-226 clamps to the zone rect only when set). */")
    L.append("BT_TABLE unsigned int BT_KIND_BODY_LAYER[BT_NKINDS] = {")
    L.append("    " + ", ".join("%du" % data["kind_body"][s][0] for s in kinds))
    L.append("};")
    L.append("BT_TABLE unsigned int BT_KIND_BODY_MASK[BT_NKINDS] = {")
    L.append("    " + ", ".join("%du" % data["kind_body"][s][1] for s in kinds))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_BORDER_CLAMP[BT_NKINDS] = {")
    L.append("    " + ", ".join(str(data["kind_body"][s][2]) for s in kinds))
    L.append("};")
    L.append("/* Standalone absolute speed jitter (== BT_KINDS[].speed_rand); not a pct. */")
    L.append("#define BT_SPEED_RAND_N BT_NKINDS")
    L.append("BT_TABLE unsigned short BT_SPEED_RAND[BT_SPEED_RAND_N] = {")
    L.append("    " + ", ".join(str(data["kind_stats"][s]["speed_randomization"])
                              for s in kinds))
    L.append("};")
    L.append("")
    L.append("/* Host-only name tables (dropped on device builds), aligned with BT_KINDS.")
    L.append(" * BT_KIND_NAME is the scene stem (also the extract_physics.py lookup key);")
    L.append(" * BT_KIND_ID is the source enemy_id / elite / boss id. */")
    L.append("BT_HOST_ONLY(static const char* const BT_KIND_NAME[BT_NKINDS] = {")
    L.append("    " + ", ".join('"%s"' % stem(s) for s in kinds))
    L.append("};)")
    L.append("BT_HOST_ONLY(static const char* const BT_KIND_ID[BT_NKINDS] = {")
    L.append("    " + ", ".join('"%s"' % data["kind_id"][s] for s in kinds))
    L.append("};)")
    L.append("BT_HOST_ONLY(static const char* const BT_KIND_SCENE[BT_NKINDS] = {")
    L.append("    " + ", ".join('"%s"' % s for s in kinds))
    L.append("};)")
    L.append("")

    # ---- buffer boost (buffer.gd / buffer.tscn) ---------------------------
    L.append("/* Buffer-style boost (entities/units/enemies/buffer/buffer.gd).")
    L.append(" * Zero rows (radius 0) mean the kind has no BoostZone and never boosts.")
    L.append(" * Radius is the BoostZone/BoostCollision CircleShape2D; *_pct are the")
    L.append(" * effect percentage values applied on boost. */")
    L.append("typedef struct {")
    L.append("    float radius;            /* BoostZone collision radius (0 = none) */")
    L.append("    float initial_cd;        /* BoostTimer wait_time (s) */")
    L.append("    float cooldown;          /* boost_cooldown (s) */")
    L.append("    unsigned char nb_at_once;/* nb_entities_boosted_at_once */")
    L.append("    float hp_pct, dmg_pct, speed_pct;               /* enemy boosts */")
    L.append("    float player_hp_pct, player_speed_pct, player_attack_speed_pct;")
    L.append("    float structure_range_pct, structure_damage_pct,")
    L.append("          structure_attack_speed_pct;")
    L.append("} BtBoost;")
    L.append("#define BT_NBOOST BT_NKINDS")
    L.append("BT_TABLE BtBoost BT_KIND_BOOST[BT_NBOOST] = {")
    for scene in kinds:
        b = data["kind_boost"].get(scene)
        if b is None:
            b = {"radius": 0.0, "initial_cd": 0.0, "cooldown": 0.0, "nb_at_once": 0,
                 "hp_pct": 0.0, "dmg_pct": 0.0, "speed_pct": 0.0,
                 "player_hp_pct": 0.0, "player_speed_pct": 0.0,
                 "player_attack_speed_pct": 0.0, "structure_range_pct": 0.0,
                 "structure_damage_pct": 0.0, "structure_attack_speed_pct": 0.0}
        L.append("    { %sf, %sf, %sf, %d, %sf, %sf, %sf, %sf, %sf, %sf, %sf, %sf, %sf },  /* %s */"
                 % (fmt_float(b["radius"]), fmt_float(b["initial_cd"]),
                    fmt_float(b["cooldown"]), _check(b["nb_at_once"], "u8", scene + ".nb_at_once"),
                    fmt_float(b["hp_pct"]), fmt_float(b["dmg_pct"]), fmt_float(b["speed_pct"]),
                    fmt_float(b["player_hp_pct"]), fmt_float(b["player_speed_pct"]),
                    fmt_float(b["player_attack_speed_pct"]), fmt_float(b["structure_range_pct"]),
                    fmt_float(b["structure_damage_pct"]), fmt_float(b["structure_attack_speed_pct"]),
                    stem(scene)))
    L.append("};")
    L.append("")
    L.append("/* Spawner death-spawn (unit die(): spawn children of KIND within")
    L.append(" * RADIUS arena units).  ND entries = number of death-spawn emits; a")
    L.append(" * KIND of -1 marks an unused slot.  Counts are the scripts' loop bounds;")
    L.append(" * blobfish's first count is the script default (4) -- it is modified at")
    L.append(" * runtime by weapon type / number_of_enemies, which the table cannot hold. */")
    max_death = max((len(data["kind_death"].get(s) or []) for s in kinds), default=0)
    L.append("#define BT_MAX_DEATH_SPAWNS %d" % max(1, max_death))
    def _death_rows(field, ctype, default, where):
        rows = []
        for s in kinds:
            ds = data["kind_death"].get(s) or []
            vals = [ds[i][field] if i < len(ds) else default
                    for i in range(BT_MAX_DEATH_LOCAL)]
            rows.append("    { %s },  /* %s */" % (
                ", ".join(str(_check(v, ctype, where % (s,))) for v in vals), stem(s)))
        return rows
    BT_MAX_DEATH_LOCAL = max(1, max_death)
    L.append("BT_TABLE short BT_KIND_DEATH_SPAWN_KIND[BT_NKINDS][BT_MAX_DEATH_SPAWNS] = {")
    L.extend(_death_rows("kind", "s16", -1, "%s.death_kind"))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_NDEATH_SPAWNS[BT_NKINDS] = {")
    L.append("    " + ", ".join(str(len(data["kind_death"].get(s) or [])) for s in kinds))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_DEATH_SPAWN_NB[BT_NKINDS][BT_MAX_DEATH_SPAWNS] = {")
    L.extend(_death_rows("count", "u8", 0, "%s.death_nb"))
    L.append("};")
    L.append("BT_TABLE float BT_KIND_DEATH_SPAWN_RADIUS[BT_NKINDS][BT_MAX_DEATH_SPAWNS] = {")
    for s in kinds:
        ds = data["kind_death"].get(s) or []
        vals = [fmt_float(ds[i]["radius"]) + "f" if i < len(ds) else "0.0f"
                for i in range(BT_MAX_DEATH_LOCAL)]
        L.append("    { %s },  /* %s */" % (", ".join(vals), stem(s)))
    L.append("};")
    L.append("")

    # ---- Pursuer self-boost (pursuer.gd:28-73,94-99) ----------------------
    L.append("/* Pursuer self-boost (entities/units/enemies/pursuer/pursuer.gd).")
    L.append(" * Rows cover scenes whose root script is Pursuer or a Pursuer subclass;")
    L.append(" * a kind with max_boosts 0 has no self-boost timer.")
    L.append(" * no BoostTimer.  cooldown/initial_cd are seconds, speed is the flat")
    L.append(" * bonus_speed added per boost, dmg_pct the percent modifier")
    L.append(" * reset_damage_stat receives as damage_on_boost * nb_times_boosted,")
    L.append(" * reset_on_hit is reset_nb_times_boosted_on_hit.  initial_cd is the")
    L.append(" * BoostTimer's scene wait_time (autostart calls start() at the child's")
    L.append(" * _ready, before the root script sets wait_time = boost_cooldown, and")
    L.append(" * set_wait_time never touches time_left), cooldown the value every")
    L.append(" * later reload uses.  pursuer.gd's size_on_boost /")
    L.append(" * change_movement_behavior_after_x_boosts branches are NOT modelled:")
    L.append(" * the campaign pursuer sets size 0 and change -1 (inert); only the DLC")
    L.append(" * viperfish sets them, and the shared core has no per-slot geometry")
    L.append(" * scale or alternate MovementBehavior node. */")
    L.append("typedef struct {")
    L.append("    float cooldown;            /* boost_cooldown (s) */")
    L.append("    float initial_cd;          /* BoostTimer wait_time at autostart (s) */")
    L.append("    float speed;               /* speed_on_boost (flat bonus_speed) */")
    L.append("    unsigned char max_boosts;  /* max_boosts (0 = no BoostTimer) */")
    L.append("    unsigned char dmg_pct;     /* damage_on_boost (percent per boost) */")
    L.append("    unsigned char reset_on_hit;/* reset_nb_times_boosted_on_hit */")
    L.append("    float size;                /* size_on_boost: +0.25*size per boost to")
    L.append("                                * every Collision/Hurtbox/Hitbox shape scale */")
    L.append("    short change_after;        /* change_movement_behavior_after_x_boosts (-1 none) */")
    L.append("    float bonus_on_change;     /* bonus_speed_on_change_movement_behavior (flat) */")
    L.append("} BtSelfBoost;")
    L.append("/* Fresh-spawn draws outside the op list (brotato_core.h")
    L.append(" * bt_enemy_init_scene_extra).  BT_KIND_INIT_REPEAT = root `script`")
    L.append(" * overrides above enemy.tscn; BT_KIND_SCENE_READY rows are { op, a, b }:")
    L.append(" * op 0 = one global rand_range(a, b), op 1 = one get_rand_element over an")
    L.append(" * a-element array, listed per kind in bottom-up `_ready` order. */")
    L.append("BT_TABLE unsigned char BT_KIND_INIT_REPEAT[BT_NKINDS] = {")
    for scene in kinds:
        L.append("    %d,  /* %s */" % (_check(data["kind_init_repeat"][scene], "u8",
                                                scene + ".init_repeat"), stem(scene)))
    L.append("};")
    ready_rows = []
    ready_first = []
    for scene in kinds:
        ready_first.append(len(ready_rows))
        ready_rows.extend((scene, op) for op in data["kind_scene_ready"][scene])
    L.append("#define BT_NKIND_SCENE_READY %d" % max(1, len(ready_rows)))
    L.append("/* column 3: the pivot ordinal a pick sets (BT_PIVOT_ALL every pivot, -1 none) */")
    L.append("#define BT_PIVOT_ALL %d" % PIVOT_ALL)
    L.append("BT_TABLE float BT_KIND_SCENE_READY[BT_NKIND_SCENE_READY][4] = {")
    for scene, op in ready_rows:
        L.append("    { %d.0f, %sf, %sf, %d.0f },  /* %s %s */"
                 % (op["op"], fmt_float(op["a"]), fmt_float(op["b"]), op["pivot"], stem(scene), op["path"]))
    if not ready_rows:
        L.append("    { 0.0f, 0.0f, 0.0f, -1.0f },")
    L.append("};")
    # ---- orbiting bullets ---------------------------------------------------
    piv_rows, bul_rows, orb_first, orb_n = [], [], [], []
    for scene in kinds:
        orb_first.append(len(piv_rows))
        orb_n.append(len(data["kind_orbits"][scene]))
        for piv in data["kind_orbits"][scene]:
            piv_rows.append((scene, piv, len(bul_rows)))
            bul_rows.extend((scene, b) for b in piv["bullets"])
    late_spec, late_ops = [], []
    for scene in kinds:
        lo = data["kind_late_orbit"][scene]
        if lo is None:
            late_spec.append(None)
            continue
        first_piv, first_op = len(piv_rows), len(late_ops)
        for piv in lo["pivots"]:
            piv_rows.append((scene, piv, len(bul_rows)))
            bul_rows.extend((scene, b) for b in piv["bullets"])
        late_ops.extend((scene, op) for op in lo["ops"])
        late_spec.append((lo["state"], first_piv, len(lo["pivots"]), first_op, len(lo["ops"])))
        mul = data["kind_orbit_mul"][scene]
        if any(m != 1.0 for m in mul) and len(data["kind_orbits"][scene]) != 1:
            raise ExtractError("%s: pivot.rotation_speed without exactly one pivot" % scene)
    max_piv = max([1] + orb_n)
    L.append("/* pivot.gd Pivots (root children) and their EnemyProjectileRotating bullets:")
    L.append(" * pivot { offset x, y, rotation_speed, start_rotation (deg), first bullet, n };")
    L.append(" * bullet { target distance, radial speed, damage, damage_increase_each_wave,")
    L.append(" * hitbox radius }. */")
    L.append("#define BT_MAX_PIVOTS %d" % max_piv)
    L.append("#define BT_NORBIT_PIVOTS %d" % max(1, len(piv_rows)))
    L.append("#define BT_NORBIT_BULLETS %d" % max(1, len(bul_rows)))
    L.append("typedef struct { float x, y, speed, start_deg; unsigned short first, n; } BtOrbitPivot;")
    L.append("typedef struct { float dist, speed, damage, inc, radius; } BtOrbitBullet;")
    L.append("BT_TABLE BtOrbitPivot BT_ORBIT_PIVOTS[BT_NORBIT_PIVOTS] = {")
    for scene, piv, first in piv_rows:
        L.append("    { %sf, %sf, %sf, %sf, %d, %d },  /* %s %s */"
                 % (fmt_float(piv["x"]), fmt_float(piv["y"]), fmt_float(piv["speed"]),
                    fmt_float(piv["start"]), first, len(piv["bullets"]), stem(scene), piv["path"]))
    if not piv_rows:
        L.append("    { 0.0f, 0.0f, 0.0f, 0.0f, 0, 0 },")
    L.append("};")
    L.append("BT_TABLE BtOrbitBullet BT_ORBIT_BULLETS[BT_NORBIT_BULLETS] = {")
    for scene, b in bul_rows:
        L.append("    { %sf, %sf, %sf, %sf, %sf },  /* %s */"
                 % (fmt_float(b["dist"]), fmt_float(b["speed"]), fmt_float(b["damage"]),
                    fmt_float(b["inc"]), fmt_float(b["radius"]), stem(scene)))
    if not bul_rows:
        L.append("    { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f },")
    L.append("};")
    L.append("BT_TABLE unsigned short BT_KIND_ORBIT_FIRST[BT_NKINDS] = { %s };"
             % ", ".join(str(v) for v in orb_first))
    L.append("BT_TABLE unsigned char BT_KIND_ORBIT_N[BT_NKINDS] = { %s };"
             % ", ".join(str(v) for v in orb_n))
    L.append("/* The pivots scene on_state_changed(state) instances: its pivots in")
    L.append(" * BT_ORBIT_PIVOTS and its _ready draws (BT_KIND_SCENE_READY's row form). */")
    L.append("typedef struct { signed char state; unsigned short first, n, first_op, n_ops; } BtLateOrbit;")
    L.append("#define BT_NLATE_ORBIT_OPS %d" % max(1, len(late_ops)))
    L.append("BT_TABLE float BT_LATE_ORBIT_OPS[BT_NLATE_ORBIT_OPS][4] = {")
    for scene, op in late_ops:
        L.append("    { %d.0f, %sf, %sf, %d.0f },  /* %s %s */"
                 % (op["op"], fmt_float(op["a"]), fmt_float(op["b"]), op["pivot"], stem(scene), op["path"]))
    if not late_ops:
        L.append("    { 0.0f, 0.0f, 0.0f, -1.0f },")
    L.append("};")
    L.append("BT_TABLE BtLateOrbit BT_KIND_LATE_ORBIT[BT_NKINDS] = {")
    for scene, spec in zip(kinds, late_spec):
        if spec is None:
            L.append("    { -1, 0, 0, 0, 0 },  /* %s */" % stem(scene))
        else:
            L.append("    { %d, %d, %d, %d, %d },  /* %s */" % (spec + (stem(scene),)))
    L.append("};")
    L.append("/* on_state_changed(n): rotation_speed *= this (predator.gd:10-13) */")
    L.append("BT_TABLE float BT_KIND_ORBIT_MUL[BT_NKINDS][8] = {")
    for scene in kinds:
        L.append("    { %s },  /* %s */" % (", ".join("%sf" % fmt_float(m) for m in data["kind_orbit_mul"][scene]),
                                         stem(scene)))
    L.append("};")
    L.append("BT_TABLE unsigned short BT_KIND_SCENE_READY_FIRST[BT_NKINDS] = {")
    L.append("    %s" % ", ".join(str(_check(v, "u16", "scene_ready_first")) for v in ready_first))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_SCENE_READY_N[BT_NKINDS] = {")
    L.append("    %s" % ", ".join(str(_check(len(data["kind_scene_ready"][scene]), "u8",
                                                 scene + ".scene_ready_n")) for scene in kinds))
    L.append("};")
    L.append("")
    L.append("#define BT_NSELFBOOST BT_NKINDS")
    L.append("BT_TABLE BtSelfBoost BT_KIND_SELFBOOST[BT_NSELFBOOST] = {")
    for scene in kinds:
        b = data["kind_selfboost"].get(scene)
        if b is None:
            b = {"cooldown": 0.0, "initial_cd": 0.0, "speed": 0.0,
                 "max_boosts": 0, "dmg_pct": 0, "reset_on_hit": 0,
                 "size": 0.0, "change_after": -1, "bonus_on_change": 0.0}
        L.append("    { %sf, %sf, %sf, %d, %d, %d, %sf, %d, %sf },  /* %s */"
                 % (fmt_float(b["cooldown"]), fmt_float(b["initial_cd"]),
                    fmt_float(b["speed"]),
                    _check(b["max_boosts"], "u8", scene + ".max_boosts"),
                    _check(b["dmg_pct"], "u8", scene + ".damage_on_boost"),
                    _check(b["reset_on_hit"], "u8", scene + ".reset_on_hit"),
                    fmt_float(b["size"]),
                    _check(b["change_after"], "s16", scene + ".change_after"),
                    fmt_float(b["bonus_on_change"]),
                    stem(scene)))
    L.append("};")
    L.append("")
    L.append("/* Anglerfish Pursuer subclass state machine.  Constants and attack")
    L.append(" * parameters are extracted from the root script and scene exports.")
    L.append(" * Durations are emitted in physics frames because the core advances")
    L.append(" * Godot timers once per 60 Hz physics callback. */")
    L.append("typedef struct {")
    L.append("    float boost_cd, delay_frames;")
    L.append("    float recovering_frames, deciding_frames;")
    L.append("    float charge_speed_mul, charge_duration_divisor, max_range_mul;")
    L.append("    float initial_max_range, initial_charge_duration, initial_charge_speed;")
    L.append("    float detect_speed;")
    L.append("    unsigned char enabled;")
    L.append("} BtAnglerfish;")
    L.append("BT_TABLE BtAnglerfish BT_KIND_ANGLERFISH[BT_NKINDS] = {")
    for scene in kinds:
        a = data["kind_anglerfish"].get(scene)
        if a is None:
            L.append("    { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0 },  /* %s */" % stem(scene))
            continue
        L.append("    { %sf, %sf, %sf, %sf, %sf, %sf, %sf, %sf, %sf, %sf, %sf, 1 },  /* %s */" % (
            fmt_float(a["boost_cd"]), fmt_float(a["delay_frames"]),
            fmt_float(a["recover_seconds"] * 60.0), fmt_float(a["deciding_seconds"] * 60.0),
            fmt_float(a["charge_speed_mul"]), fmt_float(a["charge_duration_divisor"]),
            fmt_float(a["max_range_mul"]), fmt_float(a["initial_max_range"]),
            fmt_float(a["initial_charge_duration"]), fmt_float(a["initial_charge_speed"]),
            fmt_float(a["detect_speed"]), stem(scene)))
    L.append("};")
    L.append("")
    L.append("/* Hurtbox-entry reaction chance (fly.gd:3,6-11 + fly.tscn:24): on a")
    L.append(" * RangedWeapon / shooting-Pet hitbox entering the Hurtbox, Utils.")
    L.append(" * get_chance_success(proj_chance) draws once on the global stream")
    L.append(" * (brotato_core.h bt_chance: chance 0 draws nothing) and a success")
    L.append(" * call_deferred()s the attack behavior's shoot().  0 = the kind has")
    L.append(" * no such reaction. */")
    L.append("BT_TABLE float BT_KIND_PROJ_CHANCE[BT_NKINDS] = {")
    rows = []
    for scene in kinds:
        c = data["kind_react"].get(scene)
        rows.append("%sf" % fmt_float(0.0 if c is None else c))
    L.append("    " + ", ".join(rows))
    L.append("};")
    L.append("")

    # ---- fresh/reuse RNG initialization -----------------------------------
    # Every row is one source `rand_range(lo, hi)` the fresh or the reuse spawn
    # branch runs (see extract_kind_init above).  `lo_ref`/`hi_ref` name an
    # earlier row of the SAME sequence whose stored value is the bound (used by
    # follow_rand_pos: `_distance_from_player = Vector2(rand_range(-_actual,
    # _actual), ...)`); 0xFFFF means the `lo`/`hi` literal is the bound.
    init_rows = []                 # (sequence, kind scene, op)
    init_fresh = {s: data["kind_init"][s]["fresh"] for s in kinds}
    init_reuse = {s: data["kind_init"][s]["reuse"] for s in kinds}
    for s in kinds:
        init_rows.extend(("fresh", s, op) for op in init_fresh[s])
    for s in kinds:
        init_rows.extend(("reuse", s, op) for op in init_reuse[s])

    def _init_row(idx, seq, s, op):
        def ref(value):
            return BT_INIT_NO_REF if value is None else idx + value
        lo_low, lo_high = _f64_words(op["lo"])
        hi_low, hi_high = _f64_words(op["hi"])
        add_low, add_high = _f64_words(op["add"])
        return ("    { %d, %d, %d, %d, %d, %d, %d, %d, %d, %d,"
                " %s, %s, %s, %s, %s, %s },"
                "  /* %s %s %s */" % (
                    op["op"], op["phase"], op["site"], op["dest"], op["behavior"],
                    op["state"], op["flags"], op["cond"], ref(op["lo_ref"]),
                    ref(op["hi_ref"]),
                    fmt_u32(lo_low), fmt_u32(lo_high), fmt_u32(hi_low),
                    fmt_u32(hi_high), fmt_u32(add_low), fmt_u32(add_high),
                    stem(s), _INIT_SITE_NAMES[op["site"]],
                    _INIT_DEST_NAMES[op["dest"]]))

    L.append("/* Fresh-vs-reuse RNG initialization (entity_spawner.gd:346-420).")
    L.append(" * A fresh node runs scene.instance() member initializers, the")
    L.append(" * `_ready` callbacks and init(); a pooled node only runs respawn().")
    L.append(" * Both branches draw on the GLOBAL GDScript `rand_range` stream, so")
    L.append(" * a spawn MUST replay exactly the sequence its branch took.")
    L.append(" *")
    L.append(" * PRECISION: `rand_range(a, b)` is Math::random((double)a,(double)b)")
    L.append(" * and the pinned build stores Variant REAL as a double, so every")
    L.append(" * bound here is binary64 and no result is narrowed (brotato_rng.h).")
    L.append(" * MSL has no native double, so lo/hi/add are carried as their exact")
    L.append(" * IEEE-754 binary64 bit patterns, low 32-bit word first: lo_low/")
    L.append(" * lo_high, hi_low/hi_high, add_low/add_high.  A float literal would")
    L.append(" * round a bound such as 2*PI or 0.1 and change the draw.")
    L.append(" * A row evaluates as:  v = lo + randd() * (hi - lo);  v += add;")
    L.append(" * all in FP64, with `lo`/`hi` the real source arguments and `add` the")
    L.append(" * base the source adds afterwards (`_actual = range_around_player +")
    L.append(" * rand_range(-rr, rr)` draws, then adds), which keeps the source's")
    L.append(" * FP64 rounding order.  BT_INITFLAG_ADD marks a row that adds a base")
    L.append(" * AFTER the draw -- set even when that base is 0, so the replay never")
    L.append(" * reorders the arithmetic or loses a -0.0; a row without the flag IS")
    L.append(" * the drawn value.  A row whose lo_ref/hi_ref name an earlier row uses")
    L.append(" * that row's retained per-instance value bits, not the lo/hi literal.")
    L.append(" * NOTE for the replay API: bt_rf64_range() takes binary32 bounds, so")
    L.append(" * the binary64 bit-word global rand_range (bt_rng_global_range_bits),")
    L.append(" * bt_rng_f64_add_bits and bt_rng_f64_trunc_bits are required here.")
    L.append(" *")
    L.append(" * BT_KIND_INIT_FRESH_* spans a kind's fresh sequence, BT_KIND_INIT_REUSE_*")
    L.append(" * its reuse sequence; both index BT_ENEMY_INIT_OPS in order.  Phase says")
    L.append(" * which branch owns the row (BT_INIT_PHASE_BOTH is the speed jitter,")
    L.append(" * re-rolled on both).  dest names the member the drawn value initializes")
    L.append(" * (see BT_INITDEST_*): MOV_ACTUAL/SPEED_RAND are int-typed in the source")
    L.append(" * (`var _actual: int`, `... as int`), so store the truncated integer and")
    L.append(" * reuse it for a later row's referenced bound (BT_INITFLAG_TRUNC).")
    L.append(" * A row with BT_INITFLAG_COND_SHOTS draws only when the instance's")
    L.append(" * `_shots_taken` already reached `cond` (shooting/charging get_cd's")
    L.append(" * long-cooldown branch returns `long_cooldown` without a draw).")
    L.append(" *")
    L.append(" * Kinds whose BT_KIND_CLASS is elite/boss are never pooled")
    L.append(" * (boss.gd:81-83 queue_free; Boss.respawn asserts), so their reuse")
    L.append(" * span is empty.  Neutrals extend Unit, not Enemy: no idle member draw")
    L.append(" * and no `_ready` attack draw -- their only init draw is the shared")
    L.append(" * speed jitter already replayed for BT_KINDS. */")
    L.append("#define BT_INIT_OP_RANGE 1")
    L.append("#define BT_INIT_PHASE_FRESH 0  /* scene.instance()/_ready/init only */")
    L.append("#define BT_INIT_PHASE_REUSE 1  /* respawn()/reset() only (pooled) */")
    L.append("#define BT_INIT_PHASE_BOTH  2  /* Unit speed jitter: both branches */")
    L.append("#define BT_INITSITE_MEMBER    0  /* enemy.gd:25 member initializer */")
    L.append("#define BT_INITSITE_MOV_READY 1  /* MovementBehavior._ready */")
    L.append("#define BT_INITSITE_MOV_INIT  2  /* MovementBehavior.init */")
    L.append("#define BT_INITSITE_ATK_READY 3  /* AttackBehavior._ready get_cd() */")
    L.append("#define BT_INITSITE_ATK_RESET 4  /* AttackBehavior.reset get_cd() */")
    L.append("#define BT_INITSITE_SPEED     5  /* Unit.init/respawn speed jitter */")
    L.append("#define BT_INITDEST_IDLE_PLAYBACK   0  /* _idle_playback_speed (float) */")
    L.append("#define BT_INITDEST_SPEED_RAND      1  /* _speed_rand_value (int) */")
    L.append("#define BT_INITDEST_ATK_CD          2  /* _current_cd, frames (float) */")
    L.append("#define BT_INITDEST_MOV_ACTUAL      3  /* `_actual` (int) */")
    L.append("#define BT_INITDEST_MOV_ACTUAL_RANGE 4 /* `_actual_target_range` (float) */")
    L.append("#define BT_INITDEST_MOV_PHASE       5  /* patrol `_phase` (float) */")
    L.append("#define BT_INITDEST_MOV_DIST_X      6  /* follow_rand `_distance.x` */")
    L.append("#define BT_INITDEST_MOV_DIST_Y      7  /* follow_rand `_distance.y` */")
    L.append("#define BT_INITDEST_ATK_CD_MUTANT   8  /* evolution Mutant variant _current_cd */")
    L.append("#define BT_INITDEST_ATK_CD_MECA     9  /* evolution Meca variant _current_cd */")
    L.append("#define BT_INITDEST_DISCARD        10  /* drawn by a node the core does not run */")
    L.append("#define BT_INITBEH_UNIT                255")
    L.append("#define BT_INITBEH_MOV_BASE              0")
    L.append("#define BT_INITBEH_MOV_STAY_IN_RANGE     1")
    L.append("#define BT_INITBEH_MOV_FOLLOW_RAND_AROUND 2")
    L.append("#define BT_INITBEH_MOV_PATROL_AROUND_MAP 3")
    L.append("#define BT_INITBEH_MOV_PATROL_EDGES      4")
    L.append("#define BT_INITBEH_MOV_TARGET_RAND_AROUND 5")
    L.append("#define BT_INITBEH_MOV_DETECT_TARGET     6")
    L.append("#define BT_INITBEH_MOV_FOLLOW_TARGET     7")
    L.append("#define BT_INITBEH_MOV_GO_MAP_CENTER     8")
    L.append("#define BT_INITBEH_MOV_PLAYER            9")
    L.append("#define BT_INITBEH_MOV_COPY_NEARBY      10")
    L.append("#define BT_INITBEH_MOV_TARGET_RAND_GOLD 11")
    L.append("#define BT_INITBEH_MOV_TARGET_RAND_POS  12")
    L.append("#define BT_INITBEH_MOV_STARGAZER        13")
    L.append("#define BT_INITBEH_MOV_ANTICIPATE       14")
    L.append("#define BT_INITBEH_MOV_ANTICIPATE_AVOID 16")
    L.append("#define BT_INITBEH_MOV_BORDER_OPPOSITE  15")
    L.append("#define BT_INITBEH_MOV_STAY_EDGES       17")
    L.append("#define BT_INITBEH_ATK_BASE       32")
    L.append("#define BT_INITBEH_ATK_SHOOTING   33")
    L.append("#define BT_INITBEH_ATK_CHARGING   34")
    L.append("#define BT_INITBEH_ATK_SPAWNING   35")
    L.append("#define BT_INITFLAG_NEG_LO     1  /* lo = -value[lo_ref] */")
    L.append("#define BT_INITFLAG_NEG_HI     2  /* hi = -value[hi_ref] */")
    L.append("#define BT_INITFLAG_TRUNC      4  /* store trunc(value) (int dest) */")
    L.append("#define BT_INITFLAG_COND_SHOTS 8  /* draw only if _shots_taken >= cond */")
    L.append("#define BT_INITFLAG_ADD       16  /* value = add + draw (even add == 0) */")
    L.append("#define BT_INIT_ROOT_STATE 0xFF  /* row belongs to the kind root */")
    L.append("#define BT_INIT_NO_REF   0xFFFF  /* bound is the lo/hi literal */")
    L.append("typedef struct {")
    L.append("    unsigned char op;        /* BT_INIT_OP_* */")
    L.append("    unsigned char phase;     /* BT_INIT_PHASE_* */")
    L.append("    unsigned char site;      /* BT_INITSITE_* */")
    L.append("    unsigned char dest;      /* BT_INITDEST_* */")
    L.append("    unsigned char behavior;  /* BT_INITBEH_* (provenance) */")
    L.append("    unsigned char state;     /* boss-state ordinal, 0xFF = root */")
    L.append("    unsigned char flags;     /* BT_INITFLAG_* */")
    L.append("    unsigned short cond;     /* COND_SHOTS threshold, else 0 */")
    L.append("    unsigned short lo_ref;   /* absolute op index, or BT_INIT_NO_REF */")
    L.append("    unsigned short hi_ref;")
    L.append("    unsigned int lo_low, lo_high;    /* lo bound, binary64 low/high word */")
    L.append("    unsigned int hi_low, hi_high;    /* hi bound, binary64 low/high word */")
    L.append("    unsigned int add_low, add_high;  /* base added after the draw (FP64) */")
    L.append("} BtEnemyInitOp;")
    n_fresh = sum(len(init_fresh[s]) for s in kinds)
    n_reuse = sum(len(init_reuse[s]) for s in kinds)
    L.append("#define BT_NINIT_FRESH %d" % n_fresh)
    L.append("#define BT_NINIT_REUSE %d" % n_reuse)
    L.append("#define BT_NINIT_OPS %d" % max(1, len(init_rows)))
    L.append("BT_TABLE BtEnemyInitOp BT_ENEMY_INIT_OPS[BT_NINIT_OPS] = {")
    for idx, (seq, s, op) in enumerate(init_rows):
        L.append(_init_row(idx, seq, s, op))
    if not init_rows:
        L.append("    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0u, 0u, 0u, 0u, 0u, 0u },")
    L.append("};")
    L.append("/* Per-kind spans into BT_ENEMY_INIT_OPS.  Fresh runs idle -> `_ready` ->")
    L.append(" * movement init -> speed jitter; reuse runs speed jitter -> root attack")
    L.append(" * reset.  Boss/elite kinds have an empty reuse span (never pooled):")
    L.append(" * when N == 0 the FIRST is BT_NINIT_OPS (one past the end) and must not")
    L.append(" * be dereferenced. */")
    L.append("BT_TABLE unsigned short BT_KIND_INIT_FRESH_FIRST[BT_NKINDS] = {")
    offset = 0
    row = []
    for s in kinds:
        row.append(offset)
        offset += len(init_fresh[s])
    L.append("    " + ", ".join(str(v) for v in row))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_INIT_FRESH_N[BT_NKINDS] = {")
    L.append("    " + ", ".join(str(len(init_fresh[s])) for s in kinds))
    L.append("};")
    L.append("BT_TABLE unsigned short BT_KIND_INIT_REUSE_FIRST[BT_NKINDS] = {")
    row = []
    for s in kinds:
        row.append(offset)
        offset += len(init_reuse[s])
    L.append("    " + ", ".join(str(v) for v in row))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_INIT_REUSE_N[BT_NKINDS] = {")
    L.append("    " + ", ".join(str(len(init_reuse[s])) for s in kinds))
    L.append("};")
    L.append("/* Largest per-kind init program (fresh rows then reuse rows).  A per-")
    L.append(" * instance retained-value array is BT_MAX_KIND_INIT_OPS words of binary64")
    L.append(" * and indexes a kind's rows in program order: fresh row i at [i], reuse")
    L.append(" * row j at [BT_KIND_INIT_FRESH_N[kind] + j].  The reuse half never")
    L.append(" * overwrites the fresh half, so a referenced fresh value (_actual) stays")
    L.append(" * live across a pooled respawn. */")
    max_init_ops = max((len(init_fresh[s]) + len(init_reuse[s]) for s in kinds),
                       default=1)
    L.append("#define BT_MAX_KIND_INIT_OPS %d" % max(1, max_init_ops))
    L.append("BT_HOST_ONLY(static const char* const BT_ENEMY_INIT_SRC[BT_NINIT_OPS] = {")
    for _idx, (_seq, _s, op) in enumerate(init_rows):
        L.append('    "%s",' % op["src"])
    if not init_rows:
        L.append('    "",')
    L.append("};)")

    # ---- neutrals ----------------------------------------------------------
    L.append("/* Neutral units (trees) -- separate domain, never a physics enemy kind. */")
    L.append("#define BT_NNEUTRALS %d" % len(neutrals))
    if neutrals:
        L.append("BT_TABLE BtUnitKind BT_NEUTRALS[BT_NNEUTRALS] = {")
        for scene in neutrals:
            s = data["kind_stats"][scene]
            L.append("    { %s, %s, %sf, %d, %s, %s, %sf, %d, %d, %sf, %s, %s, %sf, %sf, %d, %d, %d, %d },  /* %s */"
                     % (fmt_float(s["health"]), fmt_float(s["health_increase_each_wave"]),
                        fmt_float(s["speed"]), s["speed_randomization"],
                        fmt_float(s["damage"]), fmt_float(s["damage_increase_each_wave"]),
                        fmt_float(s["attack_cd"]), s["value"], s["gold_spread"],
                        fmt_float(s["knockback_resistance"]),
                        repr(float(s["base_drop_chance"])), repr(float(s["item_drop_chance"])),
                        fmt_float(s["armor"]), fmt_float(s["armor_increase_each_wave"]),
                        1 if s["can_drop_consumables"] else 0,
                        1 if s["always_drop_consumables"] else 0,
                        s["min_consumable_tier"], s["max_consumable_tier"], stem(scene)))
        L.append("};")
        L.append("BT_HOST_ONLY(static const char* const BT_NEUTRAL_NAME[BT_NNEUTRALS] = {")
        L.append("    " + ", ".join('"%s"' % stem(s) for s in neutrals) + "};)")
        L.append("BT_HOST_ONLY(static const char* const BT_NEUTRAL_SCENE[BT_NNEUTRALS] = {")
        L.append("    " + ", ".join('"%s"' % s for s in neutrals) + "};)")
    else:
        L.append("BT_TABLE BtUnitKind BT_NEUTRALS[1] = { {0} };")
    L.append("")

    # ---- elites / bosses ---------------------------------------------------
    def idx_list(reg, zone):
        return [data["kind_index"][scene] for _id, scene, _p in reg[zone]]

    max_elites = max(len(idx_list(data["elites"], z)) for z in zone_ids)
    max_bosses = max(len(idx_list(data["bosses"], z)) for z in zone_ids)
    L.append("/* Explicit per-zone elite/boss rosters (indices into BT_KINDS).")
    L.append(" * Bosses live in a SEPARATE list so they can never be chosen as elites. */")
    L.append("#define BT_MAX_ELITES %d" % max_elites)
    L.append("#define BT_MAX_BOSSES %d" % max_bosses)
    L.append("BT_TABLE unsigned short BT_ZONE_ELITES[BT_ZONES][BT_MAX_ELITES] = {")
    for z in zone_ids:
        row = idx_list(data["elites"], z)
        row += [0] * (max_elites - len(row))
        L.append("    { %s },  /* %s */" % (", ".join(str(i) for i in row),
                                            ", ".join(stem(s) for _i, s, _p in data["elites"][z])))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_ZONE_NELITES[BT_ZONES] = { %s };"
             % ", ".join(str(len(idx_list(data["elites"], z))) for z in zone_ids))
    camp_code = {"neutral": 0, "meca": 1, "mutant": 2}
    L.append("/* zone_data.gd:19-21 the list each roster entry comes from: 0 elites,")
    L.append(" * 1 meca_elites, 2 mutant_elites (zone_service.gd:337-370). */")
    L.append("BT_TABLE unsigned char BT_ZONE_ELITE_CAMP[BT_ZONES][BT_MAX_ELITES] = {")
    for z in zone_ids:
        row = [camp_code[c] for c in data["elite_camps"][z]]
        row += [0] * (max_elites - len(row))
        L.append("    { %s }," % ", ".join(str(i) for i in row))
    L.append("};")
    L.append("BT_TABLE unsigned short BT_ZONE_BOSSES[BT_ZONES][BT_MAX_BOSSES] = {")
    for z in zone_ids:
        row = idx_list(data["bosses"], z)
        row += [0] * (max_bosses - len(row))
        L.append("    { %s },  /* %s */" % (", ".join(str(i) for i in row),
                                            ", ".join(stem(s) for _i, s, _p in data["bosses"][z])))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_ZONE_NBOSSES[BT_ZONES] = { %s };"
             % ", ".join(str(len(idx_list(data["bosses"], z))) for z in zone_ids))
    L.append("")
    L.append("BT_TABLE short BT_ZONE_SINGLE_BOSS[BT_ZONES] = { %s };"
             % ", ".join(str(data["kind_index"].get(scene, -1)) for scene in data["single_boss"]))
    L.append("/* Elite/horde schedule (run_data.gd:init_elites_spawn, base_wave=10).")
    L.append(" * Elite i spawns at wave base_wave + [lo..hi]; events 0/1 are HORDES")
    L.append(" * with probability BT_ELITE_HORDE_CHANCE, event 2 is always an elite.")
    L.append(" * Count per difficulty: <2 -> 0, 2-3 -> 1, >=4 -> 3. */")
    L.append("#define BT_ELITE_BASE_WAVE 10")
    L.append("#define BT_ELITE_HORDE_CHANCE 0.4f")
    L.append("#define BT_ELITE_EVENTS 6")
    diffs = data["difficulties"]
    L.append("#define BT_NDIFFICULTIES %d" % len(diffs))
    # run_data.gd get_nb_elites_per_batch: < 2 -> 0, < 4 -> 1, else 3.
    L.append("BT_TABLE unsigned char BT_ELITE_NB_BY_DIFFICULTY[BT_NDIFFICULTIES] = { %s };"
             % ", ".join(str(0 if d < 2 else 1 if d < 4 else 3) for d in range(len(diffs))))
    L.append("")
    L.append("/* ItemService.difficulties effects by DifficultyData.value (run_data.gd:944-948")
    L.append(" * applies the chosen one to player 0).  Percent values as in the resources. */")
    L.append("typedef struct {")
    L.append("    short enemy_health, enemy_damage, enemy_speed;   /* danger_enemy_* */")
    L.append("    short inflation_modifier;")
    L.append("    unsigned char double_boss, bullet_hell_event, fog_of_war_event;")
    L.append("} BtDifficulty;")
    L.append("BT_TABLE BtDifficulty BT_DIFFICULTIES[BT_NDIFFICULTIES] = {")
    for d, row in enumerate(diffs):
        L.append("    { %d, %d, %d, %d, %d, %d, %d },  /* %d: %s */"
                 % (row["enemy_health"], row["enemy_damage"], row["enemy_speed"],
                    row["inflation_modifier"], row["double_boss"], row["bullet_hell_event"],
                    row["fog_of_war_event"], d, row["src"].split("/")[-1]))
    L.append("};")
    sets = data["hole_sets"]
    layouts = [lay for st in sets for lay in st]
    max_holes = max(len(h) for _n, h in layouts)
    L.append("/* gpe_spawner.gd:151-163 spawn_holes_full_scene: the layout sets (0")
    L.append(" * standard, 1 old for map_size != 0, 2 explorer for map_size 33), each a")
    L.append(" * pick_random over its layouts; hole centres in world coordinates (the")
    L.append(" * layout instance sits at Vector2.ONE), in their scene order. */")
    L.append("#define BT_NHOLE_LAYOUTS %d" % len(layouts))
    L.append("#define BT_HOLE_LAYOUT_MAX %d" % max_holes)
    firsts, first = [], 0
    for st in sets:
        firsts.append(first)
        first += len(st)
    L.append("BT_TABLE unsigned char BT_HOLE_SET_FIRST[3] = { %s };" % ", ".join(str(f) for f in firsts))
    L.append("BT_TABLE unsigned char BT_HOLE_SET_N[3] = { %s };" % ", ".join(str(len(st)) for st in sets))
    L.append("BT_TABLE unsigned char BT_HOLE_LAYOUT_N[BT_NHOLE_LAYOUTS] = { %s };"
             % ", ".join(str(len(h)) for _n, h in layouts))
    L.append("BT_TABLE float BT_HOLE_LAYOUT_XY[BT_NHOLE_LAYOUTS][BT_HOLE_LAYOUT_MAX][2] = {")
    for name, holes in layouts:
        pts = ", ".join("{ %sf, %sf }" % (fmt_float(x), fmt_float(y)) for x, y in holes)
        L.append("    { %s },  /* %s */" % (pts, name))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_ELITE_WAVE_LO[BT_ELITE_EVENTS] = { 1, 4, 7 };")
    L.append("BT_TABLE unsigned char BT_ELITE_WAVE_HI[BT_ELITE_EVENTS] = { 2, 5, 8 };")
    L.append("BT_TABLE unsigned char BT_ELITE_FORCED_ELITE[BT_ELITE_EVENTS] = { 0, 0, 1 };")
    L.append("")

    # ---- spawn groups / units / waves -------------------------------------
    L.append("/* Wave unit (entities/units/enemies/wave_unit_data.gd).")
    L.append(" * domain 0 -> index in BT_KINDS, domain 1 -> index in BT_NEUTRALS. */")
    L.append("typedef struct {")
    L.append("    unsigned char domain;         /* 0 = BT_KINDS, 1 = BT_NEUTRALS */")
    L.append("    unsigned char type;           /* WaveUnitData.Type */")
    L.append("    unsigned short index;")
    L.append("    unsigned char min_n, max_n;")
    L.append("    float chance;                 /* spawn_chance */")
    L.append("    float additional_min_distance_from_player;  /* + BT_SPAWN_MIN_DIST */")
    L.append("} BtSpawnUnit;")
    L.append("")
    L.append("/* Wave spawn group (zones/wave_group_data.gd), all fields preserved. */")
    L.append("typedef struct {")
    L.append("    unsigned char zone;           /* owning zone (unit spans are zone-local) */")
    L.append("    unsigned short timing;        /* spawn_timing (s) */")
    L.append("    float chance;                 /* spawn_chance */")
    L.append("    short repeat;                 /* repeating (999 or -1) */")
    L.append("    float repeat_interval;")
    L.append("    float reduce_interval;        /* reduce_repeating_interval */")
    L.append("    float min_interval;           /* min_repeating_interval */")
    L.append("    short area;                   /* -1 = anywhere, else radius */")
    L.append("    unsigned char spawn_edge_of_map;")
    L.append("    unsigned char spawn_edge_of_map_together, spawn_at_player_vertically;")
    L.append("    unsigned int spawn_dist_away_from_edges;")
    L.append("    unsigned char is_neutral, is_boss, is_horde, is_loot;")
    L.append("    unsigned char prevent_if_elite, prevent_if_horde;")
    L.append("    unsigned char min_difficulty;")
    L.append("    unsigned short max_difficulty;")
    L.append("    unsigned int min_wave, max_wave;")
    L.append("    unsigned short unit_first, unit_count; /* zone-local into units */")
    L.append("    unsigned short group_id;      /* stable index into BT_GROUPS */")
    L.append("} BtSpawnGroup;")
    L.append("")
    L.append("/* Per-wave header.  group_first/n_groups index BT_GROUPS; conditional")
    L.append(" * groups are the cond_first/n_cond span.  A group's units live at")
    L.append(" * BT_ZONE_UNIT(group.zone, group.unit_first + i). */")
    L.append("typedef struct {")
    L.append("    unsigned short duration;")
    L.append("    unsigned short max_enemies;   /* 100 in every real wave */")
    L.append("    unsigned short group_first;  unsigned char n_groups;")
    L.append("    unsigned short cond_first;   unsigned char n_cond;")
    L.append("    unsigned char spawn_holes;    /* wave_data.gd spawn_holes */")
    L.append("} BtWave;")
    L.append("")
    L.append("#define BT_NGROUPS %d" % len(groups))
    L.append("#define BT_NUNITS %d" % len(unit_lines))
    L.append("#define BT_ZONE_UNITS_TOTAL BT_NUNITS")
    L.append("#define BT_MAX_GROUPS %d" % max(
        max((r[3] for r in rows), default=0)
        for rows in zone_wave_rows.values()))
    L.append("#define BT_NCOND %d" % sum(r[5] for rows in zone_wave_rows.values()
                                        for r in rows))
    L.append("BT_TABLE BtSpawnGroup BT_GROUPS[BT_NGROUPS] = {")
    for e in groups:
        g = e["row"]
        L.append("    { %d, %d, %sf, %d, %sf, %sf, %sf, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d },  /* %s */"
                 % (e["zone"], g["timing"], fmt_float(g["chance"]), g["repeat"],
                    fmt_float(g["repeat_interval"]), fmt_float(g["reduce_interval"]),
                    fmt_float(g["min_interval"]), g["area"],
                    1 if g["spawn_edge"] else 0,
                    1 if g["spawn_together"] else 0, 1 if g["spawn_at_player_v"] else 0,
                    g["spawn_dist"],
                    1 if g["is_neutral"] else 0, 1 if g["is_boss"] else 0,
                    1 if g["is_horde"] else 0, 1 if g["is_loot"] else 0,
                    1 if g["prevent_if_elite"] else 0, 1 if g["prevent_if_horde"] else 0,
                    g["min_difficulty"], g["max_difficulty"], g["min_wave"], g["max_wave"],
                    e["unit_first"], e["unit_count"], e["id"],
                    g["src"].split("/")[-1]))
    L.append("};")
    L.append("/* Flattened per-zone unit roster: zone z owns")
    L.append(" * BT_ZONE_UNITS_ALL[BT_ZONE_UNITS_OFF[z] .. +BT_ZONE_UNITS_OFF[z+1]). */")
    L.append("BT_TABLE BtSpawnUnit BT_ZONE_UNITS_ALL[BT_NUNITS] = {")
    L.extend(unit_lines if unit_lines else ["    { 0, 0, 0, 0, 0, 0.0f, 0.0f }"])
    L.append("};")
    L.append("BT_TABLE unsigned int BT_ZONE_UNITS_OFF[BT_ZONES + 1] = { %s };"
             % ", ".join(str(off) for off in unit_off + [len(unit_lines)]))
    L.append("/* Legacy host pointer view (dropped on device; use BT_ZONE_UNIT there). */")
    L.append("BT_HOST_ONLY(static const BtSpawnUnit* const BT_ZONE_UNITS[BT_ZONES] = {")
    L.append("    %s };)" % ", ".join("BT_ZONE_UNITS_ALL + %d" % off for off in unit_off))
    L.append("")
    L.append("BT_TABLE BtWave BT_ZONE_WAVES[BT_ZONES][BT_WAVES_MAX] = {")
    for zi, zone in enumerate(data["zones"]):
        L.append("  {  /* zone %d */" % zi)
        for wi in range(nwaves):
            if wi < len(zone["waves"]):
                r = zone_wave_rows[zi][wi]
                L.append("    { %d, %d, %d, %d, %d, %d, %d },  /* wave %d */"
                         % (r[0], r[1], r[2], r[3], r[4], r[5], r[6], wi + 1))
            else:
                L.append("    { 0, 0, 0, 0, 0, 0, 0 },")
        L.append("  },")
    L.append("};")
    L.append("")
    cond_list = []
    for z in zone_ids:
        for r in zone_wave_rows[z]:
            if r[5]:
                cond_list.extend(range(r[4], r[4] + r[5]))
    L.append("BT_TABLE unsigned short BT_COND_GROUPS[%d] = { %s };"
             % (max(1, len(cond_list)),
                ", ".join(str(i) for i in cond_list) if cond_list else "0"))
    L.append("")

    def emit_idx(name, mapping):
        width = max(len(v) for v in mapping.values())
        L.append("BT_TABLE unsigned short %s[BT_ZONES][%d] = {" % (name, max(1, width)))
        for z in zone_ids:
            row = mapping[z] + [0] * (width - len(mapping[z]))
            L.append("    { %s }," % ", ".join(str(i) for i in row))
        L.append("};")
        L.append("BT_TABLE unsigned char %s_N[BT_ZONES] = { %s };"
                 % (name, ", ".join(str(len(mapping[z])) for z in zone_ids)))
    L.append("/* Global groups applied to every wave (zone_data.groups_data_in_all_waves). */")
    emit_idx("BT_ZONE_ALLWAVE_GROUPS", all_wave_idx)
    L.append("/* Horde group sets (used when an elite event rolls a HORDE). */")
    emit_idx("BT_ZONE_HORDE_GROUPS", horde_idx)
    L.append("/* Loot-alien groups (extra_loot_aliens effects). */")
    emit_idx("BT_ZONE_LOOT_GROUPS", loot_idx)
    L.append("/* DLC groups that spawn in EVERY zone (wave_manager.gd:151-154);")
    L.append(" * one copy per zone, added to each zone's group stream. */")
    emit_idx("BT_ZONE_ALLZONE_GROUPS", allzone_idx)
    L.append("")
    L.append("/* Item-granted extra groups (ExtraEnemyEffect.extra_group_data, e.g. the")
    L.append(" * bait item).  BtItemEff.extra_group holds the ORDINAL into this table;")
    L.append(" * the core resolves BT_ITEM_EXTRA_GROUPS[ordinal][zone] to a BT_GROUPS")
    L.append(" * row.  One row per zone (like the DLC all-zone groups) so each copy's")
    L.append(" * unit span stays inside its own zone slice; wave_manager.gd:114-121")
    L.append(" * appends the resolved group `BtItemEff.value` times to the next wave's")
    L.append(" * group list.  Ordinals are stable: paths sorted lexically. */")
    L.append("#define BT_NITEM_EXTRA_GROUPS %d" % max(1, len(data["extra_groups"])))
    L.append("BT_TABLE unsigned short BT_ITEM_EXTRA_GROUPS[BT_NITEM_EXTRA_GROUPS][BT_ZONES] = {")
    for ordinal in range(len(data["extra_groups"])):
        L.append("    { %s },  /* [%d] %s  <- %s */"
                 % (", ".join(str(item_extra_idx[ordinal][z]) for z in zone_ids),
                    ordinal, data["extra_group_specs"][ordinal]["path"],
                    ", ".join(data["extra_group_specs"][ordinal]["sources"])))
    if not data["extra_groups"]:
        L.append("    { %s },  /* no item extra groups */" % ", ".join("0" for _z in zone_ids))
    L.append("};")
    L.append("BT_HOST_ONLY(static const char* const BT_ITEM_EXTRA_GROUP_PATH[BT_NITEM_EXTRA_GROUPS] = {")
    for ordinal in range(len(data["extra_groups"])):
        L.append('    "%s",' % data["extra_group_specs"][ordinal]["path"])
    if not data["extra_groups"]:
        L.append('    "",')
    L.append("};)")
    L.append("")
    # Worst-case number of groups live at once in a single wave (for per-wave
    # live-group tracking state).  Derived from the per-list maxima so it
    # re-derives when the data changes.
    L.append("/* Per-list maxima + worst-case concurrently-live group count.")
    L.append(" * HORDE and LOOT are NOT mutually exclusive: a horde event (waves")
    L.append(" * 11-12/14-15) can coincide with extra_loot_aliens effects, so both")
    L.append(" * sets are summed.  This counts table-sourced groups only; the runtime")
    L.append(" * additionally appends the elite/boss group and item-granted")
    L.append(" * extra-group copies (BT_ITEM_EXTRA_GROUPS via BtItemEff.extra_group),")
    L.append(" * which callers must add on top if they track those too. */")
    L.append("#define BT_MAX_GROUPS_COND %d" % max(
        (r[5] for rows in zone_wave_rows.values() for r in rows), default=0))
    L.append("#define BT_ZONE_ALLWAVE_GROUPS_MAX %d"
             % max((len(v) for v in all_wave_idx.values()), default=0))
    L.append("#define BT_ZONE_ALLZONE_GROUPS_MAX %d"
             % max((len(v) for v in allzone_idx.values()), default=0))
    L.append("#define BT_ZONE_HORDE_GROUPS_MAX %d"
             % max((len(v) for v in horde_idx.values()), default=0))
    L.append("#define BT_ZONE_LOOT_GROUPS_MAX %d"
             % max((len(v) for v in loot_idx.values()), default=0))
    L.append("/* ENDLESS generated groups (zone_service.gd:47 nb = int((wave / 10.0) * 2)).")
    L.append(" * The source list is unbounded; the sim sizes for waves through")
    L.append(" * BT_ENDLESS_WAVE_BOUND and raises BtState.group_overflow loudly beyond it.")
    L.append(" * SUPPORTED RANGE: nb = int(w * 0.2) is exact while the WHOLE live list")
    L.append(" * stays under BT_MAX_LIVE_GROUPS (BT_MAX_DYNGROUPS reserves the")
    L.append(" * generation BT_ENDLESS_WAVE_BOUND-era waves need); every generated group")
    L.append(" * past that cap is DROPPED with BtState.group_overflow set -- loud, never")
    L.append(" * a silent clamp; exact spill for deeper endless runs belongs to")
    L.append(" * brotato_capacity.h. */")
    L.append("#define BT_ENDLESS_WAVE_BOUND 1000")
    L.append("#define BT_MAX_DYNGROUPS ((BT_ENDLESS_WAVE_BOUND / 10) * 2)")
    L.append("#define BT_MAX_LIVE_GROUPS (BT_MAX_GROUPS + BT_MAX_GROUPS_COND \\")
    L.append("    + BT_ZONE_ALLWAVE_GROUPS_MAX + BT_ZONE_ALLZONE_GROUPS_MAX \\")
    L.append("    + BT_ZONE_HORDE_GROUPS_MAX + BT_ZONE_LOOT_GROUPS_MAX \\")
    L.append("    + BT_MAX_DYNGROUPS)")
    L.append("")
    L.append("/* Wave durations (seconds), flat convenience view. */")
    L.append("BT_TABLE unsigned char BT_ZONE_WAVE_DUR[BT_ZONES][BT_WAVES_MAX] = {")
    for zi, zone in enumerate(data["zones"]):
        row = [w["duration"] for w in zone["waves"]]
        row += [0] * (nwaves - len(row))
        L.append("    { %s }," % ", ".join(str(d) for d in row))
    L.append("};")
    L.append("")

    # ---- endless wave resources -------------------------------------------
    # ZoneService.get_wave_data (zone_service.gd:40-68) generates every wave
    # past the zone's 20 authored waves from a BASE authored wave, and
    # get_additional_groups (zone_service.gd:70-92) appends extra groups built
    # from the two singleton templates + the zone's endless_enemy_scenes.  The
    # runtime overwrites the copy's spawn_timing/spawn_edge_of_map/area/
    # repeating_interval and the unit copy's unit_scene/min_number/max_number,
    # so only the templates' constant fields and the per-zone scene roster are
    # data.  main.gd:484-491 uses the same generator with wave_duration 90 for
    # the wave-20 boss-kill transition groups.
    eu = data["endless_unit"]
    L.append("/* Endless wave resources (zone_service.tscn: endless_groups =")
    L.append(" * [zones/common/endless/group_endless.tres], endless_unit_groups =")
    L.append(" * [zones/common/endless/unit_endless.tres]; each zone data resource's")
    L.append(" * endless_enemy_scenes).  ZoneService.get_additional_groups builds every")
    L.append(" * extra group from these two templates; the per-copy fields are overwritten")
    L.append(" * at runtime, so only these constants and the roster are data. */")
    for name, eg in (("BT_ELITE_GROUP_TMPL", data["elite_group"]),
                     ("BT_ENDLESS_GROUP_TMPL", data["endless_group"])):
        L.append("BT_TABLE BtSpawnGroup %s[1] = {" % name)
        L.append("    { 0, %d, %sf, %d, %sf, %sf, %sf, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d },  /* %s */"
                 % (eg["timing"], fmt_float(eg["chance"]), eg["repeat"],
                    fmt_float(eg["repeat_interval"]), fmt_float(eg["reduce_interval"]),
                    fmt_float(eg["min_interval"]), eg["area"],
                    1 if eg["spawn_edge"] else 0,
                    1 if eg["spawn_together"] else 0, 1 if eg["spawn_at_player_v"] else 0,
                    eg["spawn_dist"],
                    1 if eg["is_neutral"] else 0, 1 if eg["is_boss"] else 0,
                    1 if eg["is_horde"] else 0, 1 if eg["is_loot"] else 0,
                    1 if eg["prevent_if_elite"] else 0, 1 if eg["prevent_if_horde"] else 0,
                    eg["min_difficulty"], eg["max_difficulty"], eg["min_wave"], eg["max_wave"],
                    0, 0, 0, eg["src"].split("/")[-1]))
        L.append("};")
    L.append("/* unit_endless.tres: the runtime assigns unit_scene (-> BT_ZONE_ENDLESS_KINDS)")
    L.append(" * and min_number/max_number per copy (zone_service.gd:84-89). */")
    L.append("BT_TABLE BtSpawnUnit BT_ENDLESS_UNIT_TMPL[1] = {")
    L.append("    { 0, %d, 0, %d, %d, %sf, %sf },  /* %s */"
             % (eu["type"], eu["min_n"], eu["max_n"], fmt_float(eu["chance"]),
                fmt_float(eu["additional_min_distance_from_player"]),
                eu["src"].split("/")[-1]))
    L.append("};")
    n_endless = max(len(z[k]) for z in data["zones"]
                    for k in ("endless_scenes", "endless_nm_scenes"))
    L.append("#define BT_MAX_ENDLESS_KINDS %d" % n_endless)
    L.append("/* zone_*_data.tres endless rosters, in source order, as BT_KINDS indices:")
    L.append(" * [0] endless_enemy_scenes, [1] endless_nightmare_enemy_scenes. */")
    L.append("BT_TABLE unsigned short BT_ZONE_ENDLESS_KINDS[2][BT_ZONES][BT_MAX_ENDLESS_KINDS] = {")
    for key in ("endless_scenes", "endless_nm_scenes"):
        L.append("  {")
        for z in data["zones"]:
            row = [data["kind_index"][s] for s in z[key]]
            row += [0] * (n_endless - len(row))
            L.append("    { %s },  /* %s */" % (", ".join(str(i) for i in row),
                                                ", ".join(stem(s) for s in z[key])))
        L.append("  },")
    L.append("};")
    L.append("BT_TABLE unsigned char BT_ZONE_NENDLESS_KINDS[2][BT_ZONES] = { { %s }, { %s } };"
             % tuple(", ".join(str(len(z[key])) for z in data["zones"])
                     for key in ("endless_scenes", "endless_nm_scenes")))
    L.append("/* zone_service.gd:48-49: every generated wave lasts 60 s and scales the")
    L.append(" * base wave's max_enemies by (1.25 + wave_index * 0.01); main.gd:487 uses")
    L.append(" * wave_duration 90 for the wave-20 boss-kill transition groups. */")
    L.append("#define BT_ENDLESS_DURATION 60")
    L.append("#define BT_ENDLESS_TRANSITION_DURATION 90")
    L.append("#define BT_ENDLESS_TRANSITION_GROUPS_PER_TEN 3")
    L.append("#define BT_ENDLESS_MAXENEMY_BASE 1.25f")
    L.append("#define BT_ENDLESS_MAXENEMY_PER_INDEX 0.01f")
    L.append("")
    L.append("#endif /* BROTATO_WAVES_H */")
    L.append("")
    with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(L))


def emit_attacks(data, out_path):
    stem = data["scene_stem"]
    kinds = data["enemy_kinds"]
    states = data["kind_states"]

    L = []
    L.append("/* Per-kind attack configuration, extracted from each unit's scene")
    L.append(" * (entities/units/enemies/attack_behaviors/<kind>.gd + AttackBehavior nodes).")
    L.append(" * Generated by ocean/brotato/extract_gameplay.py.  Rows align with")
    L.append(" * BT_KINDS in brotato_waves.h.")
    L.append(" *")
    L.append(" * beh: 0 none, 1 shooting, 2 charging, 3 spawning, 4 jumping.")
    L.append(" * proj_shape: 0 circle bullet, 1 pillar, 2 slash, 3 other, 4 slash_2,")
    L.append(" *   5 laser, 6 centred laser, 7 tracking laser (brotato_combat.h).  The sloped")
    L.append(" *   value comes from the projectile scene's own collision shape, not a")
    L.append(" *   circular-bullet assumption.")
    L.append(" * charge_target (TargetType): 0 PLAYER, 1 RAND_POINT_AROUND_PLAYER, 2 RAND_POINT.")
    L.append(" * charge_timing (Timing): 0 START_SHOOT, 1 SHOOT -- when the charge")
    L.append(" *   direction is locked (see charge_dir_lock).")
    L.append(" */")
    L.append("#ifndef BROTATO_ATTACKS_H")
    L.append("#define BROTATO_ATTACKS_H")
    L.append("#include \"brotato_waves.h\"")
    ank_script = Path(data["game_root"]) / "entities" / "units" / "enemies" / "jungle" / "basic" / "ankylosaurus" / "ankylosaurus.gd"
    ank_text = ank_script.read_text(errors="replace")
    ank_match = re.search(r"deflect\([^,]+,\s*([0-9.]+)\)", ank_text)
    if not ank_match:
        raise ExtractError("missing Ankylosaurus deflect angle in %s" % ank_script)
    ank_angle = float(ank_match.group(1))
    L.append("#define BT_ANKYLOSAURUS_DEFLECT_ANGLE %sf /* ankylosaurus.gd:12 */" % fmt_float(ank_angle))
    L.append("")
    L.extend(_attack_struct_lines())
    L.append("")
    L.append("typedef struct { BtAttack atk; float hp_start, timer_start; } BtAtkState;")
    L.append("")
    max_states = max((len(states[s]) for s in kinds), default=0)
    max_states = max(1, max_states)
    L.append("#define BT_MAX_STATES %d" % max_states)
    L.append("#define BT_ATK_STATES BT_MAX_STATES  /* compat alias */")
    L.append("/* Escalating states (boss_state.gd): state i activates when")
    L.append(" * health <= max_health*hp_start OR elapsed_time >= timer_start. */")
    L.append("#define BT_NATTACKS %d" % len(kinds))
    L.append("#define BT_DEFLECT_NONE 0")
    L.append("#define BT_DEFLECT_BOUNCE 1")
    L.append("#define BT_DEFLECT_ANGLE 2")
    def deflect_mode(scene):
        name = stem(scene)
        if name == "pachycephalosaurus": return "BT_DEFLECT_BOUNCE"
        if name == "ankylosaurus": return "BT_DEFLECT_ANGLE"
        return "BT_DEFLECT_NONE"
    L.append("BT_TABLE unsigned char BT_KIND_DEFLECT_MODE[BT_NATTACKS] = { %s };"
             % ", ".join(deflect_mode(scene) for scene in kinds))
    L.append("BT_TABLE float BT_KIND_DEFLECT_ANGLE[BT_NATTACKS] = { %s };"
             % ", ".join("BT_ANKYLOSAURUS_DEFLECT_ANGLE" if deflect_mode(scene) == "BT_DEFLECT_ANGLE" else "0.0f" for scene in kinds))

    # specific_degrees_spawns -> flat degree table (spans recorded per attack)
    degrees = []
    def degree_span(a):
        if a is None or not a.get("degrees"):
            return 0, 0
        first = len(degrees)
        degrees.extend(a["degrees"])
        return first, len(a["degrees"])

    for scene in kinds:
        for a in [data["kind_attack"].get(scene), data["kind_land_shot"].get(scene),
                  data["kind_spawn_shot"].get(scene),
                  data["kind_death_shot"].get(scene),
                  data["kind_death_cross_shot"].get(scene),
                  data["kind_death_delayed_shot"].get(scene)] + \
                 ((data["kind_trex"].get(scene) or {}).get("rows") or []) + \
                 ((data["kind_brachio"].get(scene) or {}).get("rows") or []) + \
                 ((data["kind_foot"].get(scene) or {}).get("rows") or []) + \
                 [r for ev in [data["kind_evo_atk"][scene]["root"]] + data["kind_evo_atk"][scene]["states"]
                  for r in (ev[:2] if ev else [])] + \
                 data["kind_lockshot"].get(scene, {}).get("rows", []) + \
                 ([data["kind_lockshot"][scene]["extra_row"]] if data["kind_lockshot"].get(scene, {}).get("extra_row") else []) + \
                 [s["attack"] for s in states[scene]]:
            if a is None:
                continue
            first, count = degree_span(a)
            a["degree_first"] = first
            a["n_degrees"] = count

    L.append("/* specific_degrees_spawns values (degrees), referenced by BT_ATTACKS. */")
    L.append("#define BT_NDEGREES %d" % len(degrees))
    L.append("BT_TABLE float BT_ATTACK_DEGREES[%d] = { %s };"
             % (max(1, len(degrees)),
                ", ".join("%sf" % fmt_float(d) for d in degrees) if degrees else "0.0f"))
    L.append("")
    # ---- animated slash sweep (slash_projectile*.tscn anims/shoot) ---------
    keys = data["slash_keys"]
    rows = data["slash_rows"]
    L.append("/* Animated slash sweep: the Hitbox/Collision shape the `shoot`")
    L.append(" * animation drives.  AnimationPlayer autoplays `shoot` (IDLE process")
    L.append(" * mode: its position advances once per idle step, so the collision test")
    L.append(" * of a frame sees the position written by the previous idle step).  The")
    L.append(" * value track Hitbox/Collision:position is interp=1 (LINEAR) and")
    L.append(" * update=0 (CONTINUOUS): the keyframes below interpolate linearly, and")
    L.append(" * before the first key the shape keeps the scene's rest position.  The")
    L.append(" * scene's Hitbox/Collision:shape:extents track is INERT in the pinned")
    L.append(" * build (measured: instancing the scene and sampling the CollisionShape2D")
    L.append(" * every physics frame keeps the RectangleShape2D extents constant), so")
    L.append(" * ext_x/ext_y are the CONSTANT half extents from the same shape the")
    L.append(" * attack table's proj_half_x/proj_half_y carry.  node_x/node_y is the")
    L.append(" * Hitbox node position the Collision offset lives under. */")
    L.append("#define BT_NSWEEPS %d" % max(1, len(rows)))
    L.append("#define BT_SWEEP_KEYS %d" % max(1, len(keys)))
    def _keys_row(field):
        vals = ", ".join("%sf" % fmt_float(k[field]) for k in keys)
        return vals if vals else "0.0f"
    L.append("BT_TABLE float BT_SWEEP_KEY_TIME[BT_SWEEP_KEYS] = { %s };" % _keys_row(0))
    L.append("BT_TABLE float BT_SWEEP_KEY_X[BT_SWEEP_KEYS] = { %s };" % _keys_row(1))
    L.append("BT_TABLE float BT_SWEEP_KEY_Y[BT_SWEEP_KEYS] = { %s };" % _keys_row(2))
    L.append("typedef struct {")
    L.append("    float node_x, node_y;   /* Hitbox node position (root local) */")
    L.append("    float rest_x, rest_y;   /* Collision position before the first key */")
    L.append("    float ext_x, ext_y;     /* CONNECTED half extents (inert extents track) */")
    L.append("} BtSlashSweep;")
    L.append("BT_TABLE BtSlashSweep BT_SLASH_SWEEPS[BT_NSWEEPS] = {")
    if rows:
        for _res, label, spec in rows:
            L.append("    { %sf, %sf, %sf, %sf, %sf, %sf },  /* %s */"
                     % (fmt_float(spec["node"][0]), fmt_float(spec["node"][1]),
                        fmt_float(spec["rest"][0]), fmt_float(spec["rest"][1]),
                        fmt_float(spec["extents"][0]), fmt_float(spec["extents"][1]),
                        label))
    else:
        L.append("    { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f },")
    L.append("};")
    L.append("")
    L.append("BT_TABLE BtAttack BT_ATTACKS[BT_NATTACKS] = {")
    for scene in kinds:
        L.append(_attack_row(data["kind_attack"].get(scene), stem(scene)))
    L.append("};")
    L.append("")
    land = [s for s in kinds if s in data["kind_land_shot"]]
    L.append("/* JumpAttackBehavior._land fires _parent.landShoot.shoot() directly; the")
    L.append(" * per-kind row index into BT_LAND_SHOTS, -1 for none. */")
    L.append("#define BT_NLAND_SHOTS %d" % max(1, len(land)))
    L.append("BT_TABLE BtAttack BT_LAND_SHOTS[BT_NLAND_SHOTS] = {")
    for scene in land:
        L.append(_attack_row(data["kind_land_shot"][scene], stem(scene)))
    if not land:
        L.append(_attack_row(None, "none"))
    L.append("};")
    L.append("BT_TABLE short BT_KIND_LAND_SHOT[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(land.index(s)) if s in land else "-1" for s in kinds))
    L.append("};")
    death = [s for s in kinds if s in data["kind_death_shot"]]
    death_rows = []
    death_index = {}
    for scene in death:
        death_index[(scene, "first")] = len(death_rows)
        death_rows.append((data["kind_death_shot"][scene], stem(scene)))
        if scene in data["kind_death_cross_shot"]:
            death_index[(scene, "cross")] = len(death_rows)
            death_rows.append((data["kind_death_cross_shot"][scene], stem(scene) + " cross"))
        if scene in data["kind_death_delayed_shot"]:
            death_index[(scene, "delayed")] = len(death_rows)
            death_rows.append((data["kind_death_delayed_shot"][scene], stem(scene) + " delayed"))
    L.append("/* Death-shot rounds extracted from each root script's die() method.")
    L.append(" * The per-kind indices select the immediate, cross and delayed rounds.")
    L.append(" */")
    L.append("#define BT_NDEATH_SHOTS %d" % max(1, len(death_rows)))
    L.append("BT_TABLE BtAttack BT_DEATH_SHOTS[BT_NDEATH_SHOTS] = {")
    for attack, label in death_rows:
        L.append(_attack_row(attack, label))
    if not death:
        L.append(_attack_row(None, "none"))
    L.append("};")
    L.append("BT_TABLE short BT_KIND_DEATH_SHOT[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(death_index[(s, "first")]) if s in death else "-1" for s in kinds))
    L.append("};")
    L.append("BT_TABLE short BT_KIND_DEATH_CROSS_SHOT[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(death_index[(s, "cross")])
                                if (s, "cross") in death_index else "-1" for s in kinds))
    L.append("};")
    L.append("BT_TABLE short BT_KIND_DEATH_DELAYED_SHOT[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(death_index[(s, "delayed")])
                                if (s, "delayed") in death_index else "-1" for s in kinds))
    L.append("};")
    L.append("BT_TABLE unsigned short BT_KIND_DEATH_DELAY_FRAMES[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(data["kind_death_delay"].get(s, 0)) for s in kinds))
    L.append("};")
    lock_rows, lock_specs = [], []
    for scene in kinds:
        lk = data["kind_lockshot"].get(scene)
        if lk is None:
            lock_specs.append(None)
            continue
        first = len(lock_rows)
        lock_rows.extend((r, stem(scene)) for r in lk["rows"])
        if lk["extra_row"] is not None:
            lock_rows.append((lk["extra_row"], stem(scene) + " extra"))
        if lk["change_row"] is not None:
            lock_rows.append((lk["change_row"], stem(scene) + " change phase"))
        lock_specs.append((lk, first))
    L.append("/* The root script's _physics_process fires a ShootingAttackBehavior while")
    L.append(" * _move_locked: mode 1 every cd[sel] frames (current_projectiles_cooldown),")
    L.append(" * mode 2 once per lock (narwhal.gd `shot`).  sel is 1 from on_state_changed")
    L.append(" * (switch_state) on, row[sel] indexes BT_LOCK_SHOTS. */")
    L.append("#define BT_LOCKSHOT_PERIODIC %d" % LOCKSHOT_PERIODIC)
    L.append("#define BT_LOCKSHOT_ONCE %d" % LOCKSHOT_ONCE)
    L.append("#define BT_NLOCK_SHOTS %d" % max(1, len(lock_rows)))
    L.append("BT_TABLE BtAttack BT_LOCK_SHOTS[BT_NLOCK_SHOTS] = {")
    for row, label in lock_rows:
        L.append(_attack_row(row, label))
    if not lock_rows:
        L.append(_attack_row(None, "none"))
    L.append("};")
    L.append("typedef struct {")
    L.append("    unsigned char mode;     /* 0 none, BT_LOCKSHOT_PERIODIC, BT_LOCKSHOT_ONCE */")
    L.append("    signed char switch_state;   /* -1: one behaviour */")
    L.append("    short row[2];")
    L.append("    float cd[2];            /* frames */")
    L.append("    signed char phase_state; /* state that sets is_in_last_phase */")
    L.append("    float phase_cd;         /* current_projectiles_cooldown on phase entry */")
    L.append("    short extra_row;        /* second lock-only behavior, -1 if none */")
    L.append("    float extra_cd;         /* second behavior cooldown */")
    L.append("    float extra_initial_cd; /* second behavior timer at spawn */")
    L.append("    short change_row;       /* behavior fired on phase change, -1 if none */")
    L.append("    float change_initial_cd; /* phase-change behavior timer at spawn */")
    L.append("} BtLockShot;")
    L.append("BT_TABLE BtLockShot BT_KIND_LOCKSHOT[BT_NATTACKS] = {")
    for scene, spec in zip(kinds, lock_specs):
        if spec is None:
            L.append("    { 0, -1, { -1, -1 }, { 0.0f, 0.0f }, -1, 0.0f, -1, 0.0f, 0.0f, -1, 0.0f },  /* %s */" % stem(scene))
            continue
        lk, first = spec
        r1 = first + 1 if len(lk["rows"]) > 1 else -1
        c1 = lk["cds"][1] if len(lk["cds"]) > 1 else 0.0
        extra_row = first + len(lk["rows"]) if lk["extra_row"] is not None else -1
        change_row = first + len(lk["rows"]) + (1 if lk["extra_row"] is not None else 0) \
            if lk["change_row"] is not None else -1
        L.append("    { %d, %d, { %d, %d }, { %sf, %sf }, %d, %sf, %d, %sf, %sf, %d, %sf },  /* %s */"
                 % (lk["mode"], lk["switch"], first, r1, fmt_float(lk["cds"][0]), fmt_float(c1),
                    lk["phase_state"], fmt_float(lk["phase_cd"]), extra_row,
                    fmt_float(lk["extra_cd"]), fmt_float(lk["extra_initial"]), change_row,
                    fmt_float(lk["change_initial"]), stem(scene)))
    L.append("};")
    L.append("")
    L.append("BT_TABLE unsigned char BT_NKIND_STATES[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(len(states[s])) for s in kinds))
    L.append("};")
    # a branch past the scene's last BossState never runs (tyranosaurus.gd:88-89)
    L.append("/* on_state_changed(n) -> reset_speed_stat(percent): the speed is recomputed")
    L.append(" * from the kind base with this percent modifier; BT_STATE_SPEED_KEEP leaves")
    L.append(" * it unchanged. */")
    L.append("#define BT_STATE_SPEED_KEEP (%d)" % STATE_SPEED_KEEP)
    L.append("BT_TABLE short BT_KIND_STATE_SPEED[BT_NATTACKS][BT_MAX_STATES] = {")
    for scene in kinds:
        n = len(states[scene])
        vals = data["kind_state_speed"][scene][:n] + [STATE_SPEED_KEEP] * (max_states - n)
        L.append("    { %s },  /* %s */" % (", ".join(
            "BT_STATE_SPEED_KEEP" if v == STATE_SPEED_KEEP else str(v) for v in vals), stem(scene)))
    L.append("};")
    L.append("typedef struct { float lock_cd, change_cd, attack_cd; } BtStateChanged;")
    L.append("BT_TABLE BtStateChanged BT_KIND_STATE_CHANGED[BT_NATTACKS][BT_MAX_STATES] = {")
    for scene in kinds:
        n = len(states[scene])
        rows = []
        for st in range(max_states):
            lock_cd = data["kind_state_lock_cd"][scene][st] if st < n else None
            change_cd = data["kind_state_change_cd"][scene][st] if st < n else None
            attack_cd = data["kind_state_attack_cd"][scene][st] if st < n else None
            rows.append("{ %sf, %sf, %sf }" % (
                fmt_float(-1.0 if lock_cd is None else lock_cd),
                fmt_float(-1.0 if change_cd is None else change_cd),
                fmt_float(-1.0 if attack_cd is None else attack_cd)))
        L.append("    { %s },  /* %s */" % (", ".join(rows), stem(scene)))
    L.append("};")
    L.append("typedef struct { short long_pct, idle_pct, state_pct; } BtSpeedEvents;")
    L.append("BT_TABLE BtSpeedEvents BT_KIND_SPEED_EVENTS[BT_NATTACKS] = {")
    for scene in kinds:
        row = data["kind_speed_events"].get(scene)
        if row is None:
            L.append("    { BT_STATE_SPEED_KEEP, BT_STATE_SPEED_KEEP, BT_STATE_SPEED_KEEP },  /* %s */" % stem(scene))
        else:
            L.append("    { %d, %d, %d },  /* %s */" % (row["long"], row["idle"], row["state"], stem(scene)))
    L.append("};")
    for event in ("FINISH", "SPAWN"):
        shots = data["kind_%s_shot" % event.lower()]
        scenes = [s for s in kinds if shots.get(s) is not None]
        L.append("#define BT_N%s_SHOTS %d" % (event, max(1, len(scenes))))
        L.append("BT_TABLE BtAttack BT_%s_SHOTS[BT_N%s_SHOTS] = {" % (event, event))
        for scene in scenes:
            L.append("    %s,  /* %s */" % (_attack_row(shots[scene], stem(scene), inline=True), stem(scene)))
        if not scenes:
            L.append("    %s," % _attack_row(None, "none", inline=True))
        L.append("};")
        L.append("BT_TABLE short BT_KIND_%s_SHOT[BT_NATTACKS] = {" % event)
        L.append("    " + ", ".join(str(scenes.index(s)) if s in scenes else "-1" for s in kinds))
        L.append("};")
    trex = [s for s in kinds if data["kind_trex"].get(s)]
    if len({(data["kind_trex"][s]["change_cd0"], data["kind_trex"][s]["last_cd0"],
             data["kind_trex"][s]["max_count"]) for s in trex}) > 1:
        raise ExtractError("tyranosaurus variants disagree on the script counters")
    L.append("/* tyranosaurus.gd: ShootOnChangePhaseBehavior, ShootOnChangePhaseBehavior2,")
    L.append(" * ShootOnChargeLastPhaseBehavior per kind (BT_KIND_TREX, -1 none) and the")
    L.append(" * member initial values of its counters. */")
    L.append("#define BT_NTREX %d" % max(1, len(trex)))
    if trex:
        t0 = data["kind_trex"][trex[0]]
        L.append("#define BT_TREX_CHANGE_CD0 %d.0f" % t0["change_cd0"])
        L.append("#define BT_TREX_LAST_CD0 %d.0f" % t0["last_cd0"])
        L.append("#define BT_TREX_MAX_COUNT %d" % t0["max_count"])
    L.append("BT_TABLE BtAttack BT_TREX_ROWS[BT_NTREX][3] = {")
    for scene in trex:
        L.append("    { %s },  /* %s */" % (", ".join(_attack_row(r, stem(scene), inline=True)
                                                  for r in data["kind_trex"][scene]["rows"]),
                                         stem(scene)))
    if not trex:
        L.append("    { %s }," % ", ".join(_attack_row(None, "none", inline=True) for _ in range(3)))
    L.append("};")
    L.append("BT_TABLE short BT_KIND_TREX[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(trex.index(s)) if s in trex else "-1" for s in kinds))
    L.append("};")
    brachio = [s for s in kinds if s in data["kind_brachio"]]
    if len({(data["kind_brachio"][s]["laser_cd0"], tuple(sorted(data["kind_brachio"][s]["edge"].items())))
            for s in brachio}) > 1:
        raise ExtractError("brachiosaurus variants disagree on laser_cd or the edge exports")
    L.append("/* brachiosaurus.gd: LaserPhaseBehavior/AttackBehaviorNormal and")
    L.append(" * ChargingShootProjectilesBehavior per kind (BT_KIND_BRACHIO, -1 none),")
    L.append(" * laser_cd's member value and the StayEdgesOfMap exports (durations in")
    L.append(" * frames of the Tween's 1/60 s idle steps). */")
    L.append("#define BT_NBRACHIO %d" % max(1, len(brachio)))
    if brachio:
        b0 = data["kind_brachio"][brachio[0]]
        e = b0["edge"]
        L.append("#define BT_BRACHIO_LASER_CD0 %d.0f" % b0["laser_cd0"])
        L.append("#define BT_EDGE_CORNER_MARGIN %sf" % fmt_float(e["corner_margin"]))
        L.append("#define BT_EDGE_BORDER_OFFSET (%sf)" % fmt_float(e["border_offset"]))
        L.append("#define BT_EDGE_APPEAR_DIST %sf" % fmt_float(e["appear_distance"]))
        L.append("#define BT_EDGE_APPEAR_FRAMES %d" % e["appear_duration_f"])
        L.append("#define BT_EDGE_APPEAR_DURATION %sf" % fmt_float(e["appear_duration"]))
        L.append("#define BT_EDGE_DISAPPEAR_DIST %sf" % fmt_float(e["disappear_distance"]))
        L.append("#define BT_EDGE_DISAPPEAR_FRAMES %d" % e["disappear_duration_f"])
        L.append("#define BT_EDGE_DISAPPEAR_DURATION %sf" % fmt_float(e["disappear_duration"]))
    L.append("/* [0] laser Normal, [1] charging spawner, [2] laser Meca, [3] laser Mutant */")
    L.append("BT_TABLE BtAttack BT_BRACHIO_ROWS[BT_NBRACHIO][4] = {")
    for scene in brachio:
        L.append("    { %s },  /* %s */" % (", ".join(_attack_row(r, stem(scene), inline=True)
                                                  for r in data["kind_brachio"][scene]["rows"]),
                                         stem(scene)))
    if not brachio:
        L.append("    { %s }," % ", ".join(_attack_row(None, "none", inline=True) for _ in range(4)))
    L.append("};")
    L.append("BT_TABLE short BT_KIND_BRACHIO[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(brachio.index(s)) if s in brachio else "-1" for s in kinds))
    L.append("};")
    foot = [s for s in kinds if s in data["kind_foot"]]
    if len({tuple(data["kind_foot"][s][k] for k in ("chase_time", "lock_time", "delay_after_shot",
                                                    "follow_speed")) for s in foot}) > 1:
        raise ExtractError("brachiosaurus_foot variants disagree on the script timings")
    L.append("/* brachiosaurus_foot.gd: the AttackBehaviorNormal landing volley per kind")
    L.append(" * (BT_KIND_FOOT, -1 none; never registered, so projectile_damage stays 0)")
    L.append(" * and the script's member timings (s, binary64) and follow speed. */")
    L.append("#define BT_NFOOT %d" % max(1, len(foot)))
    if foot:
        f0 = data["kind_foot"][foot[0]]
        L.append("#define BT_FOOT_CHASE_TIME %s" % repr(f0["chase_time"]))
        L.append("#define BT_FOOT_LOCK_TIME %s" % repr(f0["lock_time"]))
        L.append("#define BT_FOOT_DELAY_AFTER_SHOT %s" % repr(f0["delay_after_shot"]))
        L.append("#define BT_FOOT_FOLLOW_SPEED %s" % repr(f0["follow_speed"]))
    L.append("/* [0] AttackBehaviorNormal, [1] Meca, [2] Mutant (the foot's own flags pick) */")
    L.append("BT_TABLE BtAttack BT_FOOT_ROWS[BT_NFOOT][3] = {")
    for scene in foot:
        L.append("    { %s },  /* %s */" % (", ".join(_attack_row(r, stem(scene), inline=True)
                                                  for r in data["kind_foot"][scene]["rows"]),
                                         stem(scene)))
    if not foot:
        L.append("    { %s }," % ", ".join(_attack_row(None, "none", inline=True) for _ in range(3)))
    L.append("};")
    # evolution wrappers: one row pair per wrapper node
    evo_rows, root_idx, state_idx = [], [], []
    for scene in kinds:
        ev = data["kind_evo_atk"][scene]
        root_idx.append(-1)
        if ev["root"]:
            root_idx[-1] = len(evo_rows)
            evo_rows.append((scene, "AttackBehavior", ev["root"]))
        row = []
        for k in range(max_states):
            sv = ev["states"][k] if k < len(ev["states"]) else None
            if sv:
                row.append(len(evo_rows))
                evo_rows.append((scene, "State%d" % (k + 1), sv))
            else:
                row.append(-1)
        state_idx.append(row)
    L.append("/* DetectEvolutionAttackBehavior variants (detect_evolution_attack_behavior.gd:15-36):")
    L.append(" * [0] Meca, [1] Mutant per wrapper node; BT_ATTACK_EVO_HAS says whether that")
    L.append(" * child exists (else force_evolution keeps the Normal child, this row's copy). */")
    L.append("#define BT_NATTACK_EVO %d" % max(1, len(evo_rows)))
    L.append("BT_TABLE BtAttack BT_ATTACK_EVO_ROWS[BT_NATTACK_EVO][2] = {")
    for scene, where, ev in evo_rows:
        L.append("    { %s },  /* %s %s */" % (", ".join(_attack_row(r, stem(scene), inline=True)
                                                     for r in ev[:2]), stem(scene), where))
    if not evo_rows:
        L.append("    { %s }," % ", ".join(_attack_row(None, "none", inline=True) for _ in range(2)))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_ATTACK_EVO_HAS[BT_NATTACK_EVO][2] = {")
    for scene, where, ev in evo_rows:
        L.append("    { %d, %d },  /* %s %s */" % (ev[2], ev[3], stem(scene), where))
    if not evo_rows:
        L.append("    { 0, 0 },")
    L.append("};")
    L.append("BT_TABLE short BT_KIND_ATK_EVO_ROW[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(v) for v in root_idx))
    L.append("};")
    L.append("BT_TABLE short BT_STATE_ATK_EVO_ROW[BT_NATTACKS][BT_MAX_STATES] = {")
    for scene, row in zip(kinds, state_idx):
        L.append("    { %s },  /* %s */" % (", ".join(str(v) for v in row), stem(scene)))
    L.append("};")
    L.append("BT_TABLE short BT_KIND_FOOT[BT_NATTACKS] = {")
    L.append("    " + ", ".join(str(foot.index(s)) if s in foot else "-1" for s in kinds))
    L.append("};")
    L.append("/* CheckStateTimer: wait_time (s) and the timeout handler. */")
    L.append("#define BT_STATE_TIMER_BOSS %d" % STATE_TIMER_BOSS)
    L.append("#define BT_STATE_TIMER_LANDING %d" % STATE_TIMER_LANDING)
    L.append("#define BT_STATE_TIMER_BRACHIO %d" % STATE_TIMER_BRACHIO)
    L.append("typedef struct { float wait; unsigned char mode; } BtStateTimer;")
    L.append("BT_TABLE BtStateTimer BT_KIND_STATE_TIMER[BT_NATTACKS] = {")
    for scene in kinds:
        st = data["kind_state_timer"][scene] or (1.0, STATE_TIMER_BOSS)
        L.append("    { %sf, %d },  /* %s */" % (fmt_float(st[0]), st[1], stem(scene)))
    L.append("};")
    L.append("BT_TABLE BtAtkState BT_ATTACK_STATES[BT_NATTACKS][BT_MAX_STATES] = {")
    for scene in kinds:
        sts = states[scene]
        L.append("    {  /* %s */" % stem(scene))
        for st in sts:
            L.append("      { %s, %sf, %sf },"
                     % (_attack_row(st["attack"], "", inline=True),
                        fmt_float(st["hp_start"]), fmt_float(st["timer_start"])))
        for _ in range(max_states - len(sts)):
            L.append("      { %s, 0.0f, 0.0f },"
                     % _attack_row(None, "", inline=True))
        L.append("    },")
    L.append("};")
    L.append("")
    L.append("#endif /* BROTATO_ATTACKS_H */")
    L.append("")
    with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(L))


_ZERO_ATTACK = {
    "beh": BEH_NONE, "nproj": 0, "cooldown_f": 0, "pspeed": 0, "initial_cd_f": 0,
    "proj_shape": SHAPE_BULLET, "spread": 0.0, "constant_spread_rand_base_pos": 0.0,
    "spread_const": 0, "spawn_target": 0, "proj_sweep": 0,
    "rotate_proj": 1, "spawn_spread": 0, "random_dir": 0, "damage": 0.0,
    "damage_grow": 0.0, "charge_duration": 0.0, "charge_speed": 0.0,
    "charge_target": 0, "charge_timing": 0, "charge_dir_lock": 0, "spawn_kind": -1,
    "proj_speed_rand": 0, "speed_change_each": 0, "base_dir_rand": 0.0,
    "base_dir_const": 0, "alt_base_dir_spread": 0, "spawn_only_borders": 0,
    "atleast_one_on_target": 0, "shoot_towards_unit": 0, "shoot_in_unit_dir": 0,
    "shoot_away_from_unit": 0, "shoot_from_proj_pos": 0, "random_rotation": 0.0,
    "delete_on_death": 0, "long_cd_every": 0, "long_cooldown": 0, "max_cd_rand": 0,
    "min_range": 0, "max_range": 0, "rand_target_size": 0,
    "scale_charge_with_range": 0, "spawn_at_random_pos": 0, "spawn_radius": 0,
    "max_nb_spawns": 0, "proj_radius": 0.0, "proj_half_x": 0.0, "proj_half_y": 0.0,
    "spawn_area": -1, "spawn_at_player": 0, "spawn_player_radius": 0, "boss_scale_spawns": 0,
    "n_degrees": 0, "degree_first": 0,
    "shoot_at_f": 0, "anim_len_f": 0, "kill_self_on_spawn": 0,
    "range_x": -1, "range_y": -1, "recovery_duration": 0.0, "deflect_stop": 0.0,
    "jump_cd": 0.0, "jump_dur": 0.0, "jump_height": 0.0, "jump_delay": 0.0, "landing_cd": 0.0,
    "use_specific_angle": 0, "parallel": 0, "scale_with_count": 0, "use_transform_offset": 0, "move_locked": 0, "aim_from_unit": 0, "recovery_cd": 0, "par_spacing": 0.0, "par_angle_off": 0.0, "fwd_off": 0.0, "min_scale": 0.0, "node_x": 0.0, "node_y": 0.0,
}


def _attack_row(a, label, inline=False):
    if a is None:
        a = _ZERO_ATTACK
    parts = [_num(a[name]) for name, _t in _ATTACK_INT_FIELDS]
    parts += [fmt_float(_num(a[name])) for name in _ATTACK_FLOAT_FIELDS]
    row = "{ " + ", ".join(str(v) for v in parts) + " }"
    if inline:
        return row
    return "    %s,  /* %s */" % (row, label)


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-root", required=True)
    ap.add_argument("--waves-out", default="ocean/brotato/brotato_waves.h")
    ap.add_argument("--attacks-out", default="ocean/brotato/brotato_attacks.h")
    ap.add_argument("--report", action="store_true")
    args = ap.parse_args(argv)

    data = build(args)
    validate(data)
    emit_waves(data, args.waves_out)
    emit_attacks(data, args.attacks_out)
    sys.stderr.write("extract_gameplay: %d kinds (%d elite/boss), %d neutrals, "
                     "%d zones, %d item extra groups -> %s, %s\n"
                     % (len(data["enemy_kinds"]),
                        sum(1 for s in data["enemy_kinds"] if data["kind_class"][s]),
                        len(data["neutral_kinds"]), len(data["zones"]),
                        len(data["extra_groups"]),
                        args.waves_out, args.attacks_out))
    if args.report:
        report(data)
    return physics.report_gaps("extract_gameplay")


def report(data):
    stem = data["scene_stem"]
    for zone in data["zones"]:
        print("zone %d: %d waves" % (zone["zone_id"], len(zone["waves"])))
        for wi, wave in enumerate(zone["waves"]):
            ng = len(wave["groups"])
            print("  wave %2d dur=%3d max=%3d groups=%2d cond=%d"
                  % (wi + 1, wave["duration"], wave["max_enemies"], ng,
                     len(wave["conditional"])))
    print("kinds:")
    for scene in data["enemy_kinds"]:
        print("  %-18s class=%d zone=%s" % (stem(scene), data["kind_class"][scene],
                                            data["kind_zone"][scene]))
    print("enemy init (phase: site/dest[behavior@state]):")
    for scene in data["enemy_kinds"]:
        init = data["kind_init"][scene]

        def order(seq):
            return " ".join(
                "%s:%s/%s[%s%s]" % (_INIT_PHASE_NAMES[op["phase"]],
                                    _INIT_SITE_NAMES[op["site"]],
                                    _INIT_DEST_NAMES[op["dest"]],
                                    _INIT_BEH_NAMES[op["behavior"]],
                                    ("@s%d" % op["state"])
                                    if op["state"] != BT_INIT_ROOT_STATE else "")
                for op in seq)

        print("  %-18s fresh[%d]: %s" % (stem(scene), len(init["fresh"]),
                                         order(init["fresh"])))
        if init["reuse"]:
            print("  %-18s reuse[%d]: %s" % ("", len(init["reuse"]),
                                             order(init["reuse"])))
    for z in range(len(data["zones"])):
        print("zone %d elites: %s" % (z, [i for i, _s, _p in data["elites"][z]]))
        print("zone %d bosses: %s" % (z, [i for i, _s, _p in data["bosses"][z]]))
    for ordinal, spec in enumerate(data["extra_group_specs"]):
        print("item extra group [%d] %s <- %s"
              % (ordinal, spec["path"], ", ".join(spec["sources"])))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
