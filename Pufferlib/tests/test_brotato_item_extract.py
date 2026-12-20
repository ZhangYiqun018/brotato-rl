"""Tests for ocean/brotato/extract_items.py.

Split in two halves:

* Hermetic tests over a tiny synthetic Godot project written into a tmp dir --
  they exercise discovery/validation, the effect graph, legacy-pool derivation,
  string interning, ban lists and byte-identical regeneration without needing
  the recovered game.
* Real-source tests that run only when ``BROTATO_GAME_ROOT`` points at the
  recovered single-pack v1.2 project.
"""

from __future__ import annotations

import importlib.util
import re
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from brotato_v12_layout import GAME_ROOT, needs_game_root, write_item_service, write_text  # noqa: E402

_MODULE_PATH = ROOT / "ocean" / "brotato" / "extract_items.py"
_spec = importlib.util.spec_from_file_location("extract_items_under_test", _MODULE_PATH)
extract_items = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(extract_items)


# --------------------------------------------------------------------------
# synthetic project
# --------------------------------------------------------------------------
ITEM_SERVICE_GD = """\
extends Node

var item_groups: Dictionary = {
\t"group_a": ["item_alpha"],
}

var banned_items_for_endless = ["item_beta"]
"""

EFFECT_GD = "class_name Effect\nextends Resource\n"
NULL_EFFECT_GD = "class_name NullEffect\nextends Effect\n"
ITEM_DATA_GD = "class_name ItemData\nextends Resource\n"


_write = write_text


def _item_tres(name: str, my_id: str, tier: int, value: int, max_nb: int,
               tags, effect_paths) -> str:
    ext = ['[ext_resource path="res://items/global/item_data.gd" type="Script" id=1]']
    refs = []
    for i, path in enumerate(effect_paths, start=2):
        ext.append('[ext_resource path="%s" type="Resource" id=%d]' % (path, i))
        refs.append("ExtResource( %d )" % i)
    tag_text = ", ".join('"%s"' % t for t in tags)
    return (
        '[gd_resource type="Resource" format=2]\n\n'
        + "\n".join(ext) + "\n\n[resource]\n"
        "script = ExtResource( 1 )\n"
        'my_id = "%s"\n'
        "unlocked_by_default = true\n"
        "can_be_looted = true\n"
        'name = "%s"\n'
        "tier = %d\n"
        "value = %d\n"
        "effects = [ %s ]\n"
        "max_nb = %d\n"
        "tags = [ %s ]\n"
        "is_lockable = true\n"
        % (my_id, my_id.upper(), tier, value, ", ".join(refs), max_nb, tag_text))


def _effect_tres(script_path: str, fields: str) -> str:
    return (
        '[gd_resource type="Resource" load_steps=2 format=2]\n\n'
        '[ext_resource path="%s" type="Script" id=1]\n'
        "\n[resource]\n"
        "script = ExtResource( 1 )\n"
        "%s" % (script_path, fields)
    )


