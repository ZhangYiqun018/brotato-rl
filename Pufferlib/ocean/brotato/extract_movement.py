#!/usr/bin/env python3
"""Emit the enemy MovementBehavior spec tables for brotato_enemy_motion.h.

Resolves, per BT_KINDS row (same order as brotato_waves.h / brotato_geometry.h):

  * the kind root's ``$MovementBehavior`` script and its exporting params
    (scene -> the node the source's Unit._ready/Enemy.init drives), and
  * every ``States/StateN/MovementBehavior`` script (the per-boss-state
    behaviour Boss._on_CheckStateTimer_timeout installs), and
  * the ``Animation/Sprite`` texture half extents, which entity.gd:34-43 folds
    into ``_min_pos``/``_max_pos`` -- the bounds every *rand_pos* movement
    behaviour samples and clamps against.

Only the fields the *movement* runtime needs are carried:

  stay_in_range        uses `_actual_target_range`, drawn at init (BT_INIT_OPS).
  follow_rand_around   uses `_distance_from_player`, drawn at init; the stored
                       offset is normalised*_actual when allow_within is false.
  patrol_edges         uses `_actual` (init draw); get_new_target's
                       max_target_distance is dead code (the clamp overwrites
                       the scaled direction -- patrol_edges_of_map:14-24).
  target_rand_around   uses `_actual` (init draw) + update_every_x_frames.
  detect_target        uses detection_range / speed_bonus_on_target_detection
                       and its two child behaviour scripts.
  follow_target        stop_close_to_target is inert for enemies: the enemy
                       scenes carry no TargetBehavior node, so the
                       _on_TargetBehavior_* handlers never fire and
                       `_target_player` stays false (follow_target:14-16,31).

Usage::

    python3 ocean/brotato/extract_movement.py \
        --game-root /path/brotato_v1.2_recovered \
        [--write ocean/brotato/brotato_enemy_motion.h]

Without --write the generated block is printed to stdout.
"""
import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_gameplay as G  # noqa: E402
import extract_physics as physics  # noqa: E402


# Direction enum global/direction.gd: enum {TOP, LEFT, BOTTOM, RIGHT, NONE}
# Behaviour codes mirror BtEnemyInitOp.behavior (BT_INITBEH_MOV_*).

BY_STEM = {
    "movement_behavior": G.BT_INITBEH_MOV_BASE,
    "stay_in_range_from_player_movement_behavior": G.BT_INITBEH_MOV_STAY_IN_RANGE,
    "follow_rand_pos_around_player_movement_behavior": G.BT_INITBEH_MOV_FOLLOW_RAND_AROUND,
    "patrol_around_the_map_movement_behavior": G.BT_INITBEH_MOV_PATROL_AROUND_MAP,
    "patrol_edges_of_map_movement_behavior": G.BT_INITBEH_MOV_PATROL_EDGES,
    "target_rand_pos_around_player_movement_behavior": G.BT_INITBEH_MOV_TARGET_RAND_AROUND,
    "detect_target_movement_behavior": G.BT_INITBEH_MOV_DETECT_TARGET,
    "follow_target_movement_behavior": G.BT_INITBEH_MOV_FOLLOW_TARGET,
    "go_towards_map_center_movement_behavior": G.BT_INITBEH_MOV_GO_MAP_CENTER,
    "target_rand_pos_movement_behavior": G.BT_INITBEH_MOV_TARGET_RAND_POS,
    "target_rand_gold_pos_behavior": G.BT_INITBEH_MOV_TARGET_RAND_GOLD,
    "copy_nearby_entities_movement_behavior": G.BT_INITBEH_MOV_COPY_NEARBY,
    "player_movement_behavior": G.BT_INITBEH_MOV_PLAYER,
    "stargazer_movement_behavior": G.BT_INITBEH_MOV_STARGAZER,
    "scaled_stargazer_movement_behavior": G.BT_INITBEH_MOV_STARGAZER,
    "anticipate_target_movement_behavior": G.BT_INITBEH_MOV_ANTICIPATE,
    "go_towards_border_opposite_movement_behavior": G.BT_INITBEH_MOV_BORDER_OPPOSITE,
    "follow_target_avoid_forbidden_zones_movement_behavior": G.BT_INITBEH_MOV_ANTICIPATE_AVOID,
    "stay_edges_of_map_movement_behavior": G.BT_INITBEH_MOV_STAY_EDGES,
}

