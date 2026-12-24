#!/usr/bin/env python3
"""Export a trained PufferLib checkpoint into a portable, self-describing
artifact that the Brotato GDScript bridge can load and run.

The native trainer (``src/pufferl.cu``) is the producer.  ``weights_create``
(src/algo.cu:982-990) registers the policy parameters with
``encoder_reg_params`` -> ``decoder_reg_params`` -> ``mingru_reg_params``, and
``puf_save_weights`` (src/pufferl.cu:1722-1736) dumps
``numel(master_weights.shape)`` float32 values, where in float32 builds
``master_weights`` aliases the parameter allocation with
``shape = {params_alloc.total_elems}`` (``master_weights_setup``,
src/pufferl.cu:1766-1781 and the ``pol->param`` assignment at
src/pufferl.cu:2006-2009).  This tool reads exactly that layout, in exactly that
order, for the requested dimensions, and refuses any file that does not match.

Layout for the Brotato policy (linear encoder, MinGRU trunk, linear decoder):

    encoder.weight      [hidden, obs_size]       encoder_reg_params, algo.cu:601
    decoder.weight      [actions + 1, hidden]    decoder_reg_params, algo.cu:654
    decoder.logstd      [1, actions]             (only when --continuous)
    mingru.{0..L-1}.weight   [3 * hidden, hidden] mingru_reg_params, algo.cu:759

Weight matrices are stored row-major ``[out, in]`` and are applied as
``out = x @ W^T`` (``puf_mm``, src/algo.cu:137-146).  The decoder emits
``actions`` logits followed by a single scalar value in the last column
(``sample_logits`` reads ``logits[logits_base + fused_cols - 1]``,
src/pufferl.cu:702; ``assemble_decoder_grad`` fills the same split,
src/algo.cu:564-573).

Checkpoint packing: the file is the registered tensors concatenated in
registration order with NO padding, exactly ``params_alloc.total_elems`` float32
(``puf_save_weights`` / ``puf_load_weights_into`` walk ``alloc->regs``, src/
pufferl.cu), so the file is independent of the device image's alignment and any
shape is readable -- no alignment assumption is made here.  The device parameter
image is still 16-byte padded by ``alloc_create`` (src/pufferl.cu:257-266), and
the separate native CPU reader (``get_weights``, src/puffercpu.c:47-51) still
rounds each tensor to eight floats, so it only agrees with a packed checkpoint
when every tensor size is a whole number of 8-float blocks; ``native_reader_
matches`` reports that for consumers that run that reader.

The observation metadata is derived at export time from the *actual* core
headers (``brotato.h`` / ``brotato_core.h`` / ``brotato_state.h``): the divisors
come from the constants those headers define, and the artifact stamps their
sha256.  Nothing here hard-codes an old arena or enemy cap.

Observation width is 161 (79 core + 48 weapon + 12 shop + 2 profile + 20 shop action)
and the action space is 21 (0..8 movement, 9..14 recycle, 15..20 combine).
This is a clean cutover: a checkpoint whose encoder width is not the live core
schema is REJECTED.  There is no padding and no migration utility - an artifact
labelled with a different observation schema cannot exist here, so a stale
checkpoint can never be reused by resizing or zero-filling it.

Usage::

    # 1. train (native CUDA trainer; writes checkpoints/brotato/<run>/<step>.bin)
    ./build.sh brotato && ./puffer train --base.run_id=myrun

    # 2. export the artifact the game loads
    python3 ocean/brotato/policy/export_policy.py \
        --checkpoint checkpoints/brotato/myrun/<step>.bin \
        --output /tmp/brotato_policy.json \
        --hidden 256 --layers 2 --actions 21         # --obs-size defaults to core

    # 3. (optional) check the Godot forward against policy_reference.py:
    #    policy_reference.py fixture -> validate_forward.gd -> policy_reference.py check

The checkpoint values are float32 whichever precision the trainer ran at
(``master_weights`` is an fp32 buffer in bf16 builds too,
src/pufferl.cu:1766-1781).  ``--hidden`` must be a multiple of the 8-float
boundary for the trainer to dump and read it back consistently.
"""

from __future__ import annotations

import argparse
import ast
import base64
import configparser
import hashlib
import json
import os
import re
import struct
import sys
from pathlib import Path

FORMAT = "pufferlib-brotato-policy"
FORMAT_VERSION = 1


class ExportError(Exception):
    """The checkpoint, dimensions, or core headers are unusable."""


# LEGACY (pre-packing) reader model: before the packer landed, checkpoints were
# the device image truncated at total_elems and the native CPU reader rounded
# every tensor start to eight floats (src/puffercpu.c ``get_weights`` and
# ``puf_align8``).  Current checkpoints are packed (no padding) and the reader is
# packed too, so nothing here depends on this; it is retained to describe and
# reason about old files, and it is what the artifact's ``alignment_floats``
# metadata refers to.
ALIGNMENT_FLOATS = 8
# Byte boundary the native trainer's parameter allocator packs at
# (``total_bytes = (total_bytes + 15) & ~15``, src/pufferl.cu:241).
TRAINER_ALIGNMENT_BYTES = 16
FLOAT_BYTES = 4  # precision_t == float in PRECISION_FLOAT builds (src/pufferl.cu:39-42)

# Core headers the observation schema is read from, next to this file
# (ocean/brotato/policy/ -> ocean/brotato/).
DEFAULT_CORE_DIR = Path(__file__).resolve().parents[1]
# Every header the observation *and action* contract is read from, so the sha256
# revision and the parsed constants cover the weapon/shop/profile extension.
CORE_HEADERS = ("brotato.h", "brotato_waves.h", "brotato_items.h",
                "brotato_weapons.h", "brotato_characters.h", "brotato_state.h",
                "brotato_core.h", "brotato_weapon_observe.h",
                "brotato_weapon_inventory.h", "brotato_weapon_shop.h",
                "brotato_progression.h", "brotato_enc_layout.h", "brotato_net.cu")

# Masked-off action logits.  The trainer substitutes -1e4 (not -inf) before the
# softmax (``load_logit_masked``, src/algo.cu:1364-1371), so in-game inference
# must substitute the same value before the argmax: a masked action can then
# never win and the all-masked degenerate case lands where the trainer's own
# argmax/sample would.
MASKED_LOGIT = -1e4

_MOVE_TABLE = re.compile(r"BT_MOVE_X\s*\[\s*BT_ACTIONS\s*\]\s*=\s*\{([^}]*)\}")
_MOVE_TABLE_Y = re.compile(r"BT_MOVE_Y\s*\[\s*BT_ACTIONS\s*\]\s*=\s*\{([^}]*)\}")
# Action contract.  ids and names live in the BT_ACT_* block
# (brotato_state.h:199-212); the per-phase legality rule is bt_action_mask
# (brotato_core.h:1459-1470); the movement table is BT_MOVE_X (brotato_core.h:148).
_MOVE_TABLE = re.compile(r"BT_MOVE_X\s*\[\s*BT_ACTIONS\s*\]\s*=\s*\{([^}]*)\}")
_MOVE_TABLE_Y = re.compile(r"BT_MOVE_Y\s*\[\s*BT_ACTIONS\s*\]\s*=\s*\{([^}]*)\}")
_GUIDE_ITEMS = re.compile(
    r"BT_OBS_GUIDE_ITEMS\s*\[\s*BT_OBS_T_ITEMS\s*\]\s*=\s*\{([^}]*)\}")
# bt_action_mask's four legality loops, as expressions that must still name the
# BT_ACT_* constants (count = how often each appears).
# bt_action_mask delegates every id to bt_action_legal, which is now the single
# source of truth (brotato_core.h: bt_action_legal) for both the CPU row and the
# lane-strided GPU writer.  The legality function's clauses must still name the
# boundary constants this export reports, and the ban branch must keep the game's
# own gate (item offer + ban_mode + a remaining token, shop_item.gd:106-119).
_MASK_DELEGATION = ("bt_action_legal(s, i)", 1)
_LEGAL_CLAUSES = (("id < BT_ACT_MOVE_COUNT", 1),
                  ("s->phase == 2", 1),
                  # phase 2 with an open item box: take/recycle are the ONLY legal
                  # ids (upgrades_ui.gd:88-115), so the crate branch must exist.
                  ("s->crate_kind != BT_SHOP_NONE", 1),
                  ("id == BT_ACT_CRATE_TAKE || id == BT_ACT_CRATE_RECYCLE", 1),
                  ("id == BT_ACT_REROLL", 2),
                  ("id == BT_ACT_SKIP", 1),
                  ("id >= BT_ACT_RECYCLE0 && id < BT_ACT_RECYCLE0 + 6", 1),
                  ("id >= BT_ACT_COMBINE0 && id < BT_ACT_COMBINE0 + 6", 1),
                  ("id >= BT_ACT_LOCK0 && id < BT_ACT_LOCK0 + 4", 1),
                  ("id >= BT_ACT_BAN0 && id < BT_ACT_BAN0 + 4", 1),
                  # rl_progress.gd:312-324 applies these gates to the live shop.
                  ("bt_wshop_all_locked(s)", 1),
                  ("bt_wshop_lock_current_weapons(s)", 2),
                  ("bt_shop_offer_is_lockable(s, slot) && !bt_wshop_lock_cap_reached(s, slot)", 1),
                  ("s->shop_kind[slot] != BT_SHOP_ITEM", 1),
                  ("s->ban_mode && s->ban_tokens > 0", 1),
                  ("id >= BT_ACT_STEAL0 && id < BT_ACT_STEAL0 + 4", 1))

_MOVE_NAMES = ("hold", "north", "north_east", "east", "south_east", "south",
               "south_west", "west", "north_west")
# DLC 2 mechanization ids (brotato_state.h), appended after the crate pair.
_MECA_ACTS = ("BT_ACT_BUY_OPT1_0", "BT_ACT_DISMANTLE0", "BT_ACT_MECHANIZE0",
              "BT_ACT_CRATE_TAKE_OPT1")
_STEAL_ACT = "BT_ACT_STEAL0"


def _meca_span(bounds: dict, slots: int, actions: int):
    """(first, last) of the DLC 2 ids, or None when the core has none; refuses a
    layout that is not buy-option-1 x4, dismantle x4, mechanize x2*slots, crate
    option 1 (optionally followed by steal x4)."""
    if not all(name in bounds for name in _MECA_ACTS):
        return None
    first = bounds["BT_ACT_BUY_OPT1_0"]
    take1 = bounds["BT_ACT_CRATE_TAKE_OPT1"]
    if (first != bounds["BT_ACT_CRATE_RECYCLE"] + 1
            or bounds["BT_ACT_DISMANTLE0"] != first + 4
            or bounds["BT_ACT_MECHANIZE0"] != first + 8
            or take1 != first + 8 + 2 * slots):
        raise ExportError("DLC 2 action layout bounds disagree: %r (actions=%d)" % (bounds, actions))
    if _STEAL_ACT in bounds:
        steal0 = bounds[_STEAL_ACT]
        if steal0 != take1 + 1 or steal0 + 3 != actions - 1:
            raise ExportError("steal action layout bounds disagree: %r (actions=%d)" % (bounds, actions))
    elif take1 != actions - 1:
        raise ExportError("DLC 2 action layout bounds disagree: %r (actions=%d)" % (bounds, actions))
    return first, take1


def _func_body(text: str, name: str) -> str:
    # Callers pass the DEFINITION's return type + name + "(BT_DEVICE", because the
    # header also forward-declares the helper early (and bt_action_legal's name
    # recurs at its call site inside bt_action_mask), so the FIRST occurrence of
    # a bare name is not the body: the last one with that signature is.
    start = text.rfind(name)
    if start < 0:
        return ""
    end = text.find("\n}", start)
    return text[start:end if end >= 0 else len(text)]


def _count_initializers(text: str, pattern, what: str) -> int:
    match = pattern.search(text)
    if match is None:
        raise ExportError(
            "cannot read %s from the core sources; the exported action map "
            "would be a guess, so this export is refused" % what)
    return len([v for v in match.group(1).split(",") if v.strip()])


def parse_all_items(sources: dict) -> list:
    """Names of all BT_NITEMS items from brotato_items.h, in canonical table order."""
    text = sources.get("brotato_items.h", "")
    rows = re.findall(r"#define\s+BT_ITEM_IDX_([A-Z0-9_]+)\s+(\d+)\b", text)
    if not rows:
        raise ExportError("brotato_items.h does not define BT_ITEM_IDX_*; "
                          "cannot name the owned-item observation fields")
    ordered = sorted(((int(idx), name.lower()) for name, idx in rows), key=lambda x: x[0])
    return [name for _, name in ordered]


def parse_guide_items(sources: dict) -> list:
    """Backward-compatible helper returning all canonical item names for v6."""
    match = _GUIDE_ITEMS.search(sources.get("brotato_core.h", ""))
    if match is None:
        match = _GUIDE_ITEMS.search(sources.get("brotato_state.h", ""))
    if match is None:
        return parse_all_items(sources)
    names = []
    for entry in match.group(1).split(","):
        entry = entry.strip()
        if not entry:
            continue
        if not entry.startswith("BT_ITEM_IDX_"):
            raise ExportError("BT_OBS_GUIDE_ITEMS contains %r, which is not an "
                              "owned-item index" % entry)
        names.append(entry.replace("BT_ITEM_IDX_", "").lower())
    return names


def parse_action_bounds(defined: dict, sources: dict, is_fast: bool = False) -> dict:
    """Read the live action contract out of the core sources.

    Ids/names come from the ``BT_ACT_*`` block (brotato_state.h:199-212), the
    phase legality rule from ``bt_action_mask`` (brotato_core.h:1459-1470) whose
    loops must still name those constants, and the movement table from
    ``BT_MOVE_X`` (brotato_core.h:148) which must agree with
    ``BT_ACT_MOVE_COUNT``.  Raises ExportError rather than describing a space the
    core does not implement.
    """
    if defined.get("BT_ACT_NON_COLLIDING"):
        wanted = ("BT_ACT_MOVE_COUNT", "BT_ACT_BUY0", "BT_ACT_REROLL", "BT_ACT_SKIP",
                  "BT_ACT_RECYCLE0", "BT_ACT_BAN0", "BT_ACT_LVL0",
                  "BT_ACT_CRATE_TAKE", "BT_ACT_CRATE_RECYCLE",
                  "BT_SHOP_NONE", "BT_SHOP_ITEM")
    else:
        wanted = ("BT_ACT_MOVE_COUNT", "BT_ACT_BUY0", "BT_ACT_REROLL", "BT_ACT_SKIP",
                  "BT_ACT_RECYCLE0", "BT_ACT_COMBINE0", "BT_ACT_LOCK0", "BT_ACT_BAN0",
                  "BT_ACT_CRATE_TAKE", "BT_ACT_CRATE_RECYCLE",
                  # named by the lock/ban conditionals this exporter emits
                  "BT_SHOP_NONE", "BT_SHOP_ITEM")
    absent = [name for name in wanted if name not in defined]
    if absent:
        raise ExportError(
            "the core headers do not define %s; the action contract changed "
            "and this export is refused" % ", ".join(absent))
    move = int(defined["BT_ACT_MOVE_COUNT"])
    core = sources.get("brotato_core.h", "")
    if not is_fast:
        table_x = _count_initializers(core, _MOVE_TABLE, "the movement table")
        table_y = _count_initializers(core, _MOVE_TABLE_Y, "the movement table")
        if table_x != table_y or table_x != move:
            raise ExportError(
                "BT_MOVE_X has %d entries, BT_MOVE_Y %d, BT_ACT_MOVE_COUNT %d; the "
                "movement action table is inconsistent" % (table_x, table_y, move))
    mask_body = _func_body(core, "void bt_action_mask(BT_DEVICE")
    if not mask_body:
        raise ExportError("brotato_core.h does not define bt_action_mask; "
                          "cannot read the per-phase legality rule")
    legal_body = _func_body(core, "int bt_action_legal(BT_DEVICE")
    if not legal_body:
        raise ExportError("brotato_core.h does not define bt_action_legal; the "
                          "per-id legality rule cannot be read")
    if not is_fast:
        for expr, count in (_MASK_DELEGATION,) + _LEGAL_CLAUSES:
            body = mask_body if expr == _MASK_DELEGATION[0] else legal_body
            if body.count(expr) != count:
                raise ExportError(
                    "the action-legality rule no longer names %r (%d occurrences, "
                    "expected %d); the artifact's per-phase legality must be "
                    "re-derived from the new rule"
                    % (expr, body.count(expr), count))
    bounds = {name: int(defined[name]) for name in wanted}
    if "BT_ACT_LOCK0" in defined:
        bounds["BT_ACT_LOCK0"] = int(defined["BT_ACT_LOCK0"])
    for name in _MECA_ACTS:
        if name in defined:
            bounds[name] = int(defined[name])
    if _STEAL_ACT in defined:
        bounds[_STEAL_ACT] = int(defined[_STEAL_ACT])
    bounds["move_count"] = move
    if defined.get("BT_ACT_NON_COLLIDING"):
        bounds["non_colliding"] = 1
    return bounds


def build_clean_action_mask(actions: int, bounds: dict, phase_index: int,
                            crate_index: int) -> dict:
    move = bounds["move_count"]
    buy0 = bounds["BT_ACT_BUY0"]
    reroll = bounds["BT_ACT_REROLL"]
    ban0 = bounds["BT_ACT_BAN0"]
    lvl0 = bounds["BT_ACT_LVL0"]
    take = bounds["BT_ACT_CRATE_TAKE"]
    crate_recycle = bounds["BT_ACT_CRATE_RECYCLE"]
    shop_ranges = [[buy0, ban0 + 3]]
    if "BT_ACT_LOCK0" in bounds and bounds["BT_ACT_LOCK0"] >= crate_recycle + 1:
        lock0 = bounds["BT_ACT_LOCK0"]
        shop_ranges.append([lock0, lock0 + 3])
    return {
        "mode": "live_ui",
        "width": actions,
        "masked_logit": MASKED_LOGIT,
        "source": "bt_action_legal (ocean/brotato_fast/brotato_fast_core.h) + "
                  "direct live UI mask in rl_progress.gd",
        "legal_by_phase": {
            "0_combat": [[0, move - 1]],
            "1_shop": shop_ranges,
            "2_level_up": [[reroll, reroll], [lvl0, lvl0 + 3]],
            "2_crate": [[take, crate_recycle]],
        },
        "conditionals": [],
        "phase_field_index": phase_index,
        "selectors": [{
            "phase": 2,
            "use": "2_crate",
            "when_nonzero": {"field": "loadout.crate_open", "index": crate_index},
        }],
    }