def build_project(tmp_path: Path) -> Path:
    game = tmp_path / "game"

    _write(game / "singletons" / "item_service.gd", ITEM_SERVICE_GD)
    _write(game / "items" / "global" / "effect.gd", EFFECT_GD)
    _write(game / "items" / "global" / "item_data.gd", ITEM_DATA_GD)
    _write(game / "effects" / "items" / "dummy_effect.gd", NULL_EFFECT_GD)
    _write(game / "items" / "all" / "alpha" / "alpha_effect_1.tres",
           _effect_tres("res://items/global/effect.gd",
                        'key = "stat_max_hp"\nvalue = 5\ncustom_args = [  ]\n'))
    _write(game / "items" / "all" / "alpha" / "alpha_effect_2.tres",
           _effect_tres("res://items/global/effect.gd",
                        'key = "knockback"\nvalue = -2\ncustom_args = [  ]\n'))
    _write(game / "items" / "all" / "alpha" / "alpha_data.tres",
           _item_tres("alpha", "item_alpha", 1, 65, -1, ["stat_max_hp"],
                      ["res://items/all/alpha/alpha_effect_1.tres",
                       "res://items/all/alpha/alpha_effect_2.tres"]))
    _write(game / "items" / "all" / "beta" / "beta_effect_1.tres",
           _effect_tres("res://effects/items/dummy_effect.gd",
                        'key = "knockback"\nvalue = 3\ncustom_args = [  ]\n'))
    _write(game / "items" / "all" / "beta" / "beta_data.tres",
           _item_tres("beta", "item_beta", 2, 80, 0, ["knockback"],
                      ["res://items/all/beta/beta_effect_1.tres"]))
    _write(game / "items" / "characters" / "bull" / "bull_data.tres",
           '[gd_resource type="Resource" format=2]\n\n[resource]\n'
           'wanted_tags = [ "stat_armor", "explosive" ]\n'
           'banned_item_groups = [ "group_a" ]\n'
           'banned_items = [ "item_beta" ]\n')
    _write(game / "dlcs" / "dlc_1" / "dlc_1_data.gd",
           "extends DLCData\n\nexport (float) var base_item_curse_chance: = 0.03\n"
           "export var mirror_item_price: = - 10\n")
    _write(game / "dlcs" / "dlc_1" / "items" / "gamma" / "gamma_data.tres",
           _item_tres("gamma", "item_gamma", 3, 110, 1, [], []))
    _write(game / "dlcs" / "dlc_1" / "dlc_data.tres",
           '[gd_resource type="Resource" format=2]\n\n[resource]\n'
           "base_item_curse_chance = 0.03\n")
    write_item_service(
        game,
        {"items": ["res://items/all/alpha/alpha_data.tres",
                   "res://items/all/beta/beta_data.tres"]},
        [{"update_id": "abyssal_terrors", "update_type": 0,
          "arrays": {"items": ["res://dlcs/dlc_1/items/gamma/gamma_data.tres"]},
          "dlc_data": "res://dlcs/dlc_1/dlc_data.tres"}])
    return game


def run_extract(tmp_path: Path, game: Path, tag: str = "a"):
    args = extract_items.argparse.Namespace(
        game_root=str(game),
        items_out=str(tmp_path / tag / "brotato_items.h"),
        effects_out=str(tmp_path / tag / "brotato_item_effects.h"),
        contract_out=str(tmp_path / tag / "contract.md"),
        provenance_out=str(tmp_path / tag / "prov.json"))
    return extract_items.emit_all(args)


# --------------------------------------------------------------------------
# hermetic tests
# --------------------------------------------------------------------------
def test_pool_counts_and_validation(tmp_path):
    game = build_project(tmp_path)
    data = run_extract(tmp_path, game)
    assert [row["id"] for row in data["items"]] == ["item_alpha", "item_beta", "item_gamma"]
    assert data["set_counts"] == [("base_game_set", 2), ("abyssal_terrors_set", 1)]
    assert data["items"][0]["name"] == "alpha"
    assert data["items"][0]["price"] == 65
    assert data["items"][1]["max_nb"] == 0
    assert data["items"][1]["can_be_looted"] == 1


def test_legacy_pool_is_contiguous_and_derived(tmp_path):
    game = build_project(tmp_path)
    data = run_extract(tmp_path, game)
    alpha, beta, gamma = data["items"]
    assert (alpha["first"], alpha["count"]) == (0, 1)
    assert (beta["first"], beta["count"]) == (1, 0)
    assert data["legacy"] == [(0, 5.0)]


def test_effect_graph_carries_class_and_keys(tmp_path):
    game = build_project(tmp_path)
    data = run_extract(tmp_path, game)
    strings = data["builder"].strings
    beta = data["items"][1]
    slot = data["builder"].eff_index[beta["eff_first"]]
    row = data["builder"].rows[slot]
    assert row["opcode"] == "NullEffect"
    assert strings.values[row["key"]] == "knockback"
    assert beta["count"] == 0  # knockback is not a core stat id


def test_effect_index_pool_is_consistent(tmp_path):
    game = build_project(tmp_path)
    data = run_extract(tmp_path, game)
    builder = data["builder"]
    for row in builder.rows:
        if row["sub_count"]:
            assert row["sub_first"] + row["sub_count"] <= len(builder.eff_index)
    for item in data["items"]:
        assert item["eff_first"] + item["eff_count"] <= len(builder.eff_index)
        assert item["first"] + item["count"] <= len(data["legacy"])