# follow_target_avoid_forbidden_zones_movement_behavior.gd:4-6, the constants
# brotato_enemy_motion.h carries.
_AVOID_PARAMS = {"avoidance_margin": 30.0, "avoidance_lookahead": 150.0, "avoidance_strength": 2.0}

BASE = G.BT_INITBEH_MOV_BASE
UNUSED = 0xFF   # slot above BT_NKIND_STATES[kind]: never selected (estate<ns guard)
UNMODELED = 0xFE  # v1.2 behaviour script without a BtMovSpec model (listed as a gap)

_FLAG_ALLOW_WITHIN = 1
_FLAG_TARGET_VERTICALLY = 2
_FLAG_STOP_CLOSE = 4

PNG_SIG = b"\x89PNG\r\n\x1a\n"
SOURCE_ROOT = None


def png_size(path):
    with open(path, "rb") as fh:
        head = fh.read(24)
    if head[:8] != PNG_SIG or head[12:16] != b"IHDR":
        raise G.ExtractError("%s: not a PNG IHDR" % path)
    w, h = struct.unpack(">II", head[16:24])
    return w, h


def script_stem(node):
    script = node.get("script")
    text = script[1] if isinstance(script, tuple) else script
    if not text:
        return None
    m = re.search(r"/movement_behaviors/([a-z_]+)\.gd$", text)
    if m:
        return m.group(1)
    m = re.search(r"/([a-z_]+_movement_behavior)\.gd$", text)
    if m:
        return m.group(1)
    return None


def behavior_code(node, where):
    stem = script_stem(node)
    if stem is None:
        raise G.ExtractError("%s: node has no MovementBehavior script" % where)
    if stem not in BY_STEM:
        script = node.get("script")
        G.record_gap("movement_behavior", script[1] if isinstance(script, tuple) else script, where)
        return UNMODELED
    return BY_STEM[stem]


def spec_of(node, where):
    beh = behavior_code(node, where)
    stem = script_stem(node)
    flags = 0
    p0 = 0.0
    p1 = 0.0
    p2 = 0.0
    p3 = 0.0
    pre = 0
    sub = 0
    if stem == "follow_rand_pos_around_player_movement_behavior":
        if G.get_bool(node, "allow_within", True):
            flags |= _FLAG_ALLOW_WITHIN
    elif stem == "target_rand_pos_around_player_movement_behavior":
        p0 = float(G.get_int(node, "update_every_x_frames", -1))
    elif stem == "detect_target_movement_behavior":
        p0 = G.get_float(node, "detection_range", 300)
        p1 = G.get_float(node, "speed_bonus_on_target_detection", 300)
    elif stem == "follow_target_avoid_forbidden_zones_movement_behavior":
        p0 = G.get_float(node, "anticipation_time", 0.3)
        p1 = G.get_float(node, "distance_to_target", 30.0)
        if G.get_bool(node, "should_target_vertically", False):
            flags |= _FLAG_TARGET_VERTICALLY
        if G.get_bool(node, "stop_close_to_target", False):
            flags |= _FLAG_STOP_CLOSE
        for key, want in _AVOID_PARAMS.items():
            if G.get_float(node, key, want) != want:
                raise G.ExtractError("avoid-forbidden %s = %s" % (key, node.get(key)))
    elif stem == "anticipate_target_movement_behavior":
        # anticipate_target_movement_behavior.gd:3-6 export defaults.
        p0 = G.get_float(node, "anticipation_time", 0.3)
        p1 = G.get_float(node, "distance_to_target", 30.0)
        if G.get_bool(node, "should_target_vertically", False):
            flags |= _FLAG_TARGET_VERTICALLY
        if G.get_bool(node, "stop_close_to_target", False):
            flags |= _FLAG_STOP_CLOSE
    elif stem == "go_towards_border_opposite_movement_behavior":
        # go_towards_border_opposite_movement_behavior.gd:4-5 export defaults
        # and :64 rand_range bounds.
        p0 = G.get_float(node, "warning_time", 0.35)
        p1 = G.get_float(node, "max_Y_diff", 6.0)
        script = node.get("script")
        path = script[1] if isinstance(script, tuple) else ""
        text = open(os.path.join(SOURCE_ROOT, path[6:]), encoding="utf-8",
                    errors="replace").read() if SOURCE_ROOT and path.startswith("res://") else ""
        match = re.search(r"rand_range\(\s*-\s*([0-9.]+)\s*,\s*([0-9.]+)\s*\)", text)
        if not match:
            raise G.ExtractError("%s: missing border rand_range bounds" % where)
        p2 = float(match.group(1))
        p3 = float(match.group(2))
    return beh, pre, sub, flags, p0, p1, p2, p3