def build_action_mask(actions: int, bounds: dict, phase_index: int,
                      crate_index: int, kind_field: int, kind_stride: int,
                      buyable_field: int, buyable_stride: int,
                      reroll_available_field: int, weapon_id_field: int,
                      weapon_id_stride: int, ban_field: int,
                      level_up_present_field: int, gold_field: int,
                      lvl_reroll_price_field: int,
                      steals_field: int | None = None,
                      steal_chance_field: int | None = None,
                      weapon_can_combine_field: int | None = None,
                      shop_meca_field: int | None = None,
                      shop_meca_stride: int = 7,
                      wpn_meca_field: int | None = None,
                      wpn_meca_stride: int = 8,
                      crate_can_take_opt1_field: int | None = None,
                      char_field: int | None = None,
                      fisherman_obs_val: int | None = None,
                      shop_id_lo_field: int | None = None,
                      shop_id_lo_stride: int = 3,
                      shop_id_hi_field: int | None = None,
                      shop_id_hi_stride: int = 1,
                      bait_id_lo: int | None = None,
                      bait_id_hi: int | None = None) -> dict:
    """Per-phase legality + the state-dependent rules, straight from the core's
    single legality function (``bt_action_legal``, brotato_core.h; the mask
    function just delegates to it).

    ``phase_index``/``crate_index`` are the positions of the ``phase`` and
    ``crate.offer_kind`` observation fields, and ``kind_field``/``kind_stride``
    the first typed-offer-kind field and its stride (``shop%d.offer_type``), so a
    consumer can apply every rule without hard-coding an index.

    ``conditionals`` carry every id whose legality depends on live state the
    observation exposes, so a consumer's mask equals the core's ``bt_action_legal``
    for the state the observation describes.  Each entry is scoped to a
    ``legal_by_phase`` clause (so the crate clause REPLACES the level-up rules
    while a box is open, exactly like bt_action_legal) and holds a list of
    ANDed ``tests``; an id is legal iff EVERY test passes:

      ``{"op": "nonzero"|"equals", "field_base", "field_stride", "value"?}``
          observation[field_base + field_stride*k] (nonzero / == value)
      ``{"op": "block_duplicate", "field_base", "field_stride", "count"}``
          a second slot in the block carries the same value (bt_weapon_can_combine)
      ``{"op": "block_count_gte", "field_base", "field_stride", "count", "value"}``
          at least `value` nonzero entries in the block (the level-up reroll)
      ``{"op": "ge", "field", "other", "scale"}``
          observation[field] >= observation[other] * scale (gold vs the price)

    The per-id source of each conditional:
      buy ``buy0+i``        obs ``shop<i>.buyable`` (eligibility AND affordability
                            AND the purchase delay: bt_action_legal's four gates)
      reroll                obs ``shop.reroll_available``
      recycle ``recycle0+i`` obs ``weapon<i>.id`` != 0 (a weapon is in the slot)
      combine ``combine0+i`` obs ``weapon<i>.id`` equals ANOTHER slot's id in the
                            same block (bt_weapon_can_combine: a second copy)
      lock ``lock0+i``      obs ``shop<i>.offer_type`` != 0 (a live offer)
      ban ``ban0+i``        obs ``shop<i>.offer_type`` == BT_SHOP_ITEM AND the
                            ban-token budget field != 0 (ban_mode && ban_tokens > 0)
      level-up ``0+i``      the level-up presence field != 0 (lvl_offers[i] != 0)
      level-up reroll       at least two presence fields set AND gold >= price
    """
    move = bounds["move_count"]
    reroll, skip = bounds["BT_ACT_REROLL"], bounds["BT_ACT_SKIP"]
    buy0 = bounds["BT_ACT_BUY0"]
    recycle0, combine0, lock0, ban0 = (
        bounds["BT_ACT_RECYCLE0"], bounds["BT_ACT_COMBINE0"],
        bounds["BT_ACT_LOCK0"], bounds["BT_ACT_BAN0"])
    take, crate_recycle = bounds["BT_ACT_CRATE_TAKE"], bounds["BT_ACT_CRATE_RECYCLE"]
    combine_end = lock0 - 1     # combine spans the weapon slots; lock starts next
    mask = {
        "width": actions,
        "masked_logit": MASKED_LOGIT,
        "source": "bt_action_legal, ocean/brotato/brotato_core.h (bt_action_mask "
                  "delegates to it)",
        # The ranges are the ids that can be legal in that clause at all; the
        # per-slot refinements the ranges cannot express are in `conditionals`.
        "legal_by_phase": {
            "0_combat": [[0, move - 1]],
            "1_shop": [[0, reroll], [skip, combine_end]],
            # phase 2 with no item box open
            "2_level_up": [[0, reroll]],
            # phase 2 with an open item box: the take/recycle pair ONLY
            "2_crate": [[take, crate_recycle]],
        },
        "conditionals": [
            # buy i: the observation's own buyable flag already folds
            # eligibility, affordability and the purchase-delay timer
            # (bt_action_legal's four gates, brotato_core.h).
            {"clause": "1_shop", "id_base": buy0, "count": reroll - buy0,
             "tests": [{"op": "nonzero", "field_base": buyable_field,
                        "field_stride": buyable_stride}]},
            # reroll: affordability/free state as the observer reports it
            {"clause": "1_shop", "id_base": reroll, "count": 1,
             "tests": [{"op": "nonzero", "field_base": reroll_available_field,
                        "field_stride": 0}]},
            # recycle i: the slot holds a weapon
            {"clause": "1_shop", "id_base": recycle0, "count": combine0 - recycle0,
             "tests": [{"op": "nonzero", "field_base": weapon_id_field,
                        "field_stride": weapon_id_stride}]},
            # combine i: exact bt_weapon_can_combine flag when exposed in v7 (W12),
            # falling back to block_duplicate for older layouts.
            {"clause": "1_shop", "id_base": combine0, "count": lock0 - combine0,
             "tests": ([{"op": "nonzero", "field_base": weapon_can_combine_field,
                         "field_stride": 1}]
                       if weapon_can_combine_field is not None else
                       [{"op": "block_duplicate", "field_base": weapon_id_field,
                         "field_stride": weapon_id_stride, "count": lock0 - combine0}])},
            # lock i: a live offer in the slot
            {"clause": "1_shop", "id_base": lock0, "count": ban0 - lock0,
             "tests": [{"op": "nonzero", "field_base": kind_field,
                        "field_stride": kind_stride}]},
            # ban i: an ITEM offer (weapons cannot be banned), a token left,
            # and not Fisherman's unbannable Bait (brotato_weapon_shop.h:505-509).
            {"clause": "1_shop", "id_base": ban0, "count": take - ban0,
             "tests": ([{"op": "equals", "value": bounds["BT_SHOP_ITEM"],
                         "field_base": kind_field, "field_stride": kind_stride},
                        {"op": "nonzero", "field_base": ban_field,
                         "field_stride": 0}]
                       + ([{"op": "not_split_id_when",
                            "field": char_field, "value": fisherman_obs_val,
                            "field_base": shop_id_lo_field,
                            "field_stride": shop_id_lo_stride,
                            "hi_base": shop_id_hi_field,
                            "hi_stride": shop_id_hi_stride,
                            "id_lo": bait_id_lo, "id_hi": bait_id_hi}]
                          if (char_field is not None
                              and fisherman_obs_val is not None
                              and shop_id_lo_field is not None
                              and shop_id_hi_field is not None
                              and bait_id_lo is not None
                              and bait_id_hi is not None) else []))},
            # level-up i: the slot holds a real offer (the presence field is the
            # unambiguous sim-side marker; the empty slot no longer aliases it)
            {"clause": "2_level_up", "id_base": buy0, "count": reroll - buy0,
             "tests": [{"op": "nonzero", "field_base": level_up_present_field,
                        "field_stride": 1}]},
            # level-up reroll: more than one offer AND gold >= the reroll price
            # (upgrades_ui_player_container.gd:71 hides the button for one offer;
            # obs[gold_field] is materials/100, obs[lvl_reroll_price_field] the
            # raw price, so compare them in the same 0.01 scale to stay exact)
            {"clause": "2_level_up", "id_base": reroll, "count": 1,
             "tests": [{"op": "block_count_gte", "value": 2,
                        "field_base": level_up_present_field, "field_stride": 1,
                        "count": reroll - buy0},
                       {"op": "ge", "field": gold_field,
                        "other": lvl_reroll_price_field, "scale": 0.01}]},
        ],
        "phase_field_index": phase_index,
        "selectors": [{
            "phase": 2,
            "use": "2_crate",
            "when_nonzero": {"field": "crate.offer_kind", "index": crate_index},
        }],
        "note": ("the mask is NOT part of the observation (Agent.action_mask, "
                 "src/pufferenv.h:29; published by brotato.h puf_reset/puf_step). "
                 "Resolve the clause from observation[phase_field_index] plus the "
                 "selectors, take that clause's legal_by_phase ranges, then apply "
                 "every `conditionals` entry whose clause matches: those ids are "
                 "masked unless every test in the entry passes "
                 "(observation[field_base + field_stride*k] for the id k-th). "
                 "Masked-off logits become masked_logit before the argmax, exactly "
                 "as the trainer does before its softmax (src/algo.cu:1364-1371), "
                 "and masked ids are no-ops in the core too."),
        "unobservable_conditions": (
            "" if weapon_can_combine_field is not None else
            "One bt_action_legal condition is still not expressible from the "
            "observation: bt_weapon_can_combine also needs "
            "bt_weapon_upgrades(id) != BT_WEAPON_NONE and bt_weapon_tier(id) < "
            "bt_weapon_max_tier(s) (brotato_weapon_inventory.h:752-754), neither "
            "of which is observed (the first is a static property of the weapon "
            "table, the second a run stat), so a combine whose duplicate exists "
            "but which is maxed or has no upgrade path reads legal here while the "
            "sim no-ops it (bt_wshop_combine re-checks can_combine, "
            "brotato_weapon_shop.h); close it with a per-weapon "
            "`has_upgrade_path` flag plus the run's max tier in the schema."),
    }
    if all(name in bounds for name in _MECA_ACTS):
        first = bounds["BT_ACT_BUY_OPT1_0"]
        dis0 = bounds["BT_ACT_DISMANTLE0"]
        mech0 = bounds["BT_ACT_MECHANIZE0"]
        take1 = bounds["BT_ACT_CRATE_TAKE_OPT1"]
        if (shop_meca_field is not None and wpn_meca_field is not None
                and crate_can_take_opt1_field is not None):
            # Buy offer with EffectOption 1 (31..34): buyable AND is_meca.
            mask["conditionals"].append(
                {"clause": "1_shop", "id_base": first, "count": 4,
                 "tests": [{"op": "nonzero", "field_base": buyable_field,
                            "field_stride": buyable_stride},
                           {"op": "nonzero", "field_base": shop_meca_field,
                            "field_stride": shop_meca_stride}]})
            # Dismantle meca offer (35..38): shop<i>.can_dismantle.
            mask["conditionals"].append(
                {"clause": "1_shop", "id_base": dis0, "count": 4,
                 "tests": [{"op": "nonzero", "field_base": shop_meca_field + 2,
                            "field_stride": shop_meca_stride}]})
            # Mechanize owned weapon slot k option 0/1 (39..50): weapon<k>.can_mechanize.
            n_wpn = (take1 - mech0) // 2
            for k in range(n_wpn):
                mask["conditionals"].append(
                    {"clause": "1_shop", "id_base": mech0 + 2 * k, "count": 2,
                     "tests": [{"op": "nonzero",
                                "field_base": wpn_meca_field + k * wpn_meca_stride + 3,
                                "field_stride": 0}]})
            # Crate weapon take with EffectOption 1 (51): crate.can_take_opt1.
            mask["conditionals"].append(
                {"clause": "2_crate", "id_base": take1, "count": 1,
                 "tests": [{"op": "nonzero", "field_base": crate_can_take_opt1_field,
                            "field_stride": 0}]})
        else:
            mask["conditionals"].append(
                {"clause": "1_shop", "id_base": first, "count": take1 - first + 1,
                 "tests": [{"op": "equals", "value": -1, "field_base": phase_index,
                            "field_stride": 0}]})
            mask["unobservable_conditions"] += (
                " The DLC 2 ids %d..%d (buy with EffectOption 1, dismantle, "
                "mechanize, crate option 1) stay masked in this artifact until the "
                "observation reports meca offers, meca parts and the mechanize "
                "previews." % (first, take1))
    if _STEAL_ACT in bounds and steals_field is not None and steal_chance_field is not None:
        steal0 = bounds[_STEAL_ACT]
        mask["conditionals"].append(
            {"clause": "1_shop", "id_base": steal0, "count": 4,
             "tests": [{"op": "nonzero", "field_base": steals_field,
                        "field_stride": 0},
                       {"op": "nonzero", "field_base": steal_chance_field,
                        "field_stride": 1}]})
    return mask


def build_action_map(actions: int, slots: int, bounds: dict) -> dict:
    """Name the live action space, refusing anything the core does not cover."""
    move = bounds["move_count"]
    if move > len(_MOVE_NAMES):
        raise ExportError("the movement table has %d entries but only %d "
                          "directions are named" % (move, len(_MOVE_NAMES)))
    def span(first, last, name):
        return {"%d" % first if first == last else "%d-%d" % (first, last): name}

    if bounds.get("non_colliding"):
        buy = bounds["BT_ACT_BUY0"]
        reroll = bounds["BT_ACT_REROLL"]
        skip = bounds["BT_ACT_SKIP"]
        recycle0 = bounds["BT_ACT_RECYCLE0"]
        ban0 = bounds["BT_ACT_BAN0"]
        lvl0 = bounds["BT_ACT_LVL0"]
        take = bounds["BT_ACT_CRATE_TAKE"]
        crate_recycle = bounds["BT_ACT_CRATE_RECYCLE"]
        lock0 = bounds.get("BT_ACT_LOCK0")
        has_lock = (lock0 is not None and lock0 == crate_recycle + 1 and lock0 + 3 == actions - 1)
        if (buy != move or reroll != buy + 4 or skip != reroll + 1
                or recycle0 != skip + 1 or ban0 != recycle0 + slots
                or lvl0 != ban0 + 4 or take != lvl0 + 4
                or crate_recycle != take + 1
                or (not has_lock and crate_recycle != actions - 1)):
            raise ExportError("non-colliding action layout bounds disagree: %r (actions=%d)" % (bounds, actions))
        combat = {str(i): name for i, name in enumerate(_MOVE_NAMES[:move])}
        combat.update(span(move, actions - 1, "masked_in_combat"))
        shop = span(0, move - 1, "masked_in_shop")
        shop.update(span(buy, buy + 3, "buy_offer"))
        shop.update(span(reroll, reroll, "reroll"))
        shop.update(span(skip, skip, "skip"))
        shop.update(span(recycle0, ban0 - 1, "combine_or_recycle_weapon_slot"))
        shop.update(span(ban0, lvl0 - 1, "ban_offer"))
        if has_lock:
            shop.update(span(lvl0, crate_recycle, "masked_in_shop"))
            shop.update(span(lock0, lock0 + 3, "lock_offer"))
        else:
            shop.update(span(lvl0, actions - 1, "masked_in_shop"))
        level_up = span(0, reroll - 1, "masked_in_level_up")
        level_up.update(span(reroll, reroll, "reroll_offers"))
        level_up.update(span(reroll + 1, lvl0 - 1, "masked_in_level_up"))
        level_up.update(span(lvl0, take - 1, "choose_offer"))
        level_up.update(span(take, take, "take_crate_item"))
        level_up.update(span(crate_recycle, crate_recycle, "recycle_crate_item"))
        if has_lock:
            level_up.update(span(lock0, actions - 1, "masked_in_level_up"))
        return {"head0": {"combat": combat, "shop": shop, "level_up": level_up}}

    buy, reroll = bounds["BT_ACT_BUY0"], bounds["BT_ACT_REROLL"]
    skip = bounds["BT_ACT_SKIP"]
    recycle0, combine0 = bounds["BT_ACT_RECYCLE0"], bounds["BT_ACT_COMBINE0"]
    lock0, ban0 = bounds["BT_ACT_LOCK0"], bounds["BT_ACT_BAN0"]
    take, crate_recycle = bounds["BT_ACT_CRATE_TAKE"], bounds["BT_ACT_CRATE_RECYCLE"]
    if buy != 0 or not buy < reroll < skip < recycle0:
        raise ExportError("shop action order is unexpected (buy0=%d, reroll=%d, "
                          "skip=%d, recycle0=%d)" % (buy, reroll, skip, recycle0))
    if recycle0 != move:
        raise ExportError("weapon recycle actions start at %d but the movement "
                          "table ends at %d" % (recycle0, move))
    if combine0 - recycle0 != slots or lock0 - combine0 != slots:
        raise ExportError(
            "recycle/combine spans are %d/%d but the live weapon slot count is "
            "%d" % (combine0 - recycle0, lock0 - combine0, slots))
    if ban0 - lock0 != 4 or take - ban0 != 4 or crate_recycle != take + 1:
        raise ExportError(
            "lock/ban/crate spans are %d/%d/%d; the shop has four offer slots "
            "and two crate ids" % (ban0 - lock0, take - ban0, crate_recycle - take))
    meca = _meca_span(bounds, slots, actions)
    if meca is None and crate_recycle != actions - 1:
        raise ExportError(
            "the core's last action id is %d (BT_ACT_CRATE_RECYCLE, "
            "brotato_state.h) but BT_ACTIONS is %d; the action space and the "
            "decode disagree" % (crate_recycle, actions))
    last = crate_recycle

    combat = {str(i): name for i, name in enumerate(_MOVE_NAMES[:move])}
    combat.update(span(move, actions - 1, "masked_in_combat"))
    shop = span(buy, buy + 3, "buy_offer")
    shop.update(span(reroll, reroll, "reroll"))
    shop.update(span(reroll + 1, skip - 1, "masked_in_shop"))
    shop.update(span(skip, skip, "skip"))
    shop.update(span(recycle0, combine0 - 1, "recycle_weapon_slot"))
    shop.update(span(combine0, lock0 - 1, "combine_weapon_slot"))
    shop.update(span(lock0, ban0 - 1, "lock_offer"))
    shop.update(span(ban0, take - 1, "ban_offer"))
    shop.update(span(take, last, "masked_in_shop"))
    level_up = span(buy, buy + 3, "choose_offer")
    level_up.update(span(reroll, reroll, "reroll_offers"))
    if reroll + 1 <= take - 1:
        level_up.update(span(reroll + 1, take - 1, "masked_in_level_up"))
    level_up.update(span(take, take, "take_crate_item"))
    level_up.update(span(crate_recycle, crate_recycle, "recycle_crate_item"))
    if meca is not None:
        buy1, dis0 = bounds["BT_ACT_BUY_OPT1_0"], bounds["BT_ACT_DISMANTLE0"]
        mech0, take1 = bounds["BT_ACT_MECHANIZE0"], bounds["BT_ACT_CRATE_TAKE_OPT1"]
        shop.update(span(buy1, buy1 + 3, "buy_offer_option_1"))
        shop.update(span(dis0, dis0 + 3, "dismantle_offer"))
        shop.update(span(mech0, take1 - 1, "mechanize_weapon_slot_option"))
        shop.update(span(take1, take1, "masked_in_shop"))
        level_up.update(span(buy1, take1 - 1, "masked_in_level_up"))
        level_up.update(span(take1, take1, "take_crate_item_option_1"))
    if _STEAL_ACT in bounds:
        steal0 = bounds[_STEAL_ACT]
        shop.update(span(steal0, steal0 + 3, "steal_offer"))
        level_up.update(span(steal0, steal0 + 3, "masked_in_level_up"))
    return {"head0": {"combat": combat, "shop": shop, "level_up": level_up}}