def test_ban_lists(tmp_path):
    game = build_project(tmp_path)
    data = run_extract(tmp_path, game)
    index = data["id_to_index"]
    assert index["item_beta"] in [index[i] for i in data["endless"]]
    assert data["bull"]["banned_items"] == ["item_beta"]
    assert data["bull"]["banned_groups"] == ["group_a"]
    assert data["bull"]["wanted"] == ["stat_armor", "explosive"]


def test_curse_constants(tmp_path):
    game = build_project(tmp_path)
    data = run_extract(tmp_path, game)
    assert data["curse"]["base_item_curse_chance"] == pytest.approx(0.03)
    assert data["curse"]["mirror_item_price"] == pytest.approx(-10.0)


def test_regeneration_is_byte_identical(tmp_path):
    game = build_project(tmp_path)
    run_extract(tmp_path, game, "one")
    names = ("brotato_items.h", "brotato_item_effects.h", "contract.md", "prov.json")
    first = {name: (tmp_path / "one" / name).read_text() for name in names}
    run_extract(tmp_path, game, "one")
    for name in names:
        assert first[name] == (tmp_path / "one" / name).read_text(), name


def test_string_interning_is_stable_and_collision_free(tmp_path):
    game = build_project(tmp_path)
    data = run_extract(tmp_path, game)
    strings = data["builder"].strings
    assert strings.values[0] == ""
    assert strings.macros[""] == "BT_ISTR_NONE"
    assert len(set(strings.macros.values())) == len(strings.macros)
    for text, sid in strings.ids.items():
        assert strings.values[sid] == text


def test_unregistered_directory_item_is_rejected(tmp_path):
    game = build_project(tmp_path)
    stray = game / "items" / "all" / "delta" / "delta_data.tres"
    _write(stray, _item_tres("delta", "item_delta", 0, 1, -1, [], []))
    with pytest.raises(extract_items.ExtractError):
        run_extract(tmp_path, game)


def test_missing_set_item_is_rejected(tmp_path):
    game = build_project(tmp_path)
    (game / "items" / "all" / "beta" / "beta_data.tres").unlink()
    with pytest.raises(extract_items.ExtractError):
        run_extract(tmp_path, game)


def test_headers_declare_both_pools(tmp_path):
    game = build_project(tmp_path)
    run_extract(tmp_path, game)
    items = (tmp_path / "a" / "brotato_items.h").read_text()
    effects = (tmp_path / "a" / "brotato_item_effects.h").read_text()
    assert "#define BT_NITEMS 3" in items
    assert "#define BT_NITEM_EFFECTS 1" in items
    assert "BT_TABLE BtItem BT_ITEMS[BT_NITEMS]" in items
    assert "BT_TABLE BtItemEffect BT_ITEM_EFFECTS[1]" in items
    assert "#define BT_NITEM_EFF_ROWS" in effects
    assert "BT_HOST_ONLY(static const char* const BT_ITEM_STR_NAMES" in effects
    # no bare integer literal is used for a float field (`.0f` discipline)
    assert " 5, }" not in items


# --------------------------------------------------------------------------
# real-source tests (opt-in)
# --------------------------------------------------------------------------
@needs_game_root
def test_real_pool_is_complete(tmp_path):
    args = extract_items.argparse.Namespace(
        game_root=GAME_ROOT,
        items_out=str(tmp_path / "brotato_items.h"),
        effects_out=str(tmp_path / "brotato_item_effects.h"),
        contract_out=str(tmp_path / "contract.md"),
        provenance_out=str(tmp_path / "prov.json"))
    data = extract_items.emit_all(args)
    assert len(data["items"]) == 294
    assert data["set_counts"] == [("base_game_set", 192), ("abyssal_terrors_set", 38),
                                  ("new_dawn_set", 8), ("paws_n_claws_set", 9),
                                  ("primal_dread_set", 47)]
    assert len(data["legacy"]) > 255          # the old 8-bit pool overflowed
    # extract_items.py:563-571 maps the two pet scene subclasses to supported rows.
    assert data["builder"].unsupported == []
    rows = {row["source"]: row for row in data["items"]}
    assert rows["res://items/all/04_primal_dread/dino_egg/dino_egg.tres"]["special"] == 2
    assert rows["res://items/all/04_primal_dread/ammosaurus/ammosaurus.tres"]["special"] == 2
    resolver = extract_items.physics.Resolver([GAME_ROOT])
    for row in data["items"]:
        assert row["source"].startswith("res://")
        assert Path(resolver.find(row["source"])).is_file()
