#!/usr/bin/env python3
"""Emit brotato_bullet_hell.h: the Danger-6 BulletHell scenes as tables.

ZoneService.bullets_hell (singletons/zone_service.tscn) lists the scenes one
pick_random() chooses from at a bullet-hell wave start (main.gd:303-311).  Each
scene root is a BulletHell (projectiles/bullet_hells/bullet_hell.gd) and its
children are BulletsGenerator nodes (bullets_generator.gd) in get_children()
order; every generator duplicates BulletSpawner nodes that fire
BulletHellProjectile shots (bullet_hell_projectile.tscn).

Usage::

    python3 ocean/brotato/extract_bullet_hell.py --game-root <recovered> \\
        [--write ocean/brotato/brotato_bullet_hell.h]
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_gameplay as G  # noqa: E402
import extract_physics as physics  # noqa: E402

ZONE_SERVICE_SCENE = "res://singletons/zone_service.tscn"
HELL_SCRIPT = "res://projectiles/bullet_hells/bullet_hell.gd"
GEN_SCRIPT = "res://projectiles/bullet_hells/bullets_generator.gd"
HELL_PROJECTILE = "res://projectiles/bullet_hells/bullet_hell_projectile.tscn"

# bullet_hell.gd / bullets_generator.gd export defaults.
HELL_DEFAULTS = {"projectile_damage": 1, "projectile_damage_increase_each_wave": 0.0,
                 "projectile_speed": 300.0, "spawn_rate": 1.0}
# bullet_hell_projectile.gd bounds its four axis directions only.
AXIS_DIRECTIONS = {(1.0, 0.0): 1, (-1.0, 0.0): 2, (0.0, 1.0): 3, (0.0, -1.0): 4}


def script_of(node):
    script = node.get("script")
    return script[1] if isinstance(script, tuple) else script


def read_generator(table, path, where):
    node = table[path]
    if node.get("projectile_scene_override") is not None:
        physics.record_gap("bullet_hell_projectile_override", path, where)
    direction = physics.parse_vec2(node.get("direction"), where, (1.0, 0.0))
    if direction not in AXIS_DIRECTIONS:
        raise G.ExtractError("%s %s: direction %r is not an axis" % (where, path, direction))
    off = physics.parse_vec2(node.get("offset_anchor_positon"), where)
    dup_off = physics.parse_vec2(node.get("duplication_offset_position"), where)
    rand = physics.parse_vec2(node.get("position_spawn_randomness"), where)
    amp = physics.parse_vec2(node.get("sinusoidal_motion"), where)
    sin_speed = physics.parse_vec2(node.get("sinusoidal_motion_speed"), where, (5.0, 5.0))
    return {
        "name": path,
        "anchor": G.get_int(node, "anchor_position", 0),
        "off": off,
        "start_cd": G.get_float(node, "start_cool_down", 0.0),
        "duplications": G.get_int(node, "duplications", 1),
        "dup_along": G.get_int(node, "duplication_constant_along", 0),
        "dup_off": dup_off,
        "dup_start_cd": G.get_float(node, "duplication_offset_start_cd", 0.0),
        "speed_factor": G.get_float(node, "speed_factor", 1.0),
        "spawn_rate_factor": G.get_float(node, "spawn_rate_factor", 1.0),
        "damage_factor": G.get_float(node, "damage_factor", 1.0),
        "dir": AXIS_DIRECTIONS[direction],
        "dir_vec": direction,
        "rand": rand,
        "amp": amp,
        "sin_speed": sin_speed,
        "active": 1 if G.get_bool(node, "is_active", True) else 0,
    }


def read_hells(resolver):
    raw = physics.flatten_scene(resolver, ZONE_SERVICE_SCENE, {}).get(".", {}).get("bullets_hell", "")
    paths = G._refs(resolver.parse(ZONE_SERVICE_SCENE), raw)
    if not paths:
        raise G.ExtractError("%s: empty bullets_hell" % ZONE_SERVICE_SCENE)
    hells = []
    for path in paths:
        table = physics.flatten_scene(resolver, path, {})
        rootn = table["."]
        if script_of(rootn) != HELL_SCRIPT:
            raise G.ExtractError("%s: root is not a BulletHell" % path)
        proj = rootn.get("projectile_scene")
        proj = proj[1] if isinstance(proj, tuple) else proj
        if proj != HELL_PROJECTILE:
            physics.record_gap("bullet_hell_projectile", str(proj), path)
        order = G.scene_child_order(resolver, path).get(".", [])
        gens = []
        for child in order:
            if script_of(table.get(child, {})) != GEN_SCRIPT:
                raise G.ExtractError("%s: child %s is not a BulletsGenerator" % (path, child))
            gens.append(read_generator(table, child, path))
        hells.append({
            "path": path,
            "damage": G.get_int(rootn, "projectile_damage", HELL_DEFAULTS["projectile_damage"]),
            "damage_inc": G.get_float(rootn, "projectile_damage_increase_each_wave",
                                      HELL_DEFAULTS["projectile_damage_increase_each_wave"]),
            "speed": G.get_float(rootn, "projectile_speed", HELL_DEFAULTS["projectile_speed"]),
            "spawn_rate": G.get_float(rootn, "spawn_rate", HELL_DEFAULTS["spawn_rate"]),
            "gens": gens,
        })
    return hells


def read_projectile_radius(resolver):
    table = physics.flatten_scene(resolver, HELL_PROJECTILE, {})
    radius, cx, cy = physics.circle_from_path(resolver, table, "Hitbox", "Hitbox/Collision",
                                              HELL_PROJECTILE)
    if (cx, cy) != (0.0, 0.0):
        physics.record_gap("bullet_hell_hitbox_offset", "%g,%g" % (cx, cy), HELL_PROJECTILE)
    return radius


def f(v):
    return G.fmt_float(v) + "f"


def emit(hells, radius):
    gens = [g for h in hells for g in h["gens"]]
    L = []
    L.append("/* ===================== BEGIN GENERATED =====================")
    L.append(" * extract_bullet_hell.py from singletons/zone_service.tscn bullets_hell and")
    L.append(" * projectiles/bullet_hells/*.tscn.  Do not edit by hand. */")
    L.append("#define BT_NBULLET_HELLS %d" % len(hells))
    L.append("#define BT_NBULLET_GENS %d" % len(gens))
    L.append("#define BT_BH_PROJ_RADIUS %s  /* bullet_hell_projectile.tscn Hitbox circle */" % f(radius))
    L.append("#define BT_BH_MARGIN 100.0f   /* bullet_hell_projectile.gd MARGIN */")
    L.append("/* BulletHell root (bullet_hell.gd exports). */")
    L.append("typedef struct {")
    L.append("    short projectile_damage;")
    L.append("    float damage_increase_each_wave, projectile_speed, spawn_rate;")
    L.append("    unsigned char gen_first, n_gens;")
    L.append("} BtBulletHell;")
    L.append("/* BulletsGenerator (bullets_generator.gd exports).  dir: 1 = (1,0),")
    L.append(" * 2 = (-1,0), 3 = (0,1), 4 = (0,-1). */")
    L.append("typedef struct {")
    L.append("    unsigned char anchor, dup_along, dir, is_active;")
    L.append("    unsigned short duplications;")
    L.append("    float off_x, off_y, start_cd, dup_dx, dup_dy, dup_start_cd;")
    L.append("    float speed_factor, spawn_rate_factor, damage_factor;")
    L.append("    float dir_x, dir_y, rand_x, rand_y, sin_ax, sin_ay, sin_sx, sin_sy;")
    L.append("} BtBulletGen;")
    L.append("BT_TABLE BtBulletHell BT_BULLET_HELLS[BT_NBULLET_HELLS] = {")
    first = 0
    for h in hells:
        L.append("    { %d, %s, %s, %s, %d, %d },  /* %s */"
                 % (h["damage"], f(h["damage_inc"]), f(h["speed"]), f(h["spawn_rate"]),
                    first, len(h["gens"]), h["path"].split("/")[-1]))
        first += len(h["gens"])
    L.append("};")
    L.append("BT_HOST_ONLY(static const char* const BT_BULLET_HELL_NAME[BT_NBULLET_HELLS] = {")
    L.append("    %s };)" % ", ".join('"%s"' % h["path"].split("/")[-1].replace(".tscn", "")
                                     for h in hells))
    L.append("BT_TABLE BtBulletGen BT_BULLET_GENS[BT_NBULLET_GENS] = {")
    for h in hells:
        for g in h["gens"]:
            L.append("    { %d, %d, %d, %d, %d, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s },"
                     "  /* %s/%s */"
                     % (g["anchor"], g["dup_along"], g["dir"], g["active"], g["duplications"],
                        f(g["off"][0]), f(g["off"][1]), f(g["start_cd"]),
                        f(g["dup_off"][0]), f(g["dup_off"][1]), f(g["dup_start_cd"]),
                        f(g["speed_factor"]), f(g["spawn_rate_factor"]), f(g["damage_factor"]),
                        f(g["dir_vec"][0]), f(g["dir_vec"][1]), f(g["rand"][0]), f(g["rand"][1]),
                        f(g["amp"][0]), f(g["amp"][1]), f(g["sin_speed"][0]), f(g["sin_speed"][1]),
                        h["path"].split("/")[-1].replace(".tscn", ""), g["name"]))
    L.append("};")
    L.append("/* ====================== END GENERATED ====================== */")
    return "\n".join(L) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-root", required=True)
    ap.add_argument("--write")
    args = ap.parse_args()
    resolver = physics.Resolver([args.game_root])
    hells = read_hells(resolver)
    block = emit(hells, read_projectile_radius(resolver))
    if args.write:
        src = open(args.write, encoding="utf-8").read()
        begin = src.index("/* ===================== BEGIN GENERATED =====================")
        end_marker = "/* ====================== END GENERATED ====================== */\n"
        end = src.index(end_marker) + len(end_marker)
        open(args.write, "w", encoding="utf-8", newline="\n").write(src[:begin] + block + src[end:])
    else:
        sys.stdout.write(block)
    return physics.report_gaps("extract_bullet_hell")


if __name__ == "__main__":
    sys.exit(main())