# ---------------------------------------------------------------------------
# Core-derived observation schema
# ---------------------------------------------------------------------------

_NUM_SUFFIX = re.compile(r"(?<=\d)[fFuU]+\b")
_NUM_OR_EXPR = re.compile(r"^[0-9A-Za-z_\s+\-*/().<>&|]+$")
_IDENT = re.compile(r"[A-Za-z_]\w*")


def _strip_comments(line: str) -> str:
    line = re.sub(r"/\*.*?\*/", " ", line)
    line = re.sub(r"//.*$", " ", line)
    return line


def _join_continuations(text: str) -> str:
    return text.replace("\\\r\n", " ").replace("\\\n", " ")


def _eval_c_ast(node, ns: dict):
    if isinstance(node, ast.Expression):
        return _eval_c_ast(node.body, ns)
    if isinstance(node, ast.Constant) and isinstance(node.value, (int, float)) and not isinstance(node.value, bool):
        return node.value
    if isinstance(node, ast.Name):
        return ns[node.id]
    if isinstance(node, ast.UnaryOp):
        v = _eval_c_ast(node.operand, ns)
        if isinstance(node.op, ast.UAdd):
            return +v
        if isinstance(node.op, ast.USub):
            return -v
        raise ValueError("unsupported unary op")
    if isinstance(node, ast.BinOp):
        l = _eval_c_ast(node.left, ns)
        r = _eval_c_ast(node.right, ns)
        if isinstance(node.op, ast.Add):
            return l + r
        if isinstance(node.op, ast.Sub):
            return l - r
        if isinstance(node.op, ast.Mult):
            return l * r
        if isinstance(node.op, ast.Div):
            # C integer division truncates toward zero; keep float division when either side is float.
            if isinstance(l, int) and isinstance(r, int):
                return int(l / r)
            return l / r
        if isinstance(node.op, ast.LShift) and isinstance(l, int) and isinstance(r, int):
            return l << r
        if isinstance(node.op, ast.RShift) and isinstance(l, int) and isinstance(r, int):
            return l >> r
        if isinstance(node.op, ast.BitAnd) and isinstance(l, int) and isinstance(r, int):
            return l & r
        if isinstance(node.op, ast.BitOr) and isinstance(l, int) and isinstance(r, int):
            return l | r
        raise ValueError("unsupported binary op")
    raise ValueError("unsupported AST node")


def _parse_defines(text: str, seed: dict | None = None) -> dict:
    """Evaluate the numeric/expression ``#define BT_*`` values in a header.

    Only pure arithmetic expressions over already-known ``BT_*`` names are
    accepted; anything else (function-like macros, string macros, type
    aliases) is skipped, so this can never invent a value.
    """
    ns: dict = dict(seed) if seed else {}
    for raw in _join_continuations(text).splitlines():
        line = _strip_comments(raw).strip()
        m = re.match(r"#define\s+([A-Za-z_]\w*)\s+(.*)$", line)
        if not m:
            continue
        name, expr = m.group(1), m.group(2).strip()
        if not (name.startswith("BT_") or name.startswith("BTF_")):
            continue
        expr = _NUM_SUFFIX.sub("", expr)
        if not expr or not _NUM_OR_EXPR.match(expr):
            continue
        if not set(_IDENT.findall(expr)) <= set(ns):
            continue
        try:
            tree = ast.parse(expr, mode="eval")
            value = _eval_c_ast(tree, ns)
        except Exception:
            continue
        if isinstance(value, (int, float)) and not isinstance(value, bool):
            ns[name] = value
    return ns


def brotato_encoder_cont_map(enc: dict) -> list[int]:
    """Build dense continuous obs index -> raw obs index map matching brotato_net.cu."""
    obs_size = int(enc["obs_size"])
    hi_base = int(enc["hi_base"])
    hi_count = int(enc["hi_count"])
    enkind_base = int(enc["enkind_base"])
    enkind_count = int(enc["enkind_count"])
    char_idx = int(enc["char_idx"])
    crate_id = int(enc["crate_id"])
    wpn_base = int(enc["wpn_base"])
    wpn_stride = int(enc["wpn_stride"])
    weapon_slots = int(enc["weapon_slots"])
    shop_base = int(enc["shop_base"])
    shop_stride = int(enc["shop_stride"])
    shop_slots = int(enc["shop_slots"])

    cont = []
    for col in range(obs_size):
        if hi_base <= col < hi_base + hi_count:
            continue
        if enkind_base <= col < enkind_base + enkind_count:
            continue
        if col == char_idx or col == crate_id:
            continue
        if wpn_base <= col < wpn_base + weapon_slots * wpn_stride:
            if (col - wpn_base) % wpn_stride == 0:
                continue
        if shop_base <= col < shop_base + shop_slots * shop_stride:
            if (col - shop_base) % shop_stride == 1:
                continue
        cont.append(col)
    return cont


def encode_brotato_encoder_spec(enc: dict) -> str:
    """Serialize brotato_emb encoder config for bt_enc_parse_spec (brotato_enc_cpu.h)."""
    fields = (
        "obs_size", "emb_dim",
        "char_rows", "wpn_rows", "item_rows", "enemy_rows",
        "wpn_base", "wpn_stride", "weapon_slots",
        "shop_base", "shop_stride", "shop_slots",
        "char_idx", "crate_kind", "crate_id",
        "hi_base", "hi_count", "hi_wpn_base", "hi_shop_base", "hi_crate_idx",
        "enkind_base", "enkind_count",
        "id_hi_shift", "shop_item_kind", "shop_weapon_kind",
        "ncat_slots", "nraw_id_cols", "cont_dim",
        "emb_total", "packed_raw", "packed_dim",
    )
    return "v1:" + ",".join(str(int(enc[k])) for k in fields)


