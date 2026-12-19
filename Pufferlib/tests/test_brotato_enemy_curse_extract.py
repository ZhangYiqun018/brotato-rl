"""Tests for ocean/brotato/extract_enemy_curse.py.

The generator emits the DLC cursed-enemy per-kind flags + tuning constants that
brotato_enemy_curse.h consumes.  These tests pin the source-derived expectations
(curse_scene_effect_behavior.gd roll gate, enemy.gd can_be_cursed,
the scene/gd tuning numbers) without re-deriving them from the C header.
"""

from __future__ import annotations

import importlib.util
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from brotato_v12_layout import GAME_ROOT, needs_game_root  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
_MODULE_PATH = ROOT / "ocean" / "brotato" / "extract_enemy_curse.py"
_spec = importlib.util.spec_from_file_location("extract_ece_under_test", _MODULE_PATH)
extract_ece = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(extract_ece)


# --------------------------------------------------------------------------
# the `key = value` / `key: type = value` / `key: = value` resolver
# --------------------------------------------------------------------------
def test_scalar_reads_plain_assignment():
    assert extract_ece._scalar("hp_boost = 150\n", "hp_boost", "x", int) == 150


def test_scalar_reads_typed_and_untyped_gdscript_assignment():
    assert extract_ece._scalar("const MAX_CURSE_HP_BOOST: int = 300\n",
                               "MAX_CURSE_HP_BOOST", "x", int) == 300
    assert extract_ece._scalar("const CURSED_ENEMIES_BONUS_GOLD: = 0.33\n",
                               "CURSED_ENEMIES_BONUS_GOLD", "x", float) == pytest.approx(0.33)


def test_scalar_raises_when_absent():
    with pytest.raises(extract_ece.physics.ExtractError):
        extract_ece._scalar("nothing here\n", "hp_boost", "x", int)


def test_render_is_stable_and_contains_the_constants():
    data = {
        "can_be_cursed": [(0, "evil_mob"), (1, "anemone")],
        "rolls": [(0, "evil_mob"), (1, "anemone")],
        "hp_boost": 150, "damage_boost": 25, "speed_boost": 15,
        "max_hp_boost": 300, "gold_bonus": 0.33,
    }
    out = extract_ece.render(data)
    assert out == extract_ece.render(data)
    assert "#define BT_CURSE_HP_BOOST 150" in out
    assert "#define BT_CURSE_DAMAGE_BOOST 25" in out
    assert "#define BT_CURSE_SPEED_BOOST 15" in out
    assert "#define BT_CURSE_MAX_CURSE_HP_BOOST 300" in out
    assert "#define BT_CURSED_ENEMIES_BONUS_GOLD 0.33f" in out
    assert out.index("BT_KIND_CAN_BE_CURSED") < out.index("BT_KIND_CURSE_ROLLS")


# --------------------------------------------------------------------------
# real-source test (opt-in)
# --------------------------------------------------------------------------
class _Args(object):
    def __init__(self, game_root):
        self.game_root = game_root


def _args():
    return _Args(GAME_ROOT)


NOT_CURSABLE = ("carnivorus_plant", "evil_mob", "evil_mob_jungle", "evil_mob_swimmer",
                "harpymimus_looter", "iron_lung", "looter", "looting_pig", "sea_pig",
                "spiky_lung")
LOOT_ALIENS = ("evil_mob", "evil_mob_jungle", "evil_mob_swimmer", "harpymimus_looter",
               "looter", "looting_pig")


@needs_game_root
def test_real_curse_tables_match_the_scenes():
    data = extract_ece.extract(_args())
    cursed = dict((stem, v) for v, stem in data["can_be_cursed"])
    rolls = dict((stem, v) for v, stem in data["rolls"])
    assert len(cursed) == 128 and len(rolls) == 128

    assert sorted(stem for stem, v in cursed.items() if v == 0) == list(NOT_CURSABLE)
    assert cursed["anemone"] == 1

    assert rolls["sea_pig"] == 1
    for stem in LOOT_ALIENS:
        assert rolls[stem] == 0, stem
    assert sum(1 for v in rolls.values() if v == 0) == 36 + len(LOOT_ALIENS)
    assert rolls["anemone"] == 1


@needs_game_root
def test_real_curse_constants_match_the_scenes():
    data = extract_ece.extract(_args())
    assert data["hp_boost"] == 150          # curse_scene_effect_behavior.tscn
    assert data["damage_boost"] == 25
    assert data["speed_boost"] == 15
    assert data["max_hp_boost"] == 300      # curse_scene_effect_behavior.gd:8
    assert data["gold_bonus"] == pytest.approx(0.33)  # curse_enemy_effect_behavior.gd:4


@needs_game_root
def test_real_header_generated_block_is_current():
    data = extract_ece.extract(_args())
    header = (ROOT / "ocean" / "brotato" / "brotato_enemy_curse.h").read_text()
    begin = header.index("/* ===================== BEGIN GENERATED =====================")
    end = header.index("/* ====================== END GENERATED ====================== */")
    end = header.index("\n", end) + 1
    assert header[begin:end] == extract_ece.render(data)