UNUSED_CHILD = 0xFF
NO_CHILDREN = ((UNUSED_CHILD, 0, 0, 0, 0.0, 0.0, 0.0, 0.0),) * 2


def child_specs(table, path, spec, where):
    """(before, after) leaf specs of a detect_target node, else unused rows."""
    if spec[0] != G.BT_INITBEH_MOV_DETECT_TARGET:
        return NO_CHILDREN
    out = []
    for name in ("MovementBehaviorBeforeTargetDetection", "MovementBehaviorAfterTargetDetection"):
        child = spec_of(table.get(path + "/" + name), where + " " + path + "/" + name)
        if child[0] == G.BT_INITBEH_MOV_DETECT_TARGET:
            raise G.ExtractError("%s: nested detect_target under %s" % (where, path))
        out.append(child)
    return tuple(out)


def resolve_spec(table, path, where):
    node = table.get(path)
    if node is None:
        raise G.ExtractError("%s: missing %s" % (where, path))
    beh, pre, sub, flags, p0, p1, p2, p3 = spec_of(node, where + " " + path)
    if beh == G.BT_INITBEH_MOV_DETECT_TARGET:
        before = table.get(path + "/MovementBehaviorBeforeTargetDetection")
        after = table.get(path + "/MovementBehaviorAfterTargetDetection")
        if before is None or after is None:
            raise G.ExtractError("%s: detect_target without both children" % where)
        pre = behavior_code(before, where + " " + path + "/MovementBehaviorBeforeTargetDetection")
        sub = behavior_code(after, where + " " + path + "/MovementBehaviorAfterTargetDetection")
    return (beh, pre, sub, flags, p0, p1, p2, p3)


def fmt_spec(s):
    beh, pre, sub, flags, p0, p1, p2, p3 = s
    return "{ %du, %du, %du, %du, %sf, %sf, %sf, %sf }" % (
        beh, pre, sub, flags, G.fmt_float(p0), G.fmt_float(p1),
        G.fmt_float(p2), G.fmt_float(p3))


# Behaviour codes the runtime dispatches.  Every code a scene resolves to MUST
# be here; the zeros-only codes MUST NOT be reached by any enemy kind/state.
DISPATCHED = {
    G.BT_INITBEH_MOV_FOLLOW_TARGET,
    G.BT_INITBEH_MOV_STAY_IN_RANGE,
    G.BT_INITBEH_MOV_FOLLOW_RAND_AROUND,
    G.BT_INITBEH_MOV_TARGET_RAND_POS,
    G.BT_INITBEH_MOV_TARGET_RAND_AROUND,
    G.BT_INITBEH_MOV_PATROL_EDGES,
    G.BT_INITBEH_MOV_DETECT_TARGET,
    G.BT_INITBEH_MOV_GO_MAP_CENTER,
    G.BT_INITBEH_MOV_TARGET_RAND_GOLD,
    G.BT_INITBEH_MOV_STARGAZER,
    G.BT_INITBEH_MOV_ANTICIPATE,
    G.BT_INITBEH_MOV_BORDER_OPPOSITE,
    G.BT_INITBEH_MOV_ANTICIPATE_AVOID,
    G.BT_INITBEH_MOV_STAY_EDGES,
}
ZERO_ONLY = {
    G.BT_INITBEH_MOV_BASE: "movement_behavior (base)",
    G.BT_INITBEH_MOV_PATROL_AROUND_MAP: "patrol_around_the_map",
    G.BT_INITBEH_MOV_COPY_NEARBY: "copy_nearby_entities",
    G.BT_INITBEH_MOV_PLAYER: "player_movement_behavior",
}