def parse_brotato_encoder(defined: dict, sources: dict) -> dict:
    """Parse brotato_net.cu encoder layout constants and verify parameter registration order."""
    net_src = sources.get("brotato_net.cu", "")
    if not net_src:
        raise ExportError("brotato_net.cu not loaded; cannot derive embedding encoder layout")

    required = (
        "BT_OBS_SIZE", "BT_OBS_ID_HI_SHIFT", "BT_OBS_T_ID_HI", "BT_OBS_T_V7_ENKIND",
        "BT_WEAPON_SLOTS", "BT_SHOP_ITEM", "BT_SHOP_WEAPON",
        "BT_NCHARACTERS", "BT_NWEAPONS", "BT_NITEMS", "BT_NKINDS",
        "BT_ENC_EMB_D", "BT_ENC_CHAR_ROWS", "BT_ENC_WPN_ROWS", "BT_ENC_ITEM_ROWS",
        "BT_ENC_ENEMY_ROWS", "BT_ENC_WPN_BASE", "BT_ENC_WPN_STRIDE",
        "BT_ENC_SHOP_BASE", "BT_ENC_SHOP_STRIDE", "BT_ENC_CHAR_IDX",
        "BT_ENC_CRATE_KIND", "BT_ENC_CRATE_ID", "BT_ENC_HI_BASE",
        "BT_ENC_HI_WPN_BASE", "BT_ENC_HI_SHOP_BASE", "BT_ENC_HI_CRATE_IDX",
        "BT_ENC_ENKIND_BASE", "BT_ENC_NCAT_SLOTS", "BT_ENC_NRAW_ID_COLS",
        "BT_ENC_CONT_D", "BT_ENC_EMB_TOTAL", "BT_ENC_PACKED_RAW", "BT_ENC_PACKED_D",
    )
    absent = [name for name in required if name not in defined]
    if absent:
        raise ExportError(
            "brotato_net.cu / brotato_state.h missing encoder constants: %s"
            % ", ".join(absent))

    reg_body = _func_body(net_src, "void bt_encoder_reg_params(")
    if not reg_body:
        raise ExportError("brotato_net.cu does not define bt_encoder_reg_params")
    reg_order = re.findall(r"alloc_register\s*\(\s*alloc\s*,\s*&ew->([A-Za-z_]\w*)\s*\)", reg_body)
    expected_reg = ["proj_w", "char_emb", "wpn_emb", "item_emb", "enemy_emb"]
    if reg_order != expected_reg:
        raise ExportError(
            "brotato_net.cu bt_encoder_reg_params registration order %r != expected %r"
            % (reg_order, expected_reg))

    enc = {
        "type": "brotato_emb",
        "obs_size": int(defined["BT_OBS_SIZE"]),
        "emb_dim": int(defined["BT_ENC_EMB_D"]),
        "char_rows": int(defined["BT_ENC_CHAR_ROWS"]),
        "wpn_rows": int(defined["BT_ENC_WPN_ROWS"]),
        "item_rows": int(defined["BT_ENC_ITEM_ROWS"]),
        "enemy_rows": int(defined["BT_ENC_ENEMY_ROWS"]),
        "wpn_base": int(defined["BT_ENC_WPN_BASE"]),
        "wpn_stride": int(defined["BT_ENC_WPN_STRIDE"]),
        "weapon_slots": int(defined["BT_WEAPON_SLOTS"]),
        "shop_base": int(defined["BT_ENC_SHOP_BASE"]),
        "shop_stride": int(defined["BT_ENC_SHOP_STRIDE"]),
        "shop_slots": 4,
        "char_idx": int(defined["BT_ENC_CHAR_IDX"]),
        "crate_kind": int(defined["BT_ENC_CRATE_KIND"]),
        "crate_id": int(defined["BT_ENC_CRATE_ID"]),
        "hi_base": int(defined["BT_ENC_HI_BASE"]),
        "hi_count": int(defined["BT_OBS_T_ID_HI"]),
        "hi_wpn_base": int(defined["BT_ENC_HI_WPN_BASE"]),
        "hi_shop_base": int(defined["BT_ENC_HI_SHOP_BASE"]),
        "hi_crate_idx": int(defined["BT_ENC_HI_CRATE_IDX"]),
        "enkind_base": int(defined["BT_ENC_ENKIND_BASE"]),
        "enkind_count": int(defined["BT_OBS_T_V7_ENKIND"]),
        "id_hi_shift": int(defined["BT_OBS_ID_HI_SHIFT"]),
        "shop_item_kind": int(defined["BT_SHOP_ITEM"]),
        "shop_weapon_kind": int(defined["BT_SHOP_WEAPON"]),
        "ncat_slots": int(defined["BT_ENC_NCAT_SLOTS"]),
        "nraw_id_cols": int(defined["BT_ENC_NRAW_ID_COLS"]),
        "cont_dim": int(defined["BT_ENC_CONT_D"]),
        "emb_total": int(defined["BT_ENC_EMB_TOTAL"]),
        "packed_raw": int(defined["BT_ENC_PACKED_RAW"]),
        "packed_dim": int(defined["BT_ENC_PACKED_D"]),
    }

    cont_map = brotato_encoder_cont_map(enc)
    if len(cont_map) != enc["cont_dim"]:
        raise ExportError(
            "brotato_net.cu BT_ENC_CONT_D=%d disagrees with computed continuous column count %d"
            % (enc["cont_dim"], len(cont_map)))
    if enc["obs_size"] - len(cont_map) != enc["nraw_id_cols"]:
        raise ExportError(
            "brotato_net.cu BT_ENC_NRAW_ID_COLS=%d disagrees with obs_size - cont_dim = %d"
            % (enc["nraw_id_cols"], enc["obs_size"] - len(cont_map)))
    expected_slots = 1 + enc["weapon_slots"] + enc["shop_slots"] + 1 + enc["enkind_count"]
    if enc["ncat_slots"] != expected_slots:
        raise ExportError(
            "brotato_net.cu BT_ENC_NCAT_SLOTS=%d != %d" % (enc["ncat_slots"], expected_slots))
    if enc["emb_total"] != enc["ncat_slots"] * enc["emb_dim"]:
        raise ExportError(
            "brotato_net.cu BT_ENC_EMB_TOTAL=%d != ncat_slots*emb_dim (%d)"
            % (enc["emb_total"], enc["ncat_slots"] * enc["emb_dim"]))
    if enc["packed_raw"] != enc["cont_dim"] + enc["emb_total"]:
        raise ExportError(
            "brotato_net.cu BT_ENC_PACKED_RAW=%d != cont_dim+emb_total (%d)"
            % (enc["packed_raw"], enc["cont_dim"] + enc["emb_total"]))
    expected_packed = ((enc["packed_raw"] + 7) // 8) * 8
    if enc["packed_dim"] != expected_packed:
        raise ExportError(
            "brotato_net.cu BT_ENC_PACKED_D=%d != %d" % (enc["packed_dim"], expected_packed))
    return enc


def _fmt_num(value) -> str:
    if isinstance(value, float) and value.is_integer():
        return str(int(value))
    return repr(value) if isinstance(value, float) else str(value)


def _canonical_sha256(obj) -> str:
    raw = json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("utf-8")
    return hashlib.sha256(raw).hexdigest()


def _simple_field_specs(fields: list[str]) -> list[dict]:
    return [
        {"index": i, "name": name, "dim": 1, "norm": name, "source": name}
        for i, name in enumerate(fields)
    ]


def _encoder_structural_desc(enc: dict | None) -> dict | None:
    if enc is None:
        return None
    keys = (
        "type", "obs_size", "emb_dim",
        "char_rows", "wpn_rows", "item_rows", "enemy_rows",
        "wpn_base", "wpn_stride", "weapon_slots",
        "shop_base", "shop_stride", "shop_slots",
        "char_idx", "crate_kind", "crate_id",
        "hi_base", "hi_count", "hi_wpn_base", "hi_shop_base", "hi_crate_idx",
        "enkind_base", "enkind_count",
        "id_hi_shift", "shop_item_kind", "shop_weapon_kind",
        "ncat_slots", "nraw_id_cols", "cont_dim",
        "emb_total", "packed_raw", "packed_dim",
    )
    return {k: enc[k] for k in keys}


def compute_structural_layout_hash(
    obs_size: int,
    actions: int,
    field_specs: list[dict],
    action_bounds: dict,
    action_map: dict,
    encoder_cfg: dict | None,
    state_contract_version,
) -> dict:
    obs_desc = {
        "obs_size": int(obs_size),
        "field_specs": field_specs,
    }
    action_desc = {
        "actions": int(actions),
        "action_bounds": action_bounds,
        "action_map": action_map,
    }
    encoder_desc = _encoder_structural_desc(encoder_cfg)
    obs_layout_sha256 = _canonical_sha256(obs_desc)
    action_layout_sha256 = _canonical_sha256(action_desc)
    encoder_layout_sha256 = _canonical_sha256(encoder_desc) if encoder_desc is not None else None
    layout_hash = _canonical_sha256(
        {
            "hash_scheme": "structural_v1",
            "obs_size": int(obs_size),
            "actions": int(actions),
            "obs_layout_sha256": obs_layout_sha256,
            "action_layout_sha256": action_layout_sha256,
            "encoder_layout_sha256": encoder_layout_sha256,
            "state_contract_version": state_contract_version,
        }
    )
    return {
        "hash_scheme": "structural_v1",
        "layout_hash": layout_hash,
        "obs_layout_sha256": obs_layout_sha256,
        "action_layout_sha256": action_layout_sha256,
        "encoder_layout_sha256": encoder_layout_sha256,
    }


def build_obs_field_specs(defined: dict, guide_items: list[str], include_v8: bool) -> tuple[list[str], list[dict]]:
    """Build both legacy field names and structured field descriptors (index, name, dim, norm, source)."""
    aw_s = _fmt_num(defined["BT_ARENA_W"])
    ah_s = _fmt_num(defined["BT_ARENA_H"])
    slots = int(defined["BT_SLOTS"])
    waves_s = _fmt_num(int(defined["BT_WAVES"]))
    slot_default_s = _fmt_num(int(defined["BT_CHARACTER_SLOT_DEFAULT"]))
    start_mat_s = _fmt_num(defined.get("BT_START_MATERIALS", 30.0))
    ban_max_s = _fmt_num(int(defined.get("BT_BAN_MAX_TOKEN", 8)))
    id_hi_shift = int(defined.get("BT_OBS_ID_HI_SHIFT", 7))
    id_lo_mask = int(defined.get("BT_OBS_ID_LO_MASK", 127))
    enemy_scale = float(defined.get("BT_ENEMY_COUNT_SCALE", 0.01))
    enemy_div_s = _fmt_num(round(1.0 / enemy_scale, 6)) if enemy_scale > 0.0 else "100"
    t_locks = int(defined["BT_OBS_T_LOCKS"])
    t_ban = int(defined["BT_OBS_T_BAN"])
    t_lvloff = int(defined["BT_OBS_T_LVLOFF"])

    fields: list[str] = []
    specs: list[dict] = []

    def add(field_label: str, name: str, norm: str, source: str, dim: int = 1) -> None:
        specs.append({
            "index": len(specs),
            "name": name,
            "dim": dim,
            "norm": norm,
            "source": source,
        })
        fields.append(field_label)

    # Core player block (11)
    add("hp/max_hp", "player.hp_ratio", "ratio:hp/max_hp|materials/%s" % start_mat_s, "bt_obs_health")
    add("max_hp/64", "player.max_hp", "div:64", "s.max_hp")
    add("regen/30", "player.regen", "div:30", "s.regen")
    add("armor/20", "player.armor", "div:20", "bt_core_stat_read(armor)")
    add("px/%s" % aw_s, "player.px", "div:%s" % aw_s, "s.px")
    add("py/%s" % ah_s, "player.py", "div:%s" % ah_s, "s.py")
    add("iframe_active", "player.iframe_active", "bool01", "s.iframe>0")
    add("phase", "phase", "enum:0..2", "s.phase")
    add("materials/100", "player.materials", "div:100", "s.materials")
    add("level/20", "player.level", "div:20", "s.level")
    add("xp/xp_need", "player.xp_ratio", "ratio:xp/xp_need", "s.xp/s.xp_need")

    # Shop item summary block (4 * 4 = 16)
    for i in range(4):
        add("shop%d.tier/4" % i, "shop%d.tier" % i, "div:4", "BT_ITEMS[shop_id[%d]].tier" % i)
        add("shop%d.affordable" % i, "shop%d.affordable" % i, "bool01", "s.materials>=bt_observe_shop_price(%d)" % i)
        add("shop%d.dominant_stat/10" % i, "shop%d.dominant_stat" % i, "div:10", "BT_ITEMS[shop_id[%d]].dominant_stat" % i)
        add("shop%d.magnitude*0.1" % i, "shop%d.magnitude" % i, "clamp_div:10,-1,1", "BT_ITEMS[shop_id[%d]].dominant_mag" % i)

    # Level-up summary block (4 * 2 = 8)
    for i in range(4):
        add("lvl%d.stat/12" % i, "lvl%d.stat" % i, "div:12", "BT_UPGRADES[lvl_offers[%d]].stat" % i)
        add("lvl%d.value*0.1" % i, "lvl%d.value" % i, "clamp_div:10,-1,1", "bt_upgrade_offer_value(lvl_offers[%d])" % i)

    # Nearest 6 enemies block (slots * 5 = 30)
    for i in range(slots):
        add("enemy%d.dx/%s" % (i, aw_s), "enemy%d.dx" % i, "div:%s" % aw_s, "s.ex[e%d]-s.px" % i)
        add("enemy%d.dy/%s" % (i, ah_s), "enemy%d.dy" % i, "div:%s" % ah_s, "s.ey[e%d]-s.py" % i)
        add("enemy%d.hp_frac" % i, "enemy%d.hp_frac" % i, "ratio:ehp/emax", "s.ehp[e%d]/s.emax[e%d]" % (i, i))
        add("enemy%d.dmg*0.1" % i, "enemy%d.dmg" % i, "div:10", "s.edmg[e%d]" % i)
        add("enemy%d.elite" % i, "enemy%d.elite" % i, "bool01", "s.eelite[e%d]==1" % i)

    # Wave block (3)
    add("wave/%s" % waves_s, "wave.index", "div:%s" % waves_s, "s.wave")
    add("wave.time_left_frac", "wave.time_left_frac", "ratio:time_left/wave_duration", "s.time_left/s.wave_duration")
    add("wave.enemy_count/%s" % enemy_div_s, "wave.enemy_count", "div:%s" % enemy_div_s, "live_enemy_count")

    # Nearest 3 projectiles (3 * 3 = 9) + nearest consumable (2)
    for i in range(3):
        add("proj%d.dx/%s" % (i, aw_s), "proj%d.dx" % i, "div:%s" % aw_s, "s.prx[p%d]-s.px" % i)
        add("proj%d.dy/%s" % (i, ah_s), "proj%d.dy" % i, "div:%s" % ah_s, "s.pry[p%d]-s.py" % i)
        add("proj%d.dmg*0.1" % i, "proj%d.dmg" % i, "div:10", "s.prdmg[p%d]" % i)
    add("cons.dx/%s" % aw_s, "cons.dx", "div:%s" % aw_s, "s.conx[best]-s.px")
    add("cons.dy/%s" % ah_s, "cons.dy", "div:%s" % ah_s, "s.cony[best]-s.py")

    # Weapon / shop / profile / shop-action extension (82)
    id_lo_norm = "id_lo:mask=%d,plus1" % id_lo_mask
    id_hi_norm = "id_hi:shift=%d" % id_hi_shift
    for i in range(slots):
        add("weapon%d.id_lo" % i, "weapon%d.id_lo" % i, id_lo_norm, "s.wpn_id[%d]" % i)
        add("weapon%d.tier/4" % i, "weapon%d.tier" % i, "div:4", "s.wpn_tier[%d]" % i)
        add("weapon%d.kind" % i, "weapon%d.kind" % i, "enum:0..1", "BT_WEAPONS[wpn_id[%d]].kind" % i)
        add("weapon%d.cooldown_frac" % i, "weapon%d.cooldown_frac" % i, "clamp_ratio:0..1", "st.cooldown_left/st.cooldown")
        add("weapon%d.damage*0.1" % i, "weapon%d.damage" % i, "div:10", "st.damage")
        add("weapon%d.range/%s" % (i, aw_s), "weapon%d.range" % i, "div:%s" % aw_s, "st.max_range")
        add("weapon%d.crit_chance" % i, "weapon%d.crit_chance" % i, "raw:0..1", "st.crit_chance")
        add("weapon%d.cursed" % i, "weapon%d.cursed" % i, "bool01", "s.wpn_cursed[%d]" % i)

    for i in range(4):
        add("shop%d.offer_type" % i, "shop%d.offer_type" % i, "enum:0..2", "s.shop_kind[%d]" % i)
        add("shop%d.content_id_lo" % i, "shop%d.content_id_lo" % i, id_lo_norm, "s.shop_id[%d]" % i)
        add("shop%d.cursed" % i, "shop%d.cursed" % i, "bool01", "s.shop_cursed[%d]" % i)

    add("profile.character_id_plus1", "profile.character_id", "id:plus1", "s.character")
    add("profile.weapon_slot_limit/%s" % slot_default_s, "profile.weapon_slot_limit", "div:%s" % slot_default_s, "bt_weapon_slot_cap")
    add("shop.currency_is_hp", "shop.currency_is_hp", "bool01", "bt_character_hp_shop")
    for i in range(4):
        add("shop%d.price" % i, "shop%d.price" % i, "raw:currency", "bt_shop_slot_price(%d)" % i)
        add("shop%d.eligible" % i, "shop%d.eligible" % i, "bool01", "bt_wshop_can_buy(%d)" % i)
        add("shop%d.affordable_action" % i, "shop%d.affordable_action" % i, "bool01", "currency>=price[%d]" % i)
        add("shop%d.buyable" % i, "shop%d.buyable" % i, "bool01", "buyable[%d]" % i)
    add("shop.reroll_price", "shop.reroll_price", "raw:gold", "s.shop_reroll_price")
    add("shop.reroll_free", "shop.reroll_free", "bool01", "s.free_rerolls_remaining|has_bonus_free_reroll")
    add("shop.reroll_available", "shop.reroll_available", "bool01", "reroll_free|materials>=reroll_price")

    # Target / endless / shop-owned / items / mask / id_hi / steal block
    add("target.harvesting/100", "target.harvesting", "div:100", "s.harvest")
    add("target.luck/100", "target.luck", "div:100", "s.luck")
    add("target.endless_factor_squashed", "target.endless_factor", "squash:x/(1+x)", "bt_loot_endless_factor")
    add("target.wave/50", "target.wave", "div:50", "s.wave")
    for i in range(t_locks):
        add("shop%d.locked" % i, "shop%d.locked" % i, "bool01", "s.shop_locked[%d]" % i)
    add("crate.offer_kind", "crate.offer_kind", "enum:0..2", "s.crate_kind")
    add("crate.offer_id_lo", "crate.offer_id_lo", id_lo_norm, "s.crate_id")
    add("crate.cursed", "crate.cursed", "bool01", "s.crate_cursed")
    add("crate.ready", "crate.ready", "bool01", "s.crate_kind!=NONE")
    add("level_up.reroll_price", "level_up.reroll_price", "raw:gold", "s.lvl_reroll_price")
    for gi, item in enumerate(guide_items):
        add("item_%s.owned_norm" % item, "item.%s.owned" % item, "squash:x/(x+4)", "s.item_owned[%d]" % gi)
    for _ in range(t_ban):
        add("target.ban_tokens/%s" % ban_max_s, "target.ban_tokens", "div:%s" % ban_max_s, "s.ban_tokens")
    for i in range(t_lvloff):
        add("level_up%d.offer_present" % i, "level_up%d.offer_present" % i, "bool01", "bt_lvl_offer_present(%d)" % i)
    for i in range(slots):
        add("weapon%d.id_hi" % i, "weapon%d.id_hi" % i, id_hi_norm, "s.wpn_id[%d]" % i)
    for i in range(4):
        add("shop%d.content_id_hi" % i, "shop%d.content_id_hi" % i, id_hi_norm, "s.shop_id[%d]" % i)
    add("crate.offer_id_hi", "crate.offer_id_hi", id_hi_norm, "s.crate_id")
    add("shop.item_steals", "shop.item_steals", "raw:count", "s.shop_item_steals")
    for i in range(4):
        add("shop%d.steal_caught_chance" % i, "shop%d.steal_caught_chance" % i, "raw:prob", "bt_shop_steal_caught_chance(%d)" % i)

    # v7 completeness block (+248 floats)
    v7_stats = (
        ("stat.speed/100", "stat.speed", "div:100", "bt_obs_v7_stat(0)"),
        ("stat.dodge/100", "stat.dodge", "div:100", "bt_obs_v7_stat(1)"),
        ("stat.percent_damage/100", "stat.percent_damage", "div:100", "bt_obs_v7_stat(2)"),
        ("stat.melee_damage/20", "stat.melee_damage", "div:20", "bt_obs_v7_stat(3)"),
        ("stat.ranged_damage/20", "stat.ranged_damage", "div:20", "bt_obs_v7_stat(4)"),
        ("stat.elemental_damage/20", "stat.elemental_damage", "div:20", "bt_obs_v7_stat(5)"),
        ("stat.crit_chance/100", "stat.crit_chance", "div:100", "bt_obs_v7_stat(6)"),
        ("stat.curse/100", "stat.curse", "div:100", "bt_obs_v7_stat(7)"),
        ("stat.attack_speed/100", "stat.attack_speed", "div:100", "bt_obs_v7_stat(8)"),
        ("stat.engineering/20", "stat.engineering", "div:20", "bt_obs_v7_stat(9)"),
        ("stat.lifesteal/100", "stat.lifesteal", "div:100", "bt_obs_v7_stat(10)"),
        ("stat.range/200", "stat.range", "div:200", "bt_obs_v7_stat(11)"),
        ("stat.evolution/100", "stat.evolution", "div:100", "bt_obs_v7_stat(12)"),
        ("cap.dodge/100", "cap.dodge", "div:100", "bt_obs_v7_cap(0)"),
        ("cap.hp/64", "cap.hp", "div:64", "bt_obs_v7_cap(1)"),
        ("cap.speed_active", "cap.speed_active", "bool01", "bt_obs_v7_cap(2)"),
        ("cap.speed/100", "cap.speed", "div:100", "bt_obs_v7_cap(3)"),
        ("player.hit_protection/10", "player.hit_protection", "div:10", "bt_obs_v7_hitprot"),
    )
    for fl, nm, nrm, src in v7_stats:
        add(fl, nm, nrm, src)
    for i in range(4):
        add("lvl%d.tier/4" % i, "lvl%d.tier" % i, "div:4", "bt_obs_v7_lvlext(%d,0)" % i)
        add("lvl%d.value/60" % i, "lvl%d.value_unclamped" % i, "div:60", "bt_obs_v7_lvlext(%d,1)" % i)
    for i in range(slots):
        add("enemy%d.is_boss" % i, "enemy%d.is_boss" % i, "bool01", "bt_obs_v7_enemy_ext(%d,0)" % i)
        add("enemy%d.is_cursed" % i, "enemy%d.is_cursed" % i, "bool01", "bt_obs_v7_enemy_ext(%d,1)" % i)
        add("enemy%d.is_burning" % i, "enemy%d.is_burning" % i, "bool01", "bt_obs_v7_enemy_ext(%d,2)" % i)
        add("enemy%d.evo_camp" % i, "enemy%d.evo_camp" % i, "enum:-1,0,1", "bt_obs_v7_enemy_ext(%d,3)" % i)
        add("enemy%d.is_slowed" % i, "enemy%d.is_slowed" % i, "bool01", "bt_obs_v7_enemy_ext(%d,4)" % i)
        add("enemy%d.vx/500" % i, "enemy%d.vx" % i, "div:500", "bt_obs_v7_enemy_ext(%d,5)" % i)
        add("enemy%d.vy/500" % i, "enemy%d.vy" % i, "div:500", "bt_obs_v7_enemy_ext(%d,6)" % i)
    for i in range(2):
        add("boss%d.present" % i, "boss%d.present" % i, "bool01", "boss_slot[%d].present" % i)
        add("boss%d.is_boss" % i, "boss%d.is_boss" % i, "bool01", "s.eelite[b%d]==2" % i)
        add("boss%d.dx/%s" % (i, aw_s), "boss%d.dx" % i, "div:%s" % aw_s, "s.ex[b%d]-s.px" % i)
        add("boss%d.dy/%s" % (i, ah_s), "boss%d.dy" % i, "div:%s" % ah_s, "s.ey[b%d]-s.py" % i)
        add("boss%d.hp_frac" % i, "boss%d.hp_frac" % i, "ratio:ehp/emax", "s.ehp[b%d]/s.emax[b%d]" % (i, i))
    for i in range(3):
        add("proj%d.vx/500" % i, "proj%d.vx" % i, "div:500", "s.prvx[p%d]" % i)
        add("proj%d.vy/500" % i, "proj%d.vy" % i, "div:500", "s.prvy[p%d]" % i)
    add("mat.nearest_dx/%s" % aw_s, "mat.nearest_dx", "div:%s" % aw_s, "s.matx[best]-s.px")
    add("mat.nearest_dy/%s" % ah_s, "mat.nearest_dy", "div:%s" % ah_s, "s.maty[best]-s.py")
    add("mat.floor_count/50", "mat.floor_count", "div:50", "mat_floor_count")
    add("mat.floor_value/100", "mat.floor_value", "div:100", "mat_floor_value")
    add("cons.nearest_kind", "cons.nearest_kind", "enum:cons_kind", "bt_obs_v7_cons_kind_code")
    add("crate.floor_present", "crate.floor_present", "bool01", "cbest>=0")
    add("crate.floor_dx/%s" % aw_s, "crate.floor_dx", "div:%s" % aw_s, "s.conx[cbest]-s.px")
    add("crate.floor_dy/%s" % ah_s, "crate.floor_dy", "div:%s" % ah_s, "s.cony[cbest]-s.py")
    add("crate.floor_is_legendary", "crate.floor_is_legendary", "bool01", "s.conkind[cbest]==2")
    add("wave.is_horde", "wave.is_horde", "bool01", "bt_obs_v7_wave_ext(0)")
    add("wave.is_fog", "wave.is_fog", "bool01", "bt_obs_v7_wave_ext(1)")
    add("next_wave.is_elite", "next_wave.is_elite", "bool01", "bt_obs_v7_wave_ext(2)")
    add("next_wave.is_horde", "next_wave.is_horde", "bool01", "bt_obs_v7_wave_ext(3)")
    add("next_wave.is_boss", "next_wave.is_boss", "bool01", "bt_obs_v7_wave_ext(4)")
    for i in range(4):
        add("birth%d.present" % i, "birth%d.present" % i, "bool01", "s.births[k%d].active" % i)
        add("birth%d.dx/%s" % (i, aw_s), "birth%d.dx" % i, "div:%s" % aw_s, "s.births[k%d].x-s.px" % i)
        add("birth%d.dy/%s" % (i, ah_s), "birth%d.dy" % i, "div:%s" % ah_s, "s.births[k%d].y-s.py" % i)
        add("birth%d.rem_s" % i, "birth%d.rem_s" % i, "div:60", "s.births[k%d].timer" % i)
    for i in range(slots):
        add("enemy%d.kind_id_plus1" % i, "enemy%d.kind_id" % i, "id:plus1", "bt_obs_v7_enemy_kind(%d)" % i)
    for i in range(4):
        add("hazard%d.type" % i, "hazard%d.type" % i, "enum:0..3", "bt_obs_v7_hazard_at(%d).type" % i)
        add("hazard%d.dx/%s" % (i, aw_s), "hazard%d.dx" % i, "div:%s" % aw_s, "bt_obs_v7_hazard_at(%d).dx" % i)
        add("hazard%d.dy/%s" % (i, ah_s), "hazard%d.dy" % i, "div:%s" % ah_s, "bt_obs_v7_hazard_at(%d).dy" % i)
        add("hazard%d.radius/200" % i, "hazard%d.radius" % i, "div:200", "bt_obs_v7_hazard_at(%d).radius" % i)
    for i in range(slots):
        add("weapon%d.can_combine" % i, "weapon%d.can_combine" % i, "bool01", "bt_weapon_can_combine(%d)" % i)
    for i in range(8):
        add("enemy_sector%d.density/20" % i, "enemy_sector%d.density" % i, "div:20", "sector_enemy_count[%d]" % i)
    add("tree.nearest_dx/%s" % aw_s, "tree.nearest_dx", "div:%s" % aw_s, "s.ex[tbest]-s.px")
    add("tree.nearest_dy/%s" % ah_s, "tree.nearest_dy", "div:%s" % ah_s, "s.ey[tbest]-s.py")
    add("tree.count/20", "tree.count", "div:20", "live_tree_count")
    add("pending.level_ups/5", "pending.level_ups", "div:5", "s.pending_upgrades")
    add("pending.crates/5", "pending.crates", "div:5", "s.pending_items")
    add("crate.recycling_value/100", "crate.recycling_value", "div:100", "bt_obs_v7_crate_recycle_value")
    v7_sec = (
        ("sec.pickup_range/200", "sec.pickup_range", "div:200", "bt_obs_v7_secstat(0)"),
        ("sec.explosion_damage/100", "sec.explosion_damage", "div:100", "bt_obs_v7_secstat(1)"),
        ("sec.explosion_size/100", "sec.explosion_size", "div:100", "bt_obs_v7_secstat(2)"),
        ("sec.bounce/5", "sec.bounce", "div:5", "bt_obs_v7_secstat(3)"),
        ("sec.piercing/5", "sec.piercing", "div:5", "bt_obs_v7_secstat(4)"),
        ("sec.piercing_damage/100", "sec.piercing_damage", "div:100", "bt_obs_v7_secstat(5)"),
        ("sec.damage_against_bosses/100", "sec.damage_against_bosses", "div:100", "bt_obs_v7_secstat(6)"),
        ("sec.consumable_heal/20", "sec.consumable_heal", "div:20", "bt_obs_v7_secstat(7)"),
        ("sec.knockback/20", "sec.knockback", "div:20", "bt_obs_v7_secstat(8)"),
    )
    for fl, nm, nrm, src in v7_sec:
        add(fl, nm, nrm, src)
    add("player.meca_parts/10", "player.meca_parts", "div:10", "s.meca_parts")
    add("player.pending_mutations/5", "player.pending_mutations", "div:5", "s.pending_mutations")
    for i in range(4):
        add("shop%d.is_meca" % i, "shop%d.is_meca" % i, "bool01", "bt_obs_v7_shop_meca(%d,0)" % i)
        add("shop%d.dismantle_price/100" % i, "shop%d.dismantle_price" % i, "div:100", "bt_obs_v7_shop_meca(%d,1)" % i)
        add("shop%d.can_dismantle" % i, "shop%d.can_dismantle" % i, "bool01", "bt_obs_v7_shop_meca(%d,2)" % i)
        add("shop%d.mopt0_stat/20" % i, "shop%d.mopt0_stat" % i, "div:20", "bt_obs_v7_shop_meca(%d,3)" % i)
        add("shop%d.mopt0_val/20" % i, "shop%d.mopt0_val" % i, "div:20", "bt_obs_v7_shop_meca(%d,4)" % i)
        add("shop%d.mopt1_stat/20" % i, "shop%d.mopt1_stat" % i, "div:20", "bt_obs_v7_shop_meca(%d,5)" % i)
        add("shop%d.mopt1_val/20" % i, "shop%d.mopt1_val" % i, "div:20", "bt_obs_v7_shop_meca(%d,6)" % i)
    for i in range(slots):
        add("weapon%d.is_meca" % i, "weapon%d.is_meca" % i, "bool01", "bt_obs_v7_wpn_meca(%d,0)" % i)
        add("weapon%d.meca_rank/8" % i, "weapon%d.meca_rank" % i, "div:8", "bt_obs_v7_wpn_meca(%d,1)" % i)
        add("weapon%d.meca_power/20" % i, "weapon%d.meca_power" % i, "div:20", "bt_obs_v7_wpn_meca(%d,2)" % i)
        add("weapon%d.can_mechanize" % i, "weapon%d.can_mechanize" % i, "bool01", "bt_obs_v7_wpn_meca(%d,3)" % i)
        add("weapon%d.mopt0_stat/20" % i, "weapon%d.mopt0_stat" % i, "div:20", "bt_obs_v7_wpn_meca(%d,4)" % i)
        add("weapon%d.mopt0_val/20" % i, "weapon%d.mopt0_val" % i, "div:20", "bt_obs_v7_wpn_meca(%d,5)" % i)
        add("weapon%d.mopt1_stat/20" % i, "weapon%d.mopt1_stat" % i, "div:20", "bt_obs_v7_wpn_meca(%d,6)" % i)
        add("weapon%d.mopt1_val/20" % i, "weapon%d.mopt1_val" % i, "div:20", "bt_obs_v7_wpn_meca(%d,7)" % i)
    add("crate.can_take_opt1", "crate.can_take_opt1", "bool01", "bt_obs_v7_crate_meca(0)")
    add("crate.mopt0_stat/20", "crate.mopt0_stat", "div:20", "bt_obs_v7_crate_meca(1)")
    add("crate.mopt0_val/20", "crate.mopt0_val", "div:20", "bt_obs_v7_crate_meca(2)")
    add("crate.mopt1_stat/20", "crate.mopt1_stat", "div:20", "bt_obs_v7_crate_meca(3)")
    add("crate.mopt1_val/20", "crate.mopt1_val", "div:20", "bt_obs_v7_crate_meca(4)")

    if include_v8:
        # v8 observation extension (+138 floats)
        add("struct.total/20", "struct.total", "div:20", "live_struct_total")
        add("struct.turrets/12", "struct.turrets", "div:12", "live_struct_turrets")
        add("struct.gardens/8", "struct.gardens", "div:8", "live_struct_gardens")
        add("struct.traps/12", "struct.traps", "div:12", "live_struct_traps")
        for i in range(4):
            add("struct%d.type" % i, "struct%d.type" % i, "enum:0..4", "bt_obs_v8_struct_type(%d)" % i)
            add("struct%d.dx/%s" % (i, aw_s), "struct%d.dx" % i, "div:%s" % aw_s, "s.pet_x[st%d]-s.px" % i)
            add("struct%d.dy/%s" % (i, ah_s), "struct%d.dy" % i, "div:%s" % ah_s, "s.pet_y[st%d]-s.py" % i)
            add("struct%d.cd_frac" % i, "struct%d.cd_frac" % i, "clamp_ratio:0..1", "bt_obs_v8_struct_cd(%d)" % i)
        add("struct.attack_speed/100", "struct.attack_speed", "div:100", "s.scalar_effect[STRUCTURE_ATTACK_SPEED]")
        add("struct.range/200", "struct.range", "div:200", "s.scalar_effect[STRUCTURE_RANGE]")
        v8_econ = (
            ("econ.bonus_gold/100", "econ.bonus_gold", "div:100", "bt_obs_v8_econ(0)"),
            ("wave.time_left_s/60", "wave.time_left_s", "div:60", "bt_obs_v8_econ(1)"),
            ("econ.xp_gain/100", "econ.xp_gain", "div:100", "bt_obs_v8_econ(2)"),
            ("econ.gain_pct_gold_start_wave/100", "econ.gain_pct_gold_start_wave", "div:100", "bt_obs_v8_econ(3)"),
            ("econ.gold_drops/100", "econ.gold_drops", "div:100", "bt_obs_v8_econ(4)"),
            ("econ.recycling_gains/100", "econ.recycling_gains", "div:100", "bt_obs_v8_econ(5)"),
            ("econ.items_price/100", "econ.items_price", "div:100", "bt_obs_v8_econ(6)"),
            ("econ.weapons_price/100", "econ.weapons_price", "div:100", "bt_obs_v8_econ(7)"),
            ("diff.enemy_health/100", "diff.enemy_health", "div:100", "bt_obs_v8_econ(8)"),
            ("diff.enemy_damage/100", "diff.enemy_damage", "div:100", "bt_obs_v8_econ(9)"),
            ("diff.enemy_speed/100", "diff.enemy_speed", "div:100", "bt_obs_v8_econ(10)"),
            ("diff.number_of_enemies/100", "diff.number_of_enemies", "div:100", "bt_obs_v8_econ(11)"),
        )
        for fl, nm, nrm, src in v8_econ:
            add(fl, nm, nrm, src)
        for i in range(slots):
            add("enemy%d.vuln_pct/300" % i, "enemy%d.vuln_pct" % i, "div:300", "bt_obs_v8_enemy_vuln(%d)" % i)
            add("enemy%d.hp_squash" % i, "enemy%d.hp_squash" % i, "squash:x/(x+100)", "bt_obs_v8_enemy_hp_squash(%d)" % i)
        add("charmed.present", "charmed.present", "bool01", "charmed_count>0")
        add("charmed.count/10", "charmed.count", "div:10", "charmed_count")
        add("charmed.nearest_dx/%s" % aw_s, "charmed.nearest_dx", "div:%s" % aw_s, "s.ex[cbest]-s.px")
        add("charmed.nearest_dy/%s" % ah_s, "charmed.nearest_dy", "div:%s" % ah_s, "s.ey[cbest]-s.py")
        add("time_shift.factor", "time_shift.factor", "raw:factor", "s.enemy_time_factor")
        add("time_shift.rem_s/5", "time_shift.rem_s", "div:300", "s.enemy_slow_frames")
        add("player.moving_active", "player.moving_active", "bool01", "bt_obs_v8_stance(0)")
        add("player.not_moving_active", "player.not_moving_active", "bool01", "bt_obs_v8_stance(1)")
        add("player.materials_as_health", "player.materials_as_health", "enum:0,0.5,1", "bt_obs_v8_stance(2)")
        add("player.real_hp_ratio", "player.real_hp_ratio", "ratio:hp/max_hp", "bt_obs_v8_stance(3)")
        add("player.half_wave_converted", "player.half_wave_converted", "bool01", "bt_obs_v8_stance(4)")
        add("player.gold_step_progress", "player.gold_step_progress", "ratio:count/interval", "bt_obs_v8_stance(5)")
        v8_wpn = (
            ("wpn_sum.unique_count/6", "wpn_sum.unique_count", "div:6", "bt_obs_v8_weapon_summary(0)"),
            ("wpn_sum.tier1_count/6", "wpn_sum.tier1_count", "div:6", "bt_obs_v8_weapon_summary(1)"),
            ("wpn_sum.tier4_count/6", "wpn_sum.tier4_count", "div:6", "bt_obs_v8_weapon_summary(2)"),
            ("wpn_sum.free_slots/6", "wpn_sum.free_slots", "div:6", "bt_obs_v8_weapon_summary(3)"),
            ("wpn_sum.active_set_tier_sum/12", "wpn_sum.active_set_tier_sum", "div:12", "bt_obs_v8_weapon_summary(4)"),
            ("extra_wpn.count/18", "extra_wpn.count", "div:18", "bt_obs_v8_weapon_summary(5)"),
            ("extra_wpn.avg_tier/4", "extra_wpn.avg_tier", "div:4", "bt_obs_v8_weapon_summary(6)"),
            ("extra_wpn.melee_count/18", "extra_wpn.melee_count", "div:18", "bt_obs_v8_weapon_summary(7)"),
            ("extra_wpn.ranged_count/18", "extra_wpn.ranged_count", "div:18", "bt_obs_v8_weapon_summary(8)"),
            ("extra_wpn.cursed_count/18", "extra_wpn.cursed_count", "div:18", "bt_obs_v8_weapon_summary(9)"),
            ("extra_wpn.dps_proxy/100", "extra_wpn.dps_proxy", "div:100", "bt_obs_v8_weapon_summary(10)"),
        )
        for fl, nm, nrm, src in v8_wpn:
            add(fl, nm, nrm, src)
        for i in range(3, 12):
            add("proj%d.dx/%s" % (i, aw_s), "proj%d.dx" % i, "div:%s" % aw_s, "s.prx[p%d]-s.px" % i)
            add("proj%d.dy/%s" % (i, ah_s), "proj%d.dy" % i, "div:%s" % ah_s, "s.pry[p%d]-s.py" % i)
            add("proj%d.vx/500" % i, "proj%d.vx" % i, "div:500", "s.prvx[p%d]" % i)
            add("proj%d.vy/500" % i, "proj%d.vy" % i, "div:500", "s.prvy[p%d]" % i)
            add("proj%d.dmg*0.1" % i, "proj%d.dmg" % i, "div:10", "s.prdmg[p%d]" % i)
        add("bh.active", "bh.active", "bool01", "s.bh_active")
        add("bh.enemy_proj_count/50", "bh.enemy_proj_count", "div:50", "enemy_proj_cnt")
        add("bh.bh_proj_count/50", "bh.bh_proj_count", "div:50", "bh_proj_cnt")
        add("bh.intensity", "bh.intensity", "ratio:bh_n/(spawn_rate*20)", "bt_obs_v8_bh_intensity")
        add("pet.count/10", "pet.count", "div:10", "live_pet_count")
        add("pet.nearest_dx/%s" % aw_s, "pet.nearest_dx", "div:%s" % aw_s, "s.pet_x[best]-s.px")
        add("pet.nearest_dy/%s" % ah_s, "pet.nearest_dy", "div:%s" % ah_s, "s.pet_y[best]-s.py")
        add("pet.nearest_state", "pet.nearest_state", "mixed:state_0..1", "bt_obs_v8_pet_state")
        add("dig.remaining/4", "dig.remaining", "div:4", "dig_remaining")
        add("dig.nearest_dx/%s" % aw_s, "dig.nearest_dx", "div:%s" % aw_s, "s.dig_sites[best].x-s.px")
        add("dig.nearest_dy/%s" % ah_s, "dig.nearest_dy", "div:%s" % ah_s, "s.dig_sites[best].y-s.py")
        add("dig.nearest_progress", "dig.nearest_progress", "clamp_ratio:0..1", "dig.progress/dig.dig_time")
        add("poacher.zone_state", "poacher.zone_state", "enum:0,0.5,1", "poacher_zone_state")
        add("poacher.nearest_dx/%s" % aw_s, "poacher.nearest_dx", "div:%s" % aw_s, "s.poacher_zones[best].x-s.px")
        add("poacher.nearest_dy/%s" % ah_s, "poacher.nearest_dy", "div:%s" % ah_s, "s.poacher_zones[best].y-s.py")
        add("poacher.kill_progress", "poacher.kill_progress", "clamp_ratio:0..1", "bt_obs_v8_poacher_kill_progress")
        add("evo.tumor_mutations/20", "evo.tumor_mutations", "div:20", "s.tumor_mutations")
        add("evo.mutated_items/20", "evo.mutated_items", "div:20", "mut_total")
        add("evo.mutatable_copies/20", "evo.mutatable_copies", "div:20", "mutatable_copies")
        add("evo.camp_lock", "evo.camp_lock", "enum:-1,0,0.5,1", "bt_obs_v8_evo_camp_lock")
        add("spec.pending_steal_elites/4", "spec.pending_steal_elites", "div:4", "bt_obs_v8_spec(0)")
        add("spec.mapped_cur_wave/%s" % waves_s, "spec.mapped_cur_wave", "div:%s" % waves_s, "bt_obs_v8_spec(1)")
        add("spec.map_size_scale", "spec.map_size_scale", "affine:1+x/100", "bt_obs_v8_spec(2)")
        add("spec.next_wave_extra_groups/10", "spec.next_wave_extra_groups", "div:10", "bt_obs_v8_spec(3)")

    return fields, specs


class CoreSchema:
    def __init__(self, obs_size, constants, fields, revision, missing, field_specs):
        self.obs_size = obs_size
        self.constants = constants
        self.fields = fields
        self.revision = revision
        self.missing = missing
        self.field_specs = field_specs


def read_core_schema(core_dir=None, legacy_obs_size=None) -> CoreSchema:
    """Read the live observation schema from the core headers.

    Raises ExportError (never falls back to stale numbers) when a required
    constant or header is missing or the declared width disagrees with the
    field layout.
    """
    core_dir = Path(core_dir) if core_dir else DEFAULT_CORE_DIR
    defined: dict = {}
    revision: dict = {}
    sources: dict = {}
    missing = []
    is_fast = (core_dir / "brotato_fast_state.h").is_file()
    if is_fast:
        fast_files = [
            ("brotato.h", core_dir / "brotato_fast.h"),
            ("brotato_core.h", core_dir / "brotato_fast_core.h"),
            ("brotato_state.h", core_dir / "brotato_fast_state.h"),
            ("brotato_weapons.h", DEFAULT_CORE_DIR / "brotato_weapons.h"),
            ("brotato_characters.h", DEFAULT_CORE_DIR / "brotato_characters.h"),
        ]
        for key, path in fast_files:
            if not path.is_file():
                missing.append(str(path))
                revision[key] = None
                continue
            raw = path.read_bytes()
            revision[key] = hashlib.sha256(raw).hexdigest()
            text = raw.decode("utf-8", "replace")
            sources[key] = text
            defined.update(_parse_defines(text, defined))
    else:
        for header in CORE_HEADERS:
            path = core_dir / header
            if not path.is_file():
                missing.append(header)
                revision[header] = None
                continue
            raw = path.read_bytes()
            revision[header] = hashlib.sha256(raw).hexdigest()
            text = raw.decode("utf-8", "replace")
            sources[header] = text
            defined.update(_parse_defines(text, defined))
    if missing:
        raise ExportError(
            "core headers not found under %s: %s (pass --core-dir)"
            % (core_dir, ", ".join(missing)))

    if is_fast and "BT_OBS_V44" in defined and legacy_obs_size == 192:
        # Backward-compatible export of v43 clean_v18 192-float checkpoints
        # against the live ocean/brotato_fast tree (e.g. demon_endless_v43).
        aw = defined["BT_ARENA_W"]
        ah = defined["BT_ARENA_H"]
        slots = int(defined["BT_SLOTS"])
        fields = [
            "player.hp_frac", "player.max_hp_log",
            "player.px/%s" % _fmt_num(aw), "player.py/%s" % _fmt_num(ah),
            "phase*0.5", "player.materials_log", "demon.proj_hp_gain_log",
            "player.level/20", "player.xp_frac", "wave/50",
            "endless_factor_log", "wave.time_left_frac",
            "player.iframe_frac", "player.tardigrade_charges",
            "shop.ban_tokens/8", "interwave.reroll_cost_frac",
            "stat.regen/30", "stat.armor/20", "stat.speed_pct",
            "stat.dodge_frac", "stat.percent_damage", "stat.melee_damage",
            "stat.ranged_damage", "stat.elemental_damage", "stat.crit_chance",
            "stat.luck", "stat.harvesting", "stat.attack_speed",
            "stat.engineering", "stat.lifesteal", "stat.range", "stat.pierce",
            "loadout.expl_dmg", "loadout.pickup_range", "loadout.wpn_count/6",
            "loadout.crate_open",
        ]
        for w in range(slots):
            fields += ["weapon%d.role" % w, "weapon%d.tier" % w,
                       "weapon%d.cd_or_combine" % w]
        for i in range(4):
            fields += ["offer%d.cost_or_tier" % i, "offer%d.survives" % i,
                       "offer%d.net_hp_delta" % i, "offer%d.off_synergy" % i,
                       "offer%d.def_synergy" % i, "offer%d.guide_or_stat" % i,
                       "offer%d.is_wpn_or_recycle" % i]
        fields += [
            "arena.live_enemies", "arena.boss_alive",
            "arena.nearest_mat_dx", "arena.nearest_mat_dy",
            "arena.floor_gold_total",
            "arena.nearest_cons_dx", "arena.nearest_cons_dy",
            "arena.nearest_enemy_dx", "arena.nearest_enemy_dy",
            "arena.nearest_enemy_closing_spd",
        ]
        for ch in range(4):
            for cell in range(25):
                fields += ["grid.ch%d.%d" % (ch, cell)]
        assert len(fields) == 192
        action_bounds = parse_action_bounds(defined, sources, is_fast=True)
        build_action_map(int(defined["BT_ACTIONS"]), slots, action_bounds)
        constants = {
            "arena_w": aw, "arena_h": ah,
            "max_enemies": int(defined["BT_MAX"]),
            "slots": slots, "waves": int(defined["BT_WAVES"]),
            "max_projectiles": int(defined["BT_MAX_PROJ"]),
            "max_consumables": int(defined["BT_MAX_CONS"]),
            "obs_size_pinned": 192,
            "actions": int(defined["BT_ACTIONS"]),
            "weapons": int(defined["BT_NWEAPONS"]),
            "characters": int(defined["BT_NCHARACTERS"]),
            "phase_field_index": fields.index("phase*0.5"),
            "crate_field_index": fields.index("loadout.crate_open"),
            "action_bounds": action_bounds,
            "is_fast_core": True,
            "is_clean_v18": True,
            "default_combat_frame_skip": 1,
        }
        return CoreSchema(192, constants, fields, revision, [], _simple_field_specs(fields))

    if is_fast and "BT_OBS_V44" in defined:
        required = ("BT_ARENA_W", "BT_ARENA_H", "BT_MAX", "BT_SLOTS", "BT_WAVES",
                    "BT_MAX_PROJ", "BT_MAX_CONS", "BT_ACTIONS", "BT_OBS_SIZE",
                    "BT_NWEAPONS", "BT_NCHARACTERS", "BT_OBS_SIZE_PINNED")
        absent = [name for name in required if name not in defined]
        if absent:
            raise ExportError(
                "core headers under %s do not define %s; refusing to emit a "
                "possibly stale observation schema" % (core_dir, ", ".join(absent)))
        pinned = int(defined["BT_OBS_SIZE_PINNED"])
        obs_size = int(defined["BT_OBS_SIZE"])
        if pinned != obs_size or obs_size != 448:
            raise ExportError(
                "brotato_fast_state.h declares BT_OBS_SIZE_PINNED=%d BT_OBS_SIZE=%d "
                "(expected 448 for BT_OBS_V44)" % (pinned, obs_size))
        aw = defined["BT_ARENA_W"]
        ah = defined["BT_ARENA_H"]
        slots = int(defined["BT_SLOTS"])
        fields = [
            "player.hp_or_perm_frac", "player.max_hp_log", "player.perm_hp_log",
            "player.danger_1hp", "player.px/%s" % _fmt_num(aw), "player.py/%s" % _fmt_num(ah),
            "phase.combat", "phase.shop", "phase.level_up", "phase.crate",
            "player.materials_log", "demon.proj_hp_gain_log",
            "player.level_log", "player.xp_frac", "wave.log", "wave.lin",
            "endless_factor_log", "wave.time_left_frac",
            "player.iframe_frac", "player.tardigrade_lin",
            "stat.regen", "stat.armor", "stat.speed", "stat.dodge",
            "stat.percent_damage", "stat.melee_damage", "stat.ranged_damage",
            "stat.elemental_damage", "stat.crit_chance", "stat.luck",
            "stat.harvesting", "stat.attack_speed", "stat.engineering",
            "stat.lifesteal", "stat.range", "stat.curse", "stat.pierce",
            "loadout.expl_dmg", "loadout.pickup_range", "player.tardigrade_log",
            "shop.ban_tokens/8", "interwave.reroll_cost_tanh", "shop.has_free_reroll",
            "loadout.wpn_count/6", "shop.steps/28", "arena.wall_dist_x", "arena.wall_dist_y",
            "demon.pivot_ready",
        ]
        for g in range(32):
            fields.append("guide_item.%d" % g)
        fields += ["set.ethereal", "set.support", "set.heavy", "set.gun_or_precise"]
        fields += [
            "arena.live_enemies", "arena.boss_or_elite", "arena.live_proj",
            "arena.floor_gold_log", "arena.nearest_mat_dx", "arena.nearest_mat_dy",
            "arena.nearest_cons_dx", "arena.nearest_cons_dy",
            "arena.nearest_en_dx", "arena.nearest_en_dy",
            "arena.nearest_pr_dx", "arena.nearest_pr_dy",
        ]
        for ch in range(4):
            for band in range(3):
                for oct_i in range(8):
                    fields.append("radar.ch%d.b%d.o%d" % (ch, band, oct_i))
        for w in range(slots):
            fields += ["weapon%d.id_code" % w, "weapon%d.tier" % w,
                       "weapon%d.cd_or_combine" % w, "weapon%d.is_cursed" % w,
                       "weapon%d.can_act" % w, "weapon%d.is_pivot" % w]
        for i in range(4):
            fields += ["offer%d.kind" % i, "offer%d.id_code" % i,
                       "offer%d.cost_or_rec_or_tier" % i, "offer%d.is_buyable" % i,
                       "offer%d.is_locked" % i, "offer%d.is_cursed" % i,
                       "offer%d.owned_or_dup_or_val" % i, "offer%d.tier_norm" % i]
        for e in range(12):
            fields += ["enemy%d.present" % e, "enemy%d.dx" % e, "enemy%d.dy" % e,
                       "enemy%d.vx" % e, "enemy%d.vy" % e, "enemy%d.lethal" % e,
                       "enemy%d.role" % e, "enemy%d.tcd" % e]
        for p in range(12):
            fields += ["proj%d.present" % p, "proj%d.dx" % p, "proj%d.dy" % p,
                       "proj%d.vx" % p, "proj%d.vy" % p, "proj%d.urg" % p]
        for k in range(5):
            fields += ["pickup%d.present" % k, "pickup%d.dx" % k,
                       "pickup%d.dy" % k, "pickup%d.kind" % k]
        if len(fields) != obs_size:
            raise ExportError(
                "v44 field layout is %d entries but BT_OBS_SIZE=%d"
                % (len(fields), obs_size))
        action_bounds = parse_action_bounds(defined, sources, is_fast=True)
        build_action_map(int(defined["BT_ACTIONS"]), slots, action_bounds)
        constants = {
            "arena_w": aw, "arena_h": ah,
            "max_enemies": int(defined["BT_MAX"]),
            "slots": slots, "waves": int(defined["BT_WAVES"]),
            "max_projectiles": int(defined["BT_MAX_PROJ"]),
            "max_consumables": int(defined["BT_MAX_CONS"]),
            "obs_size_pinned": pinned,
            "actions": int(defined["BT_ACTIONS"]),
            "num_atns": 6,
            "act_sizes": [18, 4, 4, 4, 4, 6],
            "weapons": int(defined["BT_NWEAPONS"]),
            "characters": int(defined["BT_NCHARACTERS"]),
            "phase_field_index": 6,
            "crate_field_index": 9,
            "action_bounds": action_bounds,
            "is_fast_core": True,
            "is_fast_v44": True,
            "is_fast_v45": "BT_OBS_V45" in defined,
            "is_fast_v46": "BT_OBS_V46" in defined,
            "is_fast_v47": "BT_OBS_V47" in defined,
            "default_combat_frame_skip": 2,
        }
        return CoreSchema(obs_size, constants, fields, revision, [], _simple_field_specs(fields))

    if is_fast and "BT_OBS_CLEAN_V18" in defined:
        required = ("BT_ARENA_W", "BT_ARENA_H", "BT_MAX", "BT_SLOTS", "BT_WAVES",
                    "BT_MAX_PROJ", "BT_MAX_CONS", "BT_ACTIONS", "BT_OBS_SIZE",
                    "BT_NWEAPONS", "BT_NCHARACTERS", "BT_OBS_GRID_N",
                    "BT_OBS_GRID_CH", "BT_OBS_SIZE_PINNED")
        absent = [name for name in required if name not in defined]
        if absent:
            raise ExportError(
                "core headers under %s do not define %s; refusing to emit a "
                "possibly stale observation schema" % (core_dir, ", ".join(absent)))
        pinned = int(defined["BT_OBS_SIZE_PINNED"])
        obs_size = int(defined["BT_OBS_SIZE"])
        if pinned != obs_size:
            raise ExportError(
                "brotato_fast_state.h declares BT_OBS_SIZE_PINNED %d but "
                "BT_OBS_SIZE evaluates to %d" % (pinned, obs_size))
        aw = defined["BT_ARENA_W"]
        ah = defined["BT_ARENA_H"]
        slots = int(defined["BT_SLOTS"])
        fields = [
            "player.hp_frac", "player.max_hp_log",
            "player.px/%s" % _fmt_num(aw), "player.py/%s" % _fmt_num(ah),
            "phase*0.5", "player.materials_log", "demon.proj_hp_gain_log",
            "player.level/20", "player.xp_frac", "wave/50",
            "endless_factor_log", "wave.time_left_frac",
            "player.iframe_frac", "player.tardigrade_charges",
            "shop.ban_tokens/8", "interwave.reroll_cost_frac",
            "stat.regen/30", "stat.armor/20", "stat.speed_pct",
            "stat.dodge_frac", "stat.percent_damage", "stat.melee_damage",
            "stat.ranged_damage", "stat.elemental_damage", "stat.crit_chance",
            "stat.luck", "stat.harvesting", "stat.attack_speed",
            "stat.engineering", "stat.lifesteal", "stat.range", "stat.pierce",
            "loadout.expl_dmg", "loadout.pickup_range", "loadout.wpn_count/6",
            "loadout.crate_open",
        ]
        for w in range(slots):
            fields += ["weapon%d.role" % w, "weapon%d.tier" % w,
                       "weapon%d.cd_or_combine" % w]
        for i in range(4):
            fields += ["offer%d.cost_or_tier" % i, "offer%d.survives" % i,
                       "offer%d.net_hp_delta" % i, "offer%d.off_synergy" % i,
                       "offer%d.def_synergy" % i, "offer%d.guide_or_stat" % i,
                       "offer%d.is_wpn_or_recycle" % i]
        fields += [
            "arena.live_enemies", "arena.boss_alive",
            "arena.nearest_mat_dx", "arena.nearest_mat_dy",
            "arena.floor_gold_total",
            "arena.nearest_cons_dx", "arena.nearest_cons_dy",
            "arena.nearest_enemy_dx", "arena.nearest_enemy_dy",
            "arena.nearest_enemy_closing_spd",
        ]
        grid_n = int(defined["BT_OBS_GRID_N"])
        grid_ch = int(defined["BT_OBS_GRID_CH"])
        for ch in range(grid_ch):
            for cell in range(grid_n * grid_n):
                fields += ["grid.ch%d.%d" % (ch, cell)]
        if len(fields) != obs_size:
            raise ExportError(
                "clean v18 field layout is %d entries but BT_OBS_SIZE=%d"
                % (len(fields), obs_size))
        action_bounds = parse_action_bounds(defined, sources, is_fast=True)
        build_action_map(int(defined["BT_ACTIONS"]), slots, action_bounds)
        constants = {
            "arena_w": aw, "arena_h": ah,
            "max_enemies": int(defined["BT_MAX"]),
            "slots": slots, "waves": int(defined["BT_WAVES"]),
            "max_projectiles": int(defined["BT_MAX_PROJ"]),
            "max_consumables": int(defined["BT_MAX_CONS"]),
            "obs_size_pinned": pinned,
            "actions": int(defined["BT_ACTIONS"]),
            "weapons": int(defined["BT_NWEAPONS"]),
            "characters": int(defined["BT_NCHARACTERS"]),
            "phase_field_index": fields.index("phase*0.5"),
            "crate_field_index": fields.index("loadout.crate_open"),
            "action_bounds": action_bounds,
            "is_fast_core": True,
            "is_clean_v18": True,
            "default_combat_frame_skip": 4,
        }
        return CoreSchema(obs_size, constants, fields, revision, [], _simple_field_specs(fields))

    required = ("BT_ARENA_W", "BT_ARENA_H", "BT_MAX", "BT_SLOTS", "BT_WAVES",
                "BT_MAX_PROJ", "BT_MAX_CONS", "BT_ACTIONS", "BT_OBS_SIZE",
                "BT_NITEMS", "BT_NWEAPONS", "BT_NCHARACTERS", "BT_CHARACTER_SLOT_DEFAULT",
                "BT_OBS_T_STATS", "BT_OBS_T_LOCKS", "BT_OBS_T_CRATE",
                "BT_OBS_T_LVLRR", "BT_OBS_T_ITEMS", "BT_OBS_T_BAN",
                "BT_OBS_T_LVLOFF", "BT_OBS_T_ID_HI", "BT_OBS_T_STEAL",
                "BT_OBS_T_V7", "BT_OBS_T_V8", "BT_OBS_SIZE_PINNED")
    absent = [name for name in required if name not in defined]
    if absent:
        raise ExportError(
            "core headers under %s do not define %s; refusing to emit a "
            "possibly stale observation schema" % (core_dir, ", ".join(absent)))

    # The header's literal pin of the composed width, so this exporter can never
    # drift from the bridge/engine consumers that read it instead of re-evaluating
    # the BT_OBS_* expression (brotato_state.h:462-468).
    pinned = int(defined["BT_OBS_SIZE_PINNED"])
    if pinned != int(defined["BT_OBS_SIZE"]):
        raise ExportError(
            "brotato_state.h declares BT_OBS_SIZE_PINNED %d but the composed "
            "BT_OBS_SIZE evaluates to %d; bump both together"
            % (pinned, int(defined["BT_OBS_SIZE"])))

    aw = defined["BT_ARENA_W"]
    ah = defined["BT_ARENA_H"]
    max_enemies = int(defined["BT_MAX"])
    slots = int(defined["BT_SLOTS"])
    waves = int(defined["BT_WAVES"])
    weapons = int(defined["BT_NWEAPONS"])
    characters = int(defined["BT_NCHARACTERS"])
    obs_size = int(defined["BT_OBS_SIZE"])

    t_stats = int(defined["BT_OBS_T_STATS"])
    t_locks = int(defined["BT_OBS_T_LOCKS"])
    t_crate = int(defined["BT_OBS_T_CRATE"])
    t_lvlrr = int(defined["BT_OBS_T_LVLRR"])
    t_items = int(defined["BT_OBS_T_ITEMS"])
    t_ban = int(defined["BT_OBS_T_BAN"])
    t_lvloff = int(defined["BT_OBS_T_LVLOFF"])
    t_id_hi = int(defined["BT_OBS_T_ID_HI"])
    t_steal = int(defined["BT_OBS_T_STEAL"])
    t_v7 = int(defined["BT_OBS_T_V7"])
    t_v8 = int(defined["BT_OBS_T_V8"])
    if (t_stats != 4 or t_lvlrr != 1 or t_crate != 4 or t_ban != 1
            or t_lvloff != 4 or t_id_hi != 11 or t_steal != 5 or t_v7 != 248
            or t_v8 != 138):
        raise ExportError(
            "the v8 target block changed shape (stats=%d, crate=%d, "
            "level-up reroll=%d, ban=%d, level-up offers=%d, id_hi=%d, steal=%d, v7=%d, v8=%d); "
            "the schema mapping needs updating"
            % (t_stats, t_crate, t_lvlrr, t_ban, t_lvloff, t_id_hi, t_steal, t_v7, t_v8))
    guide_items = parse_guide_items(sources)
    if len(guide_items) != t_items:
        raise ExportError("item table has %d entries but BT_OBS_T_ITEMS "
                          "is %d" % (len(guide_items), t_items))

    fields, field_specs = build_obs_field_specs(defined, guide_items, include_v8=True)

    if is_fast and "BT_OBS_FAST_EXT" in defined:
        fast_ext_fields: list[str] = []
        for i in range(4):
            fast_ext_fields += ["demon_shop%d.hp_cost_frac" % i,
                                "demon_shop%d.survives_buy" % i,
                                "demon_shop%d.is_guide_item" % i,
                                "demon_shop%d.is_pivot_weapon" % i,
                                "demon_shop%d.net_hp_delta" % i,
                                "demon_shop%d.off_synergy" % i,
                                "demon_shop%d.def_synergy" % i]
        fast_ext_fields += ["demon_econ.projected_hp_gain",
                            "demon_econ.nearest_mat_dx",
                            "demon_econ.nearest_mat_dy",
                            "demon_econ.floor_gold_total"]
        fast_ext_fields += ["build.speed_pct",
                            "build.dodge_frac",
                            "build.percent_damage",
                            "build.melee_damage",
                            "build.ranged_damage",
                            "build.crit_chance",
                            "build.attack_speed",
                            "build.engineering",
                            "build.lifesteal",
                            "build.range",
                            "build.pierce",
                            "build.explosion_damage",
                            "build.pickup_range",
                            "build.crate_synergy",
                            "build.tardigrade_charges"]
        for k in range(4):
            fast_ext_fields += ["threats.enemy%d_vx" % k,
                                "threats.enemy%d_vy" % k]
        fast_ext_fields += ["threats.boss_alive",
                            "threats.iframe_frac"]
        for oct_i in range(8):
            fast_ext_fields += ["radar%d.enemies" % oct_i,
                                "radar%d.gold" % oct_i,
                                "radar%d.trees_cons" % oct_i]
        grid_n = int(defined.get("BT_OBS_GRID_N", 5))
        grid_ch = int(defined.get("BT_OBS_GRID_CH", 4))
        for ch in range(grid_ch):
            for cell in range(grid_n * grid_n):
                fast_ext_fields += ["grid.ch%d.%d" % (ch, cell)]
        obs_pad = int(defined.get("BT_OBS_PAD", 0))
        for p in range(obs_pad):
            fast_ext_fields += ["fast_pad.%d" % p]
        for label in fast_ext_fields:
            field_specs.append({
                "index": len(field_specs),
                "name": label,
                "dim": 1,
                "norm": label,
                "source": label,
            })
            fields.append(label)

    if len(fields) != obs_size or len(field_specs) != obs_size:
        raise ExportError(
            "core field layout is %d entries but the headers declare "
            "BT_OBS_SIZE=%d; the schema mapping is out of date"
            % (len(fields), obs_size))

    action_bounds = parse_action_bounds(defined, sources, is_fast=is_fast)
    build_action_map(int(defined["BT_ACTIONS"]), slots, action_bounds)
    phase_index = fields.index("phase")
    crate_index = fields.index("crate.offer_kind")
    kind_field = fields.index("shop0.offer_type")
    kind_stride = fields.index("shop1.offer_type") - kind_field
    ban_field = next(i for i, f in enumerate(fields) if f.startswith("target.ban_tokens/"))
    level_up_present_field = fields.index("level_up0.offer_present")
    gold_field = fields.index("materials/100")
    lvl_reroll_price_field = fields.index("level_up.reroll_price")
    steals_field = fields.index("shop.item_steals")
    steal_chance_field = fields.index("shop0.steal_caught_chance")
    weapon_can_combine_field = fields.index("weapon0.can_combine")
    shop_meca_field = fields.index("shop0.is_meca")
    shop_meca_stride = fields.index("shop1.is_meca") - shop_meca_field
    wpn_meca_field = fields.index("weapon0.is_meca")
    wpn_meca_stride = fields.index("weapon1.is_meca") - wpn_meca_field
    crate_can_take_opt1_field = fields.index("crate.can_take_opt1")
    char_field = fields.index("profile.character_id_plus1")
    shop_id_lo_field = fields.index("shop0.content_id_lo")
    shop_id_lo_stride = fields.index("shop1.content_id_lo") - shop_id_lo_field
    shop_id_hi_field = fields.index("shop0.content_id_hi")
    shop_id_hi_stride = fields.index("shop1.content_id_hi") - shop_id_hi_field
    id_lo_mask = int(defined.get("BT_OBS_ID_LO_MASK", 127))
    id_hi_shift = int(defined.get("BT_OBS_ID_HI_SHIFT", 7))
    fisherman_obs_val = (int(defined["BT_CHARACTER_FISHERMAN"]) + 1
                         if "BT_CHARACTER_FISHERMAN" in defined else None)
    bait_id_lo = (((int(defined["BT_ITEM_IDX_BAIT"]) & id_lo_mask) + 1)
                  if "BT_ITEM_IDX_BAIT" in defined else None)
    bait_id_hi = ((int(defined["BT_ITEM_IDX_BAIT"]) >> id_hi_shift)
                  if "BT_ITEM_IDX_BAIT" in defined else None)
    build_action_mask(int(defined["BT_ACTIONS"]), action_bounds, phase_index,
                      crate_index, kind_field, kind_stride,
                      fields.index("shop0.buyable"),
                      fields.index("shop1.buyable") - fields.index("shop0.buyable"),
                      fields.index("shop.reroll_available"),
                      next(i for i, f in enumerate(fields)
                           if f.startswith("weapon0.id")),
                      (next(i for i, f in enumerate(fields)
                            if f.startswith("weapon1.id"))
                       - next(i for i, f in enumerate(fields)
                              if f.startswith("weapon0.id"))),
                      ban_field, level_up_present_field, gold_field,
                      lvl_reroll_price_field, steals_field, steal_chance_field,
                      weapon_can_combine_field, shop_meca_field, shop_meca_stride,
                      wpn_meca_field, wpn_meca_stride, crate_can_take_opt1_field,
                      char_field, fisherman_obs_val,
                      shop_id_lo_field, shop_id_lo_stride,
                      shop_id_hi_field, shop_id_hi_stride,
                      bait_id_lo, bait_id_hi)

    brotato_encoder = None if is_fast else parse_brotato_encoder(defined, sources)

    constants = {
        "arena_w": aw, "arena_h": ah, "max_enemies": max_enemies,
        "slots": slots, "waves": waves,
        "max_projectiles": int(defined["BT_MAX_PROJ"]),
        "max_consumables": int(defined["BT_MAX_CONS"]),
        "obs_size_pinned": pinned,
        "actions": int(defined["BT_ACTIONS"]),
        "weapons": weapons, "characters": characters,
        "shop_records": 4, "profile_fields": 2,
        "weapon_slot_default": int(defined["BT_CHARACTER_SLOT_DEFAULT"]),
        "target_block": {"stats": t_stats, "locks": t_locks, "crate": t_crate,
                         "level_up_reroll": t_lvlrr, "guide_items": t_items,
                         "ban_tokens": t_ban, "level_up_offers": t_lvloff,
                         "id_hi": t_id_hi, "steal": t_steal, "v7": t_v7},
        "guide_items": guide_items,
        "phase_field_index": phase_index,
        "crate_field_index": crate_index,
        "shop_offer_kind_field": kind_field,
        "shop_offer_kind_stride": kind_stride,
        # Mask sources the action_mask conditionals read (indices into `fields`).
        "shop_buyable_field": fields.index("shop0.buyable"),
        "shop_buyable_stride": fields.index("shop1.buyable") - fields.index("shop0.buyable"),
        "reroll_available_field": fields.index("shop.reroll_available"),
        "weapon_id_field": next(i for i, f in enumerate(fields)
                                if f.startswith("weapon0.id")),
        "weapon_id_stride": (next(i for i, f in enumerate(fields)
                                  if f.startswith("weapon1.id"))
                             - next(i for i, f in enumerate(fields)
                                    if f.startswith("weapon0.id"))),
        "ban_field": ban_field,
        "level_up_present_field": level_up_present_field,
        "level_up_present_count": t_lvloff,
        "gold_field": gold_field,
        "lvl_reroll_price_field": lvl_reroll_price_field,
        "shop_item_steals_field": steals_field,
        "shop_steal_chance_field": steal_chance_field,
        "weapon_can_combine_field": weapon_can_combine_field,
        "shop_meca_field": shop_meca_field,
        "shop_meca_stride": shop_meca_stride,
        "wpn_meca_field": wpn_meca_field,
        "wpn_meca_stride": wpn_meca_stride,
        "crate_can_take_opt1_field": crate_can_take_opt1_field,
        "char_field": char_field,
        "fisherman_obs_val": fisherman_obs_val,
        "shop_id_lo_field": shop_id_lo_field,
        "shop_id_lo_stride": shop_id_lo_stride,
        "shop_id_hi_field": shop_id_hi_field,
        "shop_id_hi_stride": shop_id_hi_stride,
        "bait_id_lo": bait_id_lo,
        "bait_id_hi": bait_id_hi,
        "action_bounds": action_bounds,
        "is_fast_core": is_fast,
        "default_combat_frame_skip": 4 if is_fast else 1,
    }
    if brotato_encoder is not None:
        constants["brotato_encoder"] = brotato_encoder
    return CoreSchema(obs_size, constants, fields, revision, [], field_specs)


# ---------------------------------------------------------------------------
# Checkpoint layout
# ---------------------------------------------------------------------------

def build_layout_v44(hidden: int, layers: int):
    """Parameter descriptors for brotato_fast v44 entity encoder + pointer decoder + MinGRU."""
    if hidden % 8 != 0:
        raise ExportError("brotato_fast v44 requires --hidden divisible by 8 (got %d)" % hidden)
    dims = [
        ("encoder.global_w", [hidden, 192]),
        ("encoder.item_emb", [248, 8]),
        ("encoder.en_l1", [16, 8]),
        ("encoder.en_l2", [hidden, 16]),
        ("encoder.pr_l1", [16, 8]),
        ("encoder.pr_l2", [hidden, 16]),
        ("encoder.pk_l1", [16, 8]),
        ("encoder.pk_l2", [hidden, 16]),
        ("encoder.wpn_l1", [16, 32]),
        ("encoder.wpn_l2", [hidden, 16]),
        ("encoder.off_l1", [16, 48]),
        ("encoder.off_l2", [hidden, 16]),
        ("decoder.lin_w", [24, hidden]),
        ("decoder.q_w", [80, hidden]),
        ("decoder.off_kw", [16, 16]),
        ("decoder.wpn_kw", [16, 16]),
        ("decoder.ltau", [8]),
    ]
    for i in range(layers):
        dims.append(("mingru.%d.weight" % i, [3 * hidden, hidden]))
    out = []
    for name, shape in dims:
        numel = 1
        for d in shape:
            numel *= d
        out.append((name, shape, numel))
    return out


def build_layout_v46(hidden: int, layers: int):
    """Parameter descriptors for brotato_fast v46 D=32 DeepSets + RMSNorm + decoupled critic + MinGRU."""
    if hidden % 8 != 0:
        raise ExportError("brotato_fast v46 requires --hidden divisible by 8 (got %d)" % hidden)
    dims = [
        ("encoder.global_w", [hidden, 192]),
        ("encoder.item_emb", [248, 8]),
        ("encoder.en_l1", [32, 8]),
        ("encoder.en_b1", [32]),
        ("encoder.pr_l1", [32, 8]),
        ("encoder.pr_b1", [32]),
        ("encoder.pk_l1", [32, 8]),
        ("encoder.pk_b1", [32]),
        ("encoder.wpn_l1", [32, 32]),
        ("encoder.wpn_b1", [32]),
        ("encoder.off_l1", [32, 48]),
        ("encoder.off_b1", [32]),
        ("encoder.pool_w", [hidden, 320]),
        ("encoder.enc_bias", [hidden]),
        ("encoder.enc_rms_w", [hidden]),
        ("decoder.verb_w", [24, hidden]),
        ("decoder.verb_b", [24]),
        ("decoder.q_w", [160, hidden]),
        ("decoder.off_kw", [32, 32]),
        ("decoder.wpn_kw", [32, 32]),
        ("decoder.ltau", [8]),
        ("decoder.val_w1", [128, hidden]),
        ("decoder.val_b1", [128]),
        ("decoder.val_w2", [128]),
        ("decoder.val_b2", [8]),
    ]
    for i in range(layers):
        dims.append(("mingru.%d.weight" % i, [3 * hidden, hidden]))
    out = []
    for name, shape in dims:
        numel = 1
        for d in shape:
            numel *= d
        out.append((name, shape, numel))
    return out


def build_layout_brotato_emb(hidden: int, layers: int, actions: int,
                             continuous: bool, encoder_cfg: dict):
    """Parameter descriptors in exact registration order for ocean/brotato/brotato_net.cu."""
    emb_d = int(encoder_cfg["emb_dim"])
    dims = [
        ("encoder.proj_w", [hidden, int(encoder_cfg["packed_dim"])]),
        ("encoder.char_emb", [int(encoder_cfg["char_rows"]), emb_d]),
        ("encoder.wpn_emb", [int(encoder_cfg["wpn_rows"]), emb_d]),
        ("encoder.item_emb", [int(encoder_cfg["item_rows"]), emb_d]),
        ("encoder.enemy_emb", [int(encoder_cfg["enemy_rows"]), emb_d]),
        ("decoder.weight", [actions + 1, hidden]),
    ]
    if continuous:
        dims.append(("decoder.logstd", [1, actions]))
    for i in range(layers):
        dims.append(("mingru.%d.weight" % i, [3 * hidden, hidden]))
    out = []
    for name, shape in dims:
        numel = 1
        for d in shape:
            numel *= d
        out.append((name, shape, numel))
    return out


def build_layout(obs_size: int, hidden: int, layers: int, actions: int,
                 continuous: bool, is_v44: bool = False, is_v46: bool = False,
                 encoder_cfg: dict | None = None):
    """Parameter descriptors in exact registration order (name, shape, numel)."""
    if is_v46:
        return build_layout_v46(hidden, layers)
    if is_v44:
        return build_layout_v44(hidden, layers)
    if encoder_cfg is not None:
        return build_layout_brotato_emb(hidden, layers, actions, continuous, encoder_cfg)
    dims = [("encoder.weight", [hidden, obs_size]),
            ("decoder.weight", [actions + 1, hidden])]
    if continuous:
        dims.append(("decoder.logstd", [1, actions]))
    for i in range(layers):
        dims.append(("mingru.%d.weight" % i, [3 * hidden, hidden]))
    out = []
    for name, shape in dims:
        numel = 1
        for d in shape:
            numel *= d
        out.append((name, shape, numel))
    return out


def layout_floats(layout) -> int:
    """float32 count of the LEGACY aligned model (padded), not of a current file."""
    total = 0
    for _, _, numel in layout:
        total = (total + ALIGNMENT_FLOATS - 1) & ~(ALIGNMENT_FLOATS - 1)
        total += numel
    return total


def tensor_offsets(layout) -> list:
    """(name, shape, offset_floats, numel) in the LEGACY aligned model.

    Only used to reason about pre-packing checkpoints; current checkpoints are
    packed (``trainer_tensor_offsets``)."""
    out = []
    off = 0
    for name, shape, numel in layout:
        off = (off + ALIGNMENT_FLOATS - 1) & ~(ALIGNMENT_FLOATS - 1)
        out.append((name, shape, off, numel))
        off += numel
    return out


def trainer_tensor_offsets(layout) -> list:
    """(name, offset_bytes) inside the trainer checkpoint's packed image.

    ``puf_save_weights`` walks the registered tensors in registration order and
    concatenates them with no padding (src/pufferl.cu), so tensor i starts at the
    sum of the float32 sizes before it.
    """
    out = []
    off = 0
    for name, _shape, numel in layout:
        out.append((name, off))
        off += numel * FLOAT_BYTES
    return out


def trainer_checkpoint_floats(layout) -> int:
    """float32 count the trainer checkpoint holds for this layout.

    ``puf_save_weights`` writes ``params_alloc.total_elems`` float32, the sum of
    the registered tensor sizes (src/pufferl.cu; ``total_elems`` accumulates in
    ``_alloc_register``), with no alignment gaps.
    """
    return sum(numel for _name, _shape, numel in layout)


def write_trainer_checkpoint(path: str, layout, fill) -> None:
    """Write a checkpoint exactly as the trainer does (fixtures / tests).

    The registered tensors are concatenated in registration order with no
    padding, reproducing ``puf_save_weights`` byte for byte (src/pufferl.cu).
    ``fill(name, index) -> float`` supplies each tensor's values in registration
    order.
    """
    image = bytearray(trainer_checkpoint_floats(layout) * FLOAT_BYTES)
    for (name, off_bytes), (_n, _shape, numel) in zip(trainer_tensor_offsets(layout),
                                                      layout):
        blob = struct.pack("<%df" % numel,
                           *[fill(name, i) for i in range(numel)])
        image[off_bytes:off_bytes + len(blob)] = blob
    with open(path, "wb") as handle:
        handle.write(bytes(image))


def _validate_dims(obs_size, hidden, layers, actions, continuous):
    if obs_size <= 0:
        raise ExportError("--obs-size must be positive")
    if hidden <= 0:
        raise ExportError("--hidden must be positive")
    if layers <= 0:
        raise ExportError("--layers must be positive")
    if actions <= 0:
        raise ExportError("--actions must be positive")
    if continuous and actions != 1:
        raise ExportError(
            "--continuous requires --actions 1 (the trainer sets continuous "
            "iff every action size is 1)")


def read_checkpoint(path: str, layout):
    """Read and validate a packed checkpoint file against the layout.

    The file must be exactly ``trainer_checkpoint_floats(layout)`` float32: the
    registered tensors concatenated in registration order with no padding, which
    is what ``puf_save_weights`` writes for any shape (the packer walks
    ``alloc->regs`` instead of copying the device image).

    Returns a list of (name, shape, struct-tuple of float32).
    """
    if not os.path.isfile(path):
        raise ExportError("checkpoint not found: %s" % path)
    size = os.path.getsize(path)
    if size % 4 != 0:
        raise ExportError("checkpoint size %d is not a multiple of 4 bytes"
                          % size)
    expected_floats = trainer_checkpoint_floats(layout)
    actual_floats = size // 4
    if actual_floats != expected_floats:
        raise ExportError(
            "checkpoint size mismatch: file has %d float32 (%d bytes), the "
            "layout holds %d float32.\n  check --obs-size/--hidden/--layers/"
            "--actions/--continuous against the training config"
            % (actual_floats, size, expected_floats))

    with open(path, "rb") as handle:
        raw = handle.read()
    offsets = dict(trainer_tensor_offsets(layout))
    tensors = []
    for name, shape, numel in layout:
        values = struct.unpack_from("<%df" % numel, raw, offsets[name])
        tensors.append((name, shape, values))
    return tensors


def check_finite(tensors) -> None:
    for name, _, values in tensors:
        for i, v in enumerate(values):
            if v != v or v in (float("inf"), float("-inf")):
                raise ExportError(
                    "checkpoint tensor %s[%d] is not finite (%r)" % (name, i, v))


def encode_tensor(values) -> str:
    return base64.b64encode(struct.pack("<%df" % len(values), *values)).decode("ascii")


# ---------------------------------------------------------------------------
# Artifact
# ---------------------------------------------------------------------------

def build_artifact(checkpoint_path, tensors, obs_size, hidden, layers, actions,
                   continuous, core: CoreSchema, checkpoint_obs_size=None,
                   train_revision=None, combat_frame_skip: int = 1,
                   arch_override=None, is_v46_layout: bool = False,
                   encoder_cfg: dict | None = None):
    if checkpoint_obs_size is None:
        checkpoint_obs_size = obs_size
    if actions != core.constants["actions"]:
        raise ExportError(
            "decoder width %d is not the live core action count %d; an "
            "artifact must carry the action space its trainer used"
            % (actions, core.constants["actions"]))
    action_map = build_action_map(actions, core.constants["slots"],
                                  core.constants["action_bounds"])
    encoded = []
    for name, shape, values in tensors:
        encoded.append({
            "name": name,
            "shape": shape,
            "dtype": "f32le",
            "data": encode_tensor(values),
        })

    with open(checkpoint_path, "rb") as handle:
        digest = hashlib.sha256(handle.read()).hexdigest()

    is_v44 = bool(core.constants.get("is_fast_v44", False))
    layout_dict = {
        "obs_size": obs_size,
        "hidden": hidden,
        "layers": layers,
        "actions": actions,
        "continuous": bool(continuous),
        "num_heads": 6 if is_v44 else 1,
        "head_sizes": [18, 4, 4, 4, 4, 6] if is_v44 else [actions],
        # Per-action legality mask the env supplies (width = action count,
        # 1 = legal).  Masked-off logits become `masked_logit` before the
        # argmax in game, exactly as the trainer does before its softmax
        # (src/algo.cu:1364-1371).
        "mask_size": actions,
        "masked_logit": MASKED_LOGIT,
        "combat_frame_skip": int(combat_frame_skip),
    }
    if is_v44:
        if arch_override is not None:
            layout_dict["arch"] = arch_override
        elif is_v46_layout or core.constants.get("is_fast_v46", False):
            layout_dict["arch"] = "brotato_fast_v46"
        elif core.constants.get("is_fast_v45", False):
            layout_dict["arch"] = "brotato_fast_v45"
        else:
            layout_dict["arch"] = "brotato_fast_v44"
        layout_dict["num_atns"] = 6
        layout_dict["act_sizes"] = [18, 4, 4, 4, 4, 6]
    elif encoder_cfg is not None:
        layout_dict["arch"] = "brotato_emb"
        layout_dict["encoder"] = dict(encoder_cfg)

    artifact = {
        "format": FORMAT,
        "format_version": FORMAT_VERSION,
        "alignment_floats": ALIGNMENT_FLOATS,
        "weight_order": [name for name, _, _ in tensors],
        "layout": layout_dict,
        "observation_schema": {
            "core_obs_size": core.obs_size,
            "obs_size": obs_size,
            "matches_layout": obs_size == core.obs_size,
            "constants": core.constants,
            "fields": core.fields,
            "revision": core.revision,
        },
        "action_map": action_map,
        "action_mask": (
            build_clean_action_mask(
                actions, core.constants["action_bounds"],
                core.constants["phase_field_index"],
                core.constants["crate_field_index"])
            if (core.constants.get("is_clean_v18") or is_v44) else
            build_action_mask(
                actions, core.constants["action_bounds"],
                core.constants["phase_field_index"],
                core.constants["crate_field_index"],
                core.constants["shop_offer_kind_field"],
                core.constants["shop_offer_kind_stride"],
                core.constants["shop_buyable_field"],
                core.constants["shop_buyable_stride"],
                core.constants["reroll_available_field"],
                core.constants["weapon_id_field"],
                core.constants["weapon_id_stride"],
                core.constants["ban_field"],
                core.constants["level_up_present_field"],
                core.constants["gold_field"],
                core.constants["lvl_reroll_price_field"],
                core.constants.get("shop_item_steals_field"),
                core.constants.get("shop_steal_chance_field"),
                core.constants.get("weapon_can_combine_field"),
                core.constants.get("shop_meca_field"),
                core.constants.get("shop_meca_stride", 7),
                core.constants.get("wpn_meca_field"),
                core.constants.get("wpn_meca_stride", 8),
                core.constants.get("crate_can_take_opt1_field"),
                core.constants.get("char_field"),
                core.constants.get("fisherman_obs_val"),
                core.constants.get("shop_id_lo_field"),
                core.constants.get("shop_id_lo_stride", 3),
                core.constants.get("shop_id_hi_field"),
                core.constants.get("shop_id_hi_stride", 1),
                core.constants.get("bait_id_lo"),
                core.constants.get("bait_id_hi"))),
        "tensors": encoded,
        "source_checkpoint": {
            "path": os.path.basename(checkpoint_path),
            "size_bytes": os.path.getsize(checkpoint_path),
            "floats": trainer_checkpoint_floats(
                build_layout(checkpoint_obs_size, hidden, layers, actions,
                             continuous, is_v44=is_v44, is_v46=is_v46_layout,
                             encoder_cfg=encoder_cfg)),
            "obs_size": checkpoint_obs_size,
            "sha256": digest,
            "train_time_revision": train_revision,
            "packed": True,
            # Device parameter-image padding (alloc_create); the file is packed
            # and does NOT contain these gap bytes.
            "trainer_alignment_bytes": TRAINER_ALIGNMENT_BYTES,
        },
        "notes": {
            "encoder": (
                ("brotato_emb (ocean/brotato/brotato_net.cu): gather cont_dim "
                 "continuous features, decode 7-bit split categorical IDs, look up "
                 "char/wpn/item/enemy embeddings (row 0 forced to 0), zero-pad to "
                 "packed_dim, then project packed @ proj_w^T")
                if encoder_cfg is not None else
                ("linear, out = x @ W_enc^T (no bias, no activation); "
                 "encoder_forward, src/algo.cu:575-584, puf_mm at "
                 "src/algo.cu:137-146")
            ),
            "mingru": ("per layer: combined = x @ W^T -> [hidden, gate, proj]; "
                       "gate_sig = sigmoid_f(gate); "
                       "hidden_tilde = hidden >= 0 ? hidden + 0.5 : sigmoid_f(hidden); "
                       "mingru_out = lerp_f(state, hidden_tilde, gate_sig); "
                       "proj_sig = sigmoid_f(proj); "
                       "out = proj_sig * mingru_out + (1 - proj_sig) * x; "
                       "next_state = mingru_out (mingru_gate, src/algo.cu:218-244; "
                       "sigmoid src/algo.cu:207, lerp src/algo.cu:212)"),
            "decoder": ("linear, out = x @ W_dec^T (decoder_forward, "
                        "src/algo.cu:635-643); the first `actions` columns are "
                        "logits, the last column is the scalar value "
                        "(src/pufferl.cu:702, src/algo.cu:564-573)"),
            "action": "argmax over the logits of head 0",
            "action_mask": (
                "optional per-action legality vector of length `actions` "
                "(1 = legal); masked-off logits become `layout.masked_logit` "
                "before the argmax, which is exactly what the trainer does "
                "before its softmax (load_logit_masked, src/algo.cu:1364-1371). "
                "The mask is NOT part of the observation: the environment "
                "supplies it (Agent.action_mask, src/pufferenv.h:29) and the "
                "in-game forward must be given the same mask. No mask means "
                "every action is legal, which is what the sim env currently "
                "supplies (ocean/brotato/brotato.h:443)."),
            "checkpoint": (
                "float32 in registration order (%s; weights_create, "
                "src/algo.cu:982-990), packed with no padding (puf_save_weights, "
                "src/pufferl.cu), independent of the device parameter image's "
                "16-byte alignment." % ", ".join(name for name, _, _ in tensors)),
            "weapon_cooldown": (
                "weapon*.cooldown_frac is 0.0 in the shop phase (phase 1): the "
                "shop scene has no live weapon attack clock, so every weapon is "
                "reported ready and the stored cooldown counter is not reset"),
            "observation_schema": (
                "fields/divisors are read from the live core headers at export "
                "time; observation_schema.revision is the sha256 of those "
                "headers. That revision describes the schema THIS artifact was "
                "labelled with; it does NOT prove which revision trained the "
                "weights (see source_checkpoint.train_time_revision)."),
        },
    }
    return artifact


def resolve_shop_action_budget(meta: dict, config_path: Path) -> int:
    if "shop_action_budget" in meta:
        budget = meta["shop_action_budget"]
    else:
        config = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";", "#"))
        config.read(config_path, encoding="utf-8")
        budget = config.getint("env", "shop_action_budget", fallback=64)
    if type(budget) is not int or not 0 <= budget <= 2147483647:
        raise ValueError("shop_action_budget 必须是非负的 32 位整数")
    return budget


