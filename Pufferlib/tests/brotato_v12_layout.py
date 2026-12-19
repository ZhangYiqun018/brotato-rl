import os
from pathlib import Path

import pytest

GAME_ROOT = os.environ.get("BROTATO_GAME_ROOT")
needs_game_root = pytest.mark.skipif(
    not (GAME_ROOT and Path(GAME_ROOT).is_dir()),
    reason="set BROTATO_GAME_ROOT to the recovered v1.2 project")

SET_ARRAYS = ("items", "weapons", "stats", "characters", "challenges",
              "meca_items", "mutant_items", "evolution_items")


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, newline="\n")


def _ext_block(paths, first_id):
    lines, refs = [], {}
    for offset, (path, kind) in enumerate(paths):
        rid = first_id + offset
        lines.append('[ext_resource path="%s" type="%s" id=%d]' % (path, kind, rid))
        refs[path] = "ExtResource( %d )" % rid
    return lines, refs


def _array(refs, paths):
    return "[ %s ]" % ", ".join(refs[p] for p in paths) if paths else "[  ]"


def write_item_set(game_root: Path, set_id: str, arrays: dict) -> str:
    res_path = "res://updates/item_sets/%s.tres" % set_id
    paths = [(p, "Resource") for key in SET_ARRAYS for p in arrays.get(key, [])]
    lines, refs = _ext_block(paths, 2)
    body = ['script = ExtResource( 1 )', 'my_id = "%s"' % set_id]
    body += ["%s = %s" % (key, _array(refs, arrays[key])) for key in SET_ARRAYS if key in arrays]
    write_text(game_root / res_path[len("res://"):],
               '[gd_resource type="Resource" format=2]\n\n'
               '[ext_resource path="res://global/item_set_data.gd" type="Script" id=1]\n'
               + "\n".join(lines) + "\n\n[resource]\n" + "\n".join(body) + "\n")
    return res_path


def write_update(game_root: Path, update_id: str, update_type: int, set_path: str,
                 dlc_data: str = None) -> str:
    res_path = "res://updates/%s.tres" % update_id
    paths = [(set_path, "Resource")] + ([(dlc_data, "Resource")] if dlc_data else [])
    lines, refs = _ext_block(paths, 2)
    body = ['script = ExtResource( 1 )', 'id = "%s"' % update_id,
            "item_set = %s" % refs[set_path], "update_type = %d" % update_type]
    if dlc_data:
        body.append("dlc_data = %s" % refs[dlc_data])
    write_text(game_root / res_path[len("res://"):],
               '[gd_resource type="Resource" format=2]\n\n'
               '[ext_resource path="res://global/update_data.gd" type="Script" id=1]\n'
               + "\n".join(lines) + "\n\n[resource]\n" + "\n".join(body) + "\n")
    return res_path


def write_item_service(game_root: Path, base_set: dict, updates=(), node_arrays=None) -> None:
    node_arrays = node_arrays or {}
    base_path = write_item_set(game_root, "base_game_set", base_set)
    update_paths = []
    for update in updates:
        set_path = write_item_set(game_root, "%s_set" % update["update_id"], update["arrays"])
        update_paths.append(write_update(game_root, update["update_id"], update["update_type"],
                                         set_path, update.get("dlc_data")))
    paths = [(base_path, "Resource")] + [(p, "Resource") for p in update_paths]
    paths += [(p, "Resource") for key in node_arrays for p in node_arrays[key]]
    lines, refs = _ext_block(paths, 2)
    body = ["script = ExtResource( 1 )",
            "base_game_item_set = %s" % refs[base_path],
            "update_data_list = %s" % _array(refs, update_paths)]
    body += ["%s = %s" % (key, _array(refs, node_arrays[key])) for key in node_arrays]
    write_text(game_root / "singletons" / "item_service.tscn",
               '[gd_scene format=2]\n\n'
               '[ext_resource path="res://singletons/item_service.gd" type="Script" id=1]\n'
               + "\n".join(lines) + '\n\n[node name="ItemService" type="Node"]\n'
               + "\n".join(body) + "\n")