# Scene-root script families the movement/lifecycle slice special-cases.  v1.2
# ships verbatim copies under new class names (scaled_stargazer.gd,
# spiky_lung.gd, corrupted_buffer.gd, stintaosaurus.gd), so a family is
# recognised by a declaration only its scripts carry, not by file name.
MOVK_SIGNATURES = (
    (1, re.compile(r"^func on_target_lung_died\b", re.M)),
    (2, re.compile(r"^export[^\n]*\bvar quantity_to_evolve\b", re.M)),
    (4, re.compile(r"^func on_stargazer_died\b", re.M)),
    (8, re.compile(r"^export[^\n]*\bvar heal_increase_each_wave\b", re.M)),
    (16, re.compile(r"^export[^\n]*\bvar nb_entities_boosted_at_once\b", re.M)),
)
MOVK_STARGAZER_BIT = 1
MOVK_LUNG_BIT = 4
MOVK_HEALER_BIT = 8
# stargazer.gd links a lung and iron_lung.gd fills from a stargazer only when the
# other's enemy_id matches the literal each script compares against.
_PARTNER_RE = re.compile(r'\.enemy_id\s*==\s*"([a-z0-9_]+)"')
NO_PARTNER = 0xFF


def movk_of_script(text, where):
    bits = [bit for bit, sig in MOVK_SIGNATURES if sig.search(text)]
    if len(bits) > 1:
        raise G.ExtractError("%s: root script matches several MOVK families %s" % (where, bits))
    return bits[0] if bits else 0


def partner_enemy_id(text, where):
    ids = sorted(set(_PARTNER_RE.findall(text)))
    if len(ids) != 1:
        raise G.ExtractError("%s: expected one partner enemy_id comparison, found %s" % (where, ids))
    return ids[0]

# healer.gd exports (healer.gd:8-11 defaults; the healer/hermit scenes set them
# explicitly).  A non-healer scene has none of these properties.
HEALER_EXPORTS = ("heal", "heal_increase_each_wave", "player_heal",
                  "player_heal_increase_each_wave")
