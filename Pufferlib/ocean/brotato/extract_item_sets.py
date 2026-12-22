# v1.2 builds item/weapon/character pools from base_game_item_set followed by
# every update_data_list entry's item_set (item_service.gd:_rebuild_items,
# init_unlocked_pool); per-DLC data resources no longer carry pools.

import collections
import os
import re

import extract_physics as physics

ExtractError = physics.ExtractError
_ANY_REF_RE = re.compile(r"ExtResource\(\s*(\d+)\s*\)")

ITEM_SERVICE_SCENE = "singletons/item_service.tscn"
UPDATE_TYPE_DLC = 0

ItemSet = collections.namedtuple("ItemSet", [
    "set_id", "set_path", "update_id", "update_type", "dlc_data",
    "items", "weapons", "stats", "characters", "challenges",
    "meca_items", "mutant_items", "evolution_items",
])


def array_refs(pf, props, key):
    return [pf.ext_path(i) for i in _ANY_REF_RE.findall(props.get(key, "") or "")]


def _unquote(value):
    value = value.strip()
    if len(value) >= 2 and value[0] == value[-1] == '"':
        return value[1:-1]
    raise ExtractError("expected a quoted string, got %r" % value)


def _single_ref(pf, props, key, where):
    refs = array_refs(pf, props, key)
    if len(refs) != 1:
        raise ExtractError("%s: expected one %s reference, found %d" % (where, key, len(refs)))
    return refs[0]


def item_service_props(game_root):
    svc = physics.parse_file(os.path.join(game_root, ITEM_SERVICE_SCENE))
    roots = [n for n in svc.nodes if n["parent"] is None]
    if len(roots) != 1:
        raise ExtractError("%s: expected one root node" % ITEM_SERVICE_SCENE)
    return svc, roots[0]["props"]


def _read_set(resolver, set_path, update_id, update_type, dlc_data):
    spf = resolver.parse(set_path)
    props = spf.root_props
    return ItemSet(
        set_id=_unquote(props.get("my_id", '""')),
        set_path=set_path,
        update_id=update_id,
        update_type=update_type,
        dlc_data=dlc_data,
        items=array_refs(spf, props, "items"),
        weapons=array_refs(spf, props, "weapons"),
        stats=array_refs(spf, props, "stats"),
        characters=array_refs(spf, props, "characters"),
        challenges=array_refs(spf, props, "challenges"),
        meca_items=array_refs(spf, props, "meca_items"),
        mutant_items=array_refs(spf, props, "mutant_items"),
        evolution_items=array_refs(spf, props, "evolution_items"),
    )


def read_item_sets(resolver, game_root):
    svc, props = item_service_props(game_root)
    base_path = _single_ref(svc, props, "base_game_item_set", ITEM_SERVICE_SCENE)
    sets = [_read_set(resolver, base_path, "", None, None)]
    for update_path in array_refs(svc, props, "update_data_list"):
        upf = resolver.parse(update_path)
        uprops = upf.root_props
        dlc_refs = array_refs(upf, uprops, "dlc_data")
        sets.append(_read_set(
            resolver,
            _single_ref(upf, uprops, "item_set", update_path),
            _unquote(uprops.get("id", '""')),
            int(uprops.get("update_type", "0")),
            dlc_refs[0] if dlc_refs else None,
        ))
    return sets


def dlc_masks(sets, kind):
    bits = {"abyssal_terrors": 1, "primal_dread": 2}
    masks = {}
    for group in sets:
        mask = bits[group.update_id] if group.update_type == UPDATE_TYPE_DLC else 0
        for path in (pool_items([group]) if kind == "items" else group.weapons):
            masks[path] = mask
    return masks


def pool_items(sets):
    # Primal Dread's evolution arrays are appended right after its regular
    # items (item_service.gd:_rebuild_items), which fixes the pool order.
    out = []
    for item_set in sets:
        out += item_set.items + item_set.meca_items + item_set.mutant_items + item_set.evolution_items
    return out


def pool_weapons(sets):
    return [w for item_set in sets for w in item_set.weapons]


def pool_characters(sets):
    return [c for item_set in sets for c in item_set.characters]


def item_set_of(sets, kind):
    out = {}
    for item_set in sets:
        paths = pool_items([item_set]) if kind == "items" else getattr(item_set, kind)
        for path in paths:
            if path in out:
                raise ExtractError("%s listed in both %s and %s" % (path, out[path], item_set.set_id))
            out[path] = item_set.set_id
    return out


def dlc_data_path(sets, update_id):
    for item_set in sets:
        if item_set.update_id == update_id:
            if item_set.dlc_data is None:
                raise ExtractError("update %s has no dlc_data" % update_id)
            return item_set.dlc_data
    raise ExtractError("update %s not registered in %s" % (update_id, ITEM_SERVICE_SCENE))


def scan_script_resources(game_root, script_suffix):
    # GDRE writes .autoconverted/ and .import/ copies next to the project;
    # skipping dot-directories keeps every resource counted once.
    found = {}
    for dirpath, dirs, files in os.walk(game_root):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for name in sorted(files):
            if not name.endswith(".tres"):
                continue
            path = os.path.join(dirpath, name)
            pf = physics.parse_file(path)
            script = pf.root_props.get("script")
            match = script and physics._EXTREF_RE.match(script)
            if not match or not pf.ext_path(match.group(1)).endswith(script_suffix):
                continue
            rel = os.path.relpath(path, game_root).replace(os.sep, "/")
            found["res://" + rel] = path
    return found


def validate_pool(game_root, script_suffix, pool, label, keep=None):
    scan = scan_script_resources(game_root, script_suffix)
    registered = {p: a for p, a in scan.items() if keep is None or keep(a)}
    pool_set = set(pool)
    if len(pool_set) != len(pool):
        raise ExtractError("%s: pool lists a resource twice" % label)
    missing = sorted(p for p in pool if p not in registered)
    extra = sorted(p for p in registered if p not in pool_set)
    if missing:
        raise ExtractError("%s: %d pool resources absent from the tree (e.g. %s)"
                           % (label, len(missing), ", ".join(missing[:3])))
    if extra:
        raise ExtractError("%s: %d resources in the tree but in no item set (e.g. %s)"
                           % (label, len(extra), ", ".join(extra[:3])))
    return sorted(p for p in scan if p not in registered)