def resolve_shop_lock_toggle_cap(meta: dict, config_path: Path | None) -> int:
    if "shop_lock_toggle_cap" in meta:
        cap = meta["shop_lock_toggle_cap"]
    else:
        config = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=(";", "#"))
        if config_path is not None:
            config.read(config_path, encoding="utf-8")
        cap = config.getint("env", "shop_lock_toggle_cap", fallback=0)
    if type(cap) is not int:
        raise ValueError("shop_lock_toggle_cap 必须是整数")
    return min(3, max(0, cap))


def export(checkpoint_path: str, output_path: str, obs_size, hidden: int,
           layers: int, actions: int, continuous: bool = False,
           overwrite: bool = True,
           core_dir=None, train_revision=None,
           combat_frame_skip=None, fast_v44: bool = False,
           fast_v45: bool = False, fast_v46: bool = False,
           fast_v47: bool = False, linear_encoder: bool = False,
           shop_action_budget: int | None = None,
           shop_lock_toggle_cap: int | None = None,
           config_path: Path | None = None) -> dict:
    if (fast_v44 or fast_v45 or fast_v46 or fast_v47) and core_dir is None:
        core_dir = DEFAULT_CORE_DIR.parent / "brotato_fast"
    core = read_core_schema(core_dir, legacy_obs_size=obs_size)
    is_v44 = bool(core.constants.get("is_fast_v44", False))
    is_v45 = bool(core.constants.get("is_fast_v45", False))
    is_v46 = bool(core.constants.get("is_fast_v46", False))
    is_v47 = bool(core.constants.get("is_fast_v47", False))
    if fast_v44 and not is_v44:
        raise ExportError("--fast-v44 requested but core headers under %s lack BT_OBS_V44" % core_dir)
    if fast_v45 and not is_v45:
        raise ExportError("--fast-v45 requested but core headers under %s lack BT_OBS_V45" % core_dir)
    if fast_v46 and not is_v46:
        raise ExportError("--fast-v46 requested but core headers under %s lack BT_OBS_V46" % core_dir)
    if fast_v47 and not is_v47:
        raise ExportError("--fast-v47 requested but core headers under %s lack BT_OBS_V47" % core_dir)
    use_v46_layout = bool(fast_v46 or fast_v47) or ((is_v46 or is_v47) and not fast_v44 and not fast_v45)
    arch_override = ("brotato_fast_v46" if (fast_v46 or fast_v47)
                     else ("brotato_fast_v45" if fast_v45
                           else ("brotato_fast_v44" if fast_v44 else None)))
    encoder_cfg = None
    if not is_v44 and not core.constants.get("is_fast_core", False) and not linear_encoder:
        encoder_cfg = core.constants.get("brotato_encoder")
    if obs_size is None:
        obs_size = core.obs_size
    if combat_frame_skip is None:
        combat_frame_skip = int(core.constants.get("default_combat_frame_skip", 1))
    _validate_dims(obs_size, hidden, layers, actions, continuous)

    # Clean cutover: the artifact's observation width must BE the live core
    # schema. There is no opt-out, no padding and no migration, so an artifact
    # can never be labelled with a schema the core does not have.
    if obs_size != core.obs_size:
        raise ExportError(
            "observation width %d is not the live core schema %d; retrain at "
            "the live width (there is no padding or migration)"
            % (obs_size, core.obs_size))

    layout = build_layout(obs_size, hidden, layers, actions, continuous,
                          is_v44=is_v44, is_v46=use_v46_layout,
                          encoder_cfg=encoder_cfg)
    tensors = read_checkpoint(checkpoint_path, layout)
    check_finite(tensors)
    artifact = build_artifact(checkpoint_path, tensors, obs_size, hidden,
                              layers, actions, continuous, core,
                              checkpoint_obs_size=obs_size,
                              train_revision=train_revision,
                              combat_frame_skip=combat_frame_skip,
                              arch_override=arch_override,
                              is_v46_layout=use_v46_layout,
                              encoder_cfg=encoder_cfg)
    if shop_action_budget is None or shop_lock_toggle_cap is None:
        sidecar = Path(str(checkpoint_path) + ".meta.json")
        meta = json.loads(sidecar.read_text(encoding="utf-8")) if sidecar.is_file() else {}
        config_path = config_path or DEFAULT_CORE_DIR.parents[1] / "config/brotato.ini"
        if shop_action_budget is None:
            shop_action_budget = resolve_shop_action_budget(meta, config_path)
        if shop_lock_toggle_cap is None:
            shop_lock_toggle_cap = resolve_shop_lock_toggle_cap(meta, config_path)
    artifact["layout"]["shop_lock_toggle_cap"] = shop_lock_toggle_cap
    artifact["layout"]["shop_action_budget"] = shop_action_budget
    if not overwrite and os.path.exists(output_path):
        raise ExportError("output already exists: %s" % output_path)
    tmp = output_path + ".tmp"
    with open(tmp, "w") as handle:
        json.dump(artifact, handle, separators=(",", ":"))
    os.replace(tmp, output_path)
    return artifact


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Export a native PufferLib policy checkpoint to a portable "
                    "JSON artifact (src/pufferl.cu puf_save_weights format).")
    parser.add_argument("--checkpoint", required=True,
                        help="trainer checkpoint .bin (puf_save_weights dump: "
                             "float32, registration order, 8-float aligned)")
    parser.add_argument("--output", required=True, help="artifact JSON to write")
    parser.add_argument("--obs-size", type=int, default=None,
                        help="encoder input width in the checkpoint; defaults to "
                             "the live core schema width. New exports must equal it")
    parser.add_argument("--hidden", type=int, required=True)
    parser.add_argument("--layers", type=int, required=True,
                        help="MinGRU layer count")
    parser.add_argument("--actions", type=int, default=None,
                        help="total discrete action count (decoder logits; default 35 with --fast-v44)")
    parser.add_argument("--fast-v44", action="store_true",
                        help="export a brotato_fast v44 entity-encoder + pointer-decoder checkpoint "
                             "(stamps arch=brotato_fast_v44; defaults: obs-size=448, actions=35, skip=2)")
    parser.add_argument("--fast-v45", action="store_true",
                        help="export a brotato_fast v45 checkpoint "
                             "(stamps arch=brotato_fast_v45; split 6+6 proj obs, slash angle/timer, "
                             "interwave threat/mirror/one_hp; defaults: obs-size=448, actions=35, skip=2)")
    parser.add_argument("--fast-v46", action="store_true",
                        help="export a brotato_fast v46 checkpoint "
                             "(stamps arch=brotato_fast_v46; D=32 DeepSets [Max||ScaledSum] + RMSNorm + "
                             "decoupled 2-layer critic; defaults: obs-size=448, actions=35, skip=2)")
    parser.add_argument("--fast-v47", action="store_true",
                        help="export a brotato_fast v47 Sim2Real checkpoint "
                             "(same v46 D=32 DeepSets + decoupled critic layout, stamps arch=brotato_fast_v46)")
    parser.add_argument("--continuous", action="store_true",
                        help="decoder registers a logstd row (trainer: actions == 1)")
    parser.add_argument("--core-dir", default=None,
                        help="directory holding brotato.h/brotato_core.h/"
                             "brotato_state.h and the weapon/character schema headers "
                             "(default: %s)" % DEFAULT_CORE_DIR)
    parser.add_argument("--train-revision", default=None,
                        help="optional revision label (e.g. core header hashes) "
                             "recorded as the training-time revision of the weights")
    parser.add_argument("--combat-frame-skip", type=int, default=None,
                        help="combat action repeat K stamped in layout (default: 4 "
                             "for brotato_fast, 1 for parity brotato)")
    parser.add_argument("--linear-encoder", action="store_true",
                        help="read legacy pure-linear encoder.weight [hidden, obs_size] "
                             "instead of ocean/brotato/brotato_net.cu embedding encoder")
    parser.add_argument("--config", type=Path)
    parser.add_argument("--no-overwrite", action="store_true")
    return parser


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)
    fast_flags = (int(bool(args.fast_v44)) + int(bool(args.fast_v45))
                  + int(bool(args.fast_v46)) + int(bool(args.fast_v47)))
    if fast_flags > 1:
        print("export_policy: pass at most one of --fast-v44, --fast-v45, --fast-v46, and --fast-v47", file=sys.stderr)
        return 2
    is_fast_entity = fast_flags > 0
    actions = args.actions if args.actions is not None else (35 if is_fast_entity else None)
    if actions is None:
        print("export_policy: --actions is required (unless --fast-v44/--fast-v45/--fast-v46/--fast-v47 is given)", file=sys.stderr)
        return 2
    try:
        artifact = export(args.checkpoint, args.output, args.obs_size,
                          args.hidden, args.layers, actions,
                          args.continuous, overwrite=not args.no_overwrite,
                          core_dir=args.core_dir,
                          train_revision=args.train_revision,
                          combat_frame_skip=args.combat_frame_skip,
                          fast_v44=args.fast_v44,
                          fast_v45=args.fast_v45,
                          fast_v46=args.fast_v46,
                          fast_v47=args.fast_v47,
                          linear_encoder=args.linear_encoder, config_path=args.config)
    except ExportError as exc:
        print("export_policy: %s" % exc, file=sys.stderr)
        return 1
    except OSError as exc:
        print("export_policy: %s" % exc, file=sys.stderr)
        return 1
    layout = artifact["layout"]
    schema = artifact["observation_schema"]
    print("wrote %s" % args.output)
    print("  format        : %s v%d" % (artifact["format"], artifact["format_version"]))
    print("  layout        : obs=%d hidden=%d layers=%d actions=%d continuous=%s"
          % (layout["obs_size"], layout["hidden"], layout["layers"],
             layout["actions"], layout["continuous"]))
    print("  core schema   : obs=%d matches=%s arena=%sx%s max_enemies=%s"
          % (schema["core_obs_size"], schema["matches_layout"],
             _fmt_num(schema["constants"]["arena_w"]),
             _fmt_num(schema["constants"]["arena_h"]),
             schema["constants"]["max_enemies"]))
    print("  weight_order  : %s" % ", ".join(artifact["weight_order"]))
    print("  source sha256 : %s" % artifact["source_checkpoint"]["sha256"])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