HEALER_DEFAULTS = (100.0, 10.0, 1.0, 0.5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-root", required=True)
    ap.add_argument("--write", default=None)
    ap.add_argument("--header", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "brotato_enemy_motion.h"))
    args = ap.parse_args()
    global SOURCE_ROOT
    SOURCE_ROOT = args.game_root

    class A:
        pass
    a = A()
    a.game_root = args.game_root
    data = G.build(a)
    resolver = data["resolver"]
    roots = resolver.roots

    enemy_kinds = data["enemy_kinds"]

    order = sorted(enemy_kinds, key=lambda s: data["kind_index"][s])
    per_kind_root = []
    per_kind_children = []
    per_kind_states = []
    halfw = []
    halfh = []
    movk = []
    partner = []
    dec = []
    qty = []
    heal = []
    boostable = []
    charmable = []
    isloot = []
    used = set()
    for scene in order:
        table = physics.flatten_scene(resolver, scene, {})
        stem = data["scene_stem"](scene)
        root_spec = resolve_spec(table, "MovementBehavior", stem)
        rnode = table.get(".") or {}
        rscript = rnode.get("script")
        rtext = rscript[1] if isinstance(rscript, tuple) else rscript
        rbase = os.path.basename(rtext) if rtext else ""
        rsrc = open(resolver.find(rtext), encoding="utf-8", errors="replace").read() if rtext else ""
        kind_movk = movk_of_script(rsrc, stem)
        movk.append(kind_movk)
        partner.append(partner_enemy_id(rsrc, stem)
                       if kind_movk & (MOVK_STARGAZER_BIT | MOVK_LUNG_BIT) else None)
        # evil_mob.gd exports (evil_mob.tscn / evil_mob_swimmer.tscn).
        dec.append(G.get_int(rnode, "decrease_speed_by_evolve", 0))
        prop = rnode.get("quantity_to_evolve", "") or ""
        q = [int(x) for x in re.findall(r"-?\d+", prop)][:3]
        while len(q) < 3:
            q.append(0)
        qty.append(q)
        # scene-root flags (entity.gd:7 can_be_boosted, enemy.gd:11-12
        # can_be_charmed / is_loot; enemy.tscn:48,53 supplies the defaults)
        if kind_movk & MOVK_HEALER_BIT:
            heal.append([G.get_float(rnode, k, d) for k, d in zip(HEALER_EXPORTS, HEALER_DEFAULTS)])
        else:
            heal.append([0.0, 0.0, 0.0, 0.0])
        boostable.append(G.get_bool(rnode, "can_be_boosted", True))
        charmable.append(G.get_bool(rnode, "can_be_charmed", True))
        isloot.append(G.get_bool(rnode, "is_loot", False))
        # state ordinals follow
        # State ordinals must match the generated BT_ATTACK_STATES order: the
        # extractor numbers states by scene_child_order's States children, and
        # scene_states (extract_gameplay.py:458) re-derives the same order from
        # the raw node indices.  Assert the two agree, then index by child order.
        children = G.scene_child_order(resolver, scene)
        states = list(children.get("States", []))
        names_child = [p.split("/")[-1] for p in states]
        parsed = resolver.parse(scene)
        raw = []
        for node in parsed.nodes:
            if node["parent"] == "States" and node["name"].startswith("State"):
                try:
                    raw.append((int(node["index"]), node["name"]))
                except (TypeError, ValueError):
                    raw.append((len(raw), node["name"]))
        raw.sort()
        if names_child != [n for _i, n in raw]:
            raise G.ExtractError("%s: state order %s != BT_ATTACK_STATES order %s"
                                 % (stem, names_child, [n for _i, n in raw]))
        state_specs = []
        for spath in states:
            mv = spath + "/MovementBehavior"
            if mv not in table:
                raise G.ExtractError("%s: %s missing MovementBehavior" % (stem, spath))
            state_specs.append(resolve_spec(table, mv, stem))
        # The state count must equal the generated attack-state count so
        # BT_MOV_STATE[kind][st] and BT_ATTACK_STATES[kind][st] agree.
        want = len(data["kind_states"][scene])
        if len(state_specs) != want:
            raise G.ExtractError("%s: %d movement states, %d attack states"
                                 % (stem, len(state_specs), want))
        if want > 3:
            raise G.ExtractError("%s: %d states exceeds BT_MAX_STATES" % (stem, want))
        root_children = child_specs(table, "MovementBehavior", root_spec, stem)
        state_children = [child_specs(table, spath + "/MovementBehavior", spec, stem)
                          for spath, spec in zip(states, state_specs)]
        for spec in [root_spec] + state_specs:
            used.add(spec[0])
        for pair in [root_children] + state_children:
            for child in pair:
                if child[0] != UNUSED_CHILD:
                    used.add(child[0])
        # The core hides a border_opposite unit at spawn (its init() runs from
        # Unit.init / Oviraptor.respawn), which only holds for the root node.
        nested = [c[0] for pair in [root_children] + state_children for c in pair] + \
                 [sp[0] for sp in state_specs]
        if G.BT_INITBEH_MOV_BORDER_OPPOSITE in nested:
            raise G.ExtractError("%s: border_opposite outside the root MovementBehavior" % stem)
        spr = table.get("Animation/Sprite")
        if spr is None or not isinstance(spr.get("texture"), tuple):
            raise G.ExtractError("%s: no Animation/Sprite texture" % stem)
        tex = spr["texture"][1]
        rel = tex[len("res://"):]
        path = None
        for r in roots:
            cand = os.path.join(r, rel)
            if os.path.exists(cand):
                path = cand
                break
        if path is None:
            raise G.ExtractError("%s: texture %s not found under roots" % (stem, tex))
        w, h = png_size(path)
        per_kind_root.append((stem, root_spec))
        per_kind_states.append((stem, state_specs))
        per_kind_children.append((stem, root_children, state_children))
        halfw.append(w / 2.0)
        halfh.append(h / 2.0)

    # Every behaviour a kind reaches must be dispatched; the zero-only codes
    # must stay unreachable (they are the runtime's `default:` arm).
    missing = used - DISPATCHED - {UNMODELED}
    if missing:
        raise G.ExtractError("movement behaviours not dispatched: %s"
                             % sorted(missing))
    reached_zero = used & set(ZERO_ONLY)
    if reached_zero:
        raise G.ExtractError("zero-only behaviours are reachable: %s"
                             % [ZERO_ONLY[b] for b in sorted(reached_zero)])

    # Charm constants: the DLC charm behavior scene + Utils.CHARM_DURATION.
    charm = {}
    utils_gd = os.path.join(args.game_root, "singletons", "utils.gd")
    with open(utils_gd) as fh:
        m = re.search(r"const CHARM_DURATION\s*:?\s*=\s*([0-9.]+)", fh.read())
    if not m:
        raise G.ExtractError("%s: CHARM_DURATION not found" % utils_gd)
    charm["duration"] = float(m.group(1))
    charm_tscn = os.path.join(args.game_root, "effect_behaviors",
                              "enemies", "charm_enemy_effect_behavior.tscn")
    with open(charm_tscn) as fh:
        ct = fh.read()
    for key, pat in (("max_count", r"max_charm_count\s*=\s*(\d+)"),
                     ("damage_increase", r"damage_increase\s*=\s*(\d+)")):
        m = re.search(pat, ct)
        if not m:
            raise G.ExtractError("%s: %s not found" % (charm_tscn, key))
        charm[key] = int(m.group(1))

    L = []
    L.append("/* ===================== BEGIN GENERATED =====================")
    L.append(" * extract_movement.py -- DO NOT EDIT below; regenerate with")
    L.append(" *   python3 ocean/brotato/extract_movement.py \\")
    L.append(" *       --game-root <recovered> --write <this file>")
    L.append(" *")
    L.append(" * BT_MOV_ROOT / BT_MOV_STATE carry only the movement-runtime fields of")
    L.append(" * each scene's MovementBehavior chain; the init draws those behaviours")
    L.append(" * sample live in BT_ENEMY_INIT_OPS (brotato_waves.h), keyed by the same")
    L.append(" * state ordinal.  BT_KIND_HALF_W/H are the Animation/Sprite texture")
    L.append(" * half extents entity.gd:34-43 folds into _min_pos/_max_pos.")
    L.append(" * =========================================================== */")
    L.append("#define BT_MOVFK_ALLOW_WITHIN 1u")
    L.append("#define BT_MOVFK_TARGET_VERTICALLY 2u  /* anticipate: keep the player's y */")
    L.append("#define BT_MOVFK_STOP_CLOSE 4u         /* anticipate: stop_close_to_target */")
    L.append("")
    L.append("/* BT_KINDS rows whose scene root carries a script the movement/lifecycle")
    L.append(" * slice must special-case (stargazer.gd, evil_mob.gd, iron_lung.gd). */")
    L.append("#define BT_MOVK_STARGAZER 1u")
    L.append("#define BT_MOVK_EVIL_MOB  2u")
    L.append("#define BT_MOVK_IRON_LUNG 4u")
    L.append("#define BT_MOVK_HEALER    8u   /* scene root is healer.gd */")
    L.append("#define BT_MOVK_BUFFER   16u   /* scene root is buffer.gd */")
    L.append("BT_TABLE unsigned char BT_KIND_MOVK[BT_NKINDS] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    %du,  /* %s */" % (movk[i], stem))
    L.append("};")
    L.append("")
    eid_names = sorted(set(data["kind_id"][s] for s in order))
    eid_index = {name: i for i, name in enumerate(eid_names)}
    for i, name in enumerate(partner):
        if name is not None and name not in eid_index:
            raise G.ExtractError("%s: partner enemy_id %r is no kind's enemy_id"
                                 % (per_kind_root[i][0], name))
    L.append("/* Stargazer/lung pairing (stargazer.gd:46, iron_lung.gd:33): BT_KIND_EID is")
    L.append(" * the kind's enemy_id as an index into the sorted distinct ids, and")
    L.append(" * BT_KIND_MOVK_PARTNER_EID the enemy_id the kind's script links/fills from")
    L.append(" * (0xFF = none). */")
    L.append("BT_TABLE unsigned char BT_KIND_EID[BT_NKINDS] = {")
    L.append("    %s" % ", ".join("%du" % eid_index[data["kind_id"][s]] for s in order))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_MOVK_PARTNER_EID[BT_NKINDS] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        p = partner[i]
        L.append("    %du,  /* %s%s */" % (NO_PARTNER if p is None else eid_index[p], stem,
                                         "" if p is None else " <- " + p))
    L.append("};")
    L.append("")
    L.append("/* evil_mob.gd exports: decrease_speed_by_evolve (bonus_speed = -(dec*evo))")
    L.append(" * and quantity_to_evolve (the gold_count thresholds). */")
    L.append("BT_TABLE unsigned char BT_KIND_MOB_DECREASE[BT_NKINDS] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    %du,  /* %s */" % (dec[i] & 0xFF, stem))
    L.append("};")
    L.append("BT_TABLE unsigned short BT_KIND_MOB_QTY[BT_NKINDS][3] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    { %du, %du, %du },  /* %s */" % (qty[i][0], qty[i][1], qty[i][2], stem))
    L.append("};")
    L.append("")
    L.append("/* Scene-root flags for the boost/charm guards (entity.gd:7/107-110")
    L.append(" * can_be_boosted, enemy.gd:11-12 can_be_charmed / is_loot). */")
    L.append("BT_TABLE unsigned char BT_KIND_BOOSTABLE[BT_NKINDS] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    %du,  /* %s */" % (1 if boostable[i] else 0, stem))
    L.append("};")
    L.append("/* healer.gd BoostZone exports: heal/heal_grow (enemies) and\n"
             " * player_heal/player_heal_grow (the player, charmed only). */\n"
             "BT_TABLE float BT_KIND_HEAL[BT_NKINDS][4] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    { %sf, %sf, %sf, %sf },  /* %s */" % (
            G.fmt_float(heal[i][0]), G.fmt_float(heal[i][1]),
            G.fmt_float(heal[i][2]), G.fmt_float(heal[i][3]), stem))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_CHARMABLE[BT_NKINDS] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    %du,  /* %s */" % (1 if (charmable[i] and not isloot[i]) else 0, stem))
    L.append("};")
    L.append("BT_TABLE unsigned char BT_KIND_IS_LOOT[BT_NKINDS] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    %du,  /* %s */" % (1 if isloot[i] else 0, stem))
    L.append("};")
    L.append("")
    L.append("/* dlc_1 charm_enemy_effect_behavior.tscn (max_charm_count/damage_increase;")
    L.append(" * the .gd defaults 5/50 are overridden in the scene) and the CharmTimer")
    L.append(" * wait_time = Utils.CHARM_DURATION (singletons/utils.gd:35). */")
    L.append("#define BT_CHARM_DURATION %.1ff" % charm["duration"])
    L.append("#define BT_CHARM_MAX_COUNT %d" % charm["max_count"])
    L.append("#define BT_CHARM_DAMAGE_INCREASE %d" % charm["damage_increase"])
    L.append("")
    L.append("typedef struct {")
    L.append("    unsigned char beh;   /* BT_INITBEH_MOV_* of the active node */")
    L.append("    unsigned char pre;   /* detect_target: before-detection child */")
    L.append("    unsigned char sub;   /* detect_target: after-detection child */")
    L.append("    unsigned char flags; /* BT_MOVFK_* */")
    L.append("    float p0;            /* rand_around: update_every_x_frames; detect: detection_range;")
    L.append("                          * anticipate: anticipation_time */")
    L.append("    float p1;            /* detect: speed_bonus_on_target_detection;")
    L.append("                          * anticipate: distance_to_target */")
    L.append("    float p2, p3;        /* border_opposite rand_range bounds */")
    L.append("} BtMovSpec;")
    L.append("")
    L.append("/* Animation/Sprite texture half width (entity.gd:36-38 _min_pos inset). */")
    L.append("BT_TABLE float BT_KIND_HALF_W[BT_NKINDS] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    %sf,  /* %s */" % (G.fmt_float(halfw[i]), stem))
    L.append("};")
    L.append("")
    L.append("BT_TABLE float BT_KIND_HALF_H[BT_NKINDS] = {")
    for i, (stem, _s) in enumerate(per_kind_root):
        L.append("    %sf,  /* %s */" % (G.fmt_float(halfh[i]), stem))
    L.append("};")
    L.append("")
    L.append("/* Kind root $MovementBehavior (Unit._ready / Enemy.init, state 0xFF). */")
    L.append("BT_TABLE BtMovSpec BT_MOV_ROOT[BT_NKINDS] = {")
    for stem, s in per_kind_root:
        L.append("    %s,  /* %s */" % (fmt_spec(s), stem))
    L.append("};")
    L.append("")
    L.append("/* States/StateN/MovementBehavior (Boss._on_CheckStateTimer_timeout).")
    L.append(" * Slots >= BT_NKIND_STATES[kind] are unreachable (estate < ns guard). */")
    L.append("BT_TABLE BtMovSpec BT_MOV_STATE[BT_NKINDS][BT_MAX_STATES] = {")
    for stem, specs in per_kind_states:
        cells = [fmt_spec(s) for s in specs]
        while len(cells) < 3:
            cells.append("{ %du, 0u, 0u, 0u, 0.0f, 0.0f, 0.0f, 0.0f }" % UNUSED)
        L.append("    { %s },  /* %s (%d states) */" % (", ".join(cells), stem, len(specs)))
    L.append("};")
    L.append("")
    L.append("/* detect_target children (before, after) of the root and of each state, as")
    L.append(" * full leaf specs so parameterised children keep their exports; beh 0xFF")
    L.append(" * marks a node that is not a detect_target. */")
    L.append("BT_TABLE BtMovSpec BT_MOV_CHILD_ROOT[BT_NKINDS][2] = {")
    for stem, rch, _sch in per_kind_children:
        L.append("    { %s },  /* %s */" % (", ".join(fmt_spec(c) for c in rch), stem))
    L.append("};")
    L.append("BT_TABLE BtMovSpec BT_MOV_CHILD_STATE[BT_NKINDS][BT_MAX_STATES][2] = {")
    for stem, _rch, sch in per_kind_children:
        cells = ["{ %s }" % ", ".join(fmt_spec(c) for c in pair) for pair in sch]
        while len(cells) < 3:
            cells.append("{ %s }" % ", ".join(fmt_spec(c) for c in NO_CHILDREN))
        L.append("    { %s },  /* %s */" % (", ".join(cells), stem))
    L.append("};")
    L.append("/* ====================== END GENERATED ====================== */")
    block = "\n".join(L) + "\n"

    if args.write:
        src = open(args.write).read()
        begin = src.index("/* ===================== BEGIN GENERATED =====================")
        end = src.index("/* ====================== END GENERATED ====================== */")
        end = src.index("\n", end) + 1
        open(args.write, "w", encoding="utf-8", newline="\n").write(src[:begin] + block + src[end:])
    else:
        sys.stdout.write(block)
    return physics.report_gaps("extract_movement")


if __name__ == "__main__":
    sys.exit(main())
