#!/usr/bin/env python3
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import math
import os
import random
import re
import subprocess
import sys
from pathlib import Path
from typing import Any, Sequence

_BUILD_INPUT_SUFFIXES = frozenset({".c", ".cc", ".cpp", ".h", ".hpp", ".inc", ".cu", ".cuh"})
_BUILD_INPUT_SKIP_DIRS = frozenset({"bridge", "__pycache__", ".git", "build"})
_LAYOUT_KV_RE = re.compile(r"([A-Za-z0-9_]+)=([^\s]+)")


V7_STRUCTURAL_LAYOUT_HASH = "1b1c35998b58375a4f5bae5089c25811f8ded1e9f2748283a3f9a69624c9db8f"
V8_STRUCTURAL_LAYOUT_HASH = "05fff4189455f74010c5de87b8c59f6581c9f51d5478cdf43d8f5fdcb3f532b8"
DEFAULT_STATE_BYTES = 1691488
V3_CLAMP_LOSS_WARN_THRESHOLD = 0.01
_V3_NAME_RE = re.compile(r"(?:^|[_\-/])v3(?:\.ini|$|[_\-])")

_TRAIN_OVERRIDE_KEYS: tuple[tuple[str, str, str], ...] = (
    ("checkpoint_interval", "base", "checkpoint_interval"),
    ("zone", "env", "zone"),
    ("zones", "env", "zones"),
    ("seed_offset", "env", "seed_offset"),
    ("action_repeat", "env", "action_repeat"),
    ("shop_action_budget", "env", "shop_action_budget"),
    ("shop_lock_toggle_cap", "env", "shop_lock_toggle_cap"),
    ("horizon", "train", "horizon"),
    ("gamma", "train", "gamma"),
    ("gae_lambda", "train", "gae_lambda"),
    ("vtrace", "train", "vtrace"),
    ("learning_rate", "train", "learning_rate"),
    ("ent_coef", "train", "ent_coef"),
    ("menu_ent_mult", "train", "menu_ent_mult"),
    ("clip_coef", "train", "clip_coef"),
    ("vf_coef", "train", "vf_coef"),
    ("vf_clip_coef", "train", "vf_clip_coef"),
    ("max_grad_norm", "train", "max_grad_norm"),
)

# Explicit compatibility map from legacy text-derived hashes to structural hashes.
# Any legacy hash outside this table is rejected loudly.
LEGACY_LAYOUT_HASH_MAP: dict[str, dict[str, Any]] = {
    "36e3ef764e26fb65e3daec660d6513ed9aba2d6e6bad2c76413e63a86f1616b7": {
        "structural_hash": V7_STRUCTURAL_LAYOUT_HASH,
        "obs_size": 737,
        "actions": 56,
        "label": "v7_legacy_4e9acc1",
    },
    "a818a64207e6ae585b920b6ef74fd07fed9f80b02503313d66b5e6d553a62e61": {
        "structural_hash": V7_STRUCTURAL_LAYOUT_HASH,
        "obs_size": 737,
        "actions": 56,
        "label": "v7_legacy_4662928",
    },
    "88b4a430b9a2a6b23a5562134653e12476ad301f760036b2ea86ac5b264ef77f": {
        "structural_hash": V8_STRUCTURAL_LAYOUT_HASH,
        "obs_size": 875,
        "actions": 56,
        "label": "v8_legacy_3b48b8b",
    },
}


def resolve_legacy_layout_hash(
    layout_hash: str,
    obs_size: int | None,
    actions: int | None,
) -> tuple[str, dict[str, Any] | None]:
    entry = LEGACY_LAYOUT_HASH_MAP.get(layout_hash)
    if entry is None:
        return layout_hash, None
    if obs_size is not None and int(obs_size) != int(entry["obs_size"]):
        return layout_hash, None
    if actions is not None and int(actions) != int(entry["actions"]):
        return layout_hash, None
    return str(entry["structural_hash"]), entry


def check_layout_hash_compatible(
    ckpt_hash: Any,
    ckpt_obs_size: int | None,
    ckpt_actions: int | None,
    target_hash: str,
    target_obs_size: int,
    target_actions: int,
) -> tuple[bool, str]:
    if not isinstance(ckpt_hash, str) or not ckpt_hash or ckpt_hash == "none":
        return False, "missing_hash"
    if not isinstance(target_hash, str) or not target_hash or target_hash == "none":
        return False, "missing_target_hash"
    if ckpt_obs_size is None or int(ckpt_obs_size) != int(target_obs_size):
        return False, "obs_size_mismatch"
    if ckpt_actions is None or int(ckpt_actions) != int(target_actions):
        return False, "actions_mismatch"
    if ckpt_hash == target_hash:
        return True, "exact"

    resolved_ckpt, ckpt_entry = resolve_legacy_layout_hash(ckpt_hash, ckpt_obs_size, ckpt_actions)
    resolved_target, target_entry = resolve_legacy_layout_hash(target_hash, target_obs_size, target_actions)
    if resolved_ckpt == resolved_target and (ckpt_entry is not None or target_entry is not None):
        label = ckpt_entry["label"] if ckpt_entry is not None else target_entry["label"]
        return True, f"legacy_map:{label}"
    return False, "mismatch"


def _puffer_root(explicit: str | None) -> Path:
    if explicit:
        return Path(explicit).resolve()
    return Path(__file__).resolve().parents[1]


def _canonical_sha256(obj: Any) -> str:
    raw = json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("utf-8")
    return hashlib.sha256(raw).hexdigest()


def _git_commit(repo_dir: Path) -> str:
    override = os.environ.get("PUFFER_GIT_COMMIT_OVERRIDE", "").strip()
    if override:
        return override
    for exe in ("git", "git.exe", "/mnt/c/Program Files/Git/cmd/git.exe"):
        try:
            res = subprocess.run(
                [exe, "rev-parse", "HEAD"],
                cwd=str(repo_dir),
                capture_output=True,
                text=True,
                check=False,
            )
        except FileNotFoundError:
            continue
        if res.returncode == 0 and res.stdout.strip():
            return res.stdout.strip()
    return "unknown"


def _iter_build_input_files(puffer_dir: Path) -> list[tuple[str, Path]]:
    items: list[tuple[str, Path]] = []
    build_sh = puffer_dir / "build.sh"
    if build_sh.is_file():
        items.append(("build.sh", build_sh))

    roots = (
        puffer_dir / "src",
        puffer_dir / "ocean" / "brotato",
        puffer_dir / "vendor",
    )
    for root in roots:
        if not root.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = sorted(
                d for d in dirnames
                if d not in _BUILD_INPUT_SKIP_DIRS and not d.startswith(".")
            )
            base = Path(dirpath)
            for fname in sorted(filenames):
                p = base / fname
                if p.suffix.lower() not in _BUILD_INPUT_SUFFIXES:
                    continue
                if not p.is_file():
                    continue
                rel = p.relative_to(puffer_dir).as_posix()
                items.append((rel, p))
    items.sort(key=lambda pair: pair[0])
    return items


def compute_build_inputs_hash(puffer_dir: Path) -> str:
    root = puffer_dir.resolve()
    total = hashlib.sha256()
    for rel, path in _iter_build_input_files(root):
        raw = path.read_bytes().replace(b"\r\n", b"\n")
        file_sha = hashlib.sha256(raw).hexdigest()
        total.update(rel.encode("utf-8"))
        total.update(b"\0")
        total.update(file_sha.encode("ascii"))
        total.update(b"\n")
    return total.hexdigest()


def parse_binary_layout_output(text: str) -> dict[str, Any]:
    stripped = text.strip()
    if stripped.startswith("{"):
        data = json.loads(stripped)
        if not isinstance(data, dict):
            raise RuntimeError(f"unexpected JSON layout output: {text!r}")
        return {
            "env": str(data.get("env", "")),
            "obs_size": int(data["obs_size"]),
            "num_atns": int(data["num_atns"]),
            "act_n": int(data["act_n"]),
            "layout_hash": str(data.get("layout_hash", "none")),
            "git_commit": str(data.get("git_commit", "unknown")),
            "build_inputs_hash": str(data.get("build_inputs_hash", "unknown")),
            "cuda_arch": str(data.get("cuda_arch", "unknown")),
            "nvcc_version": str(data.get("nvcc_version", "unknown")),
        }

    kv: dict[str, str] = {}
    for line in stripped.splitlines():
        pairs = _LAYOUT_KV_RE.findall(line)
        if any(k == "obs_size" for k, _ in pairs):
            kv = dict(pairs)
            break
    if "obs_size" not in kv or "num_atns" not in kv or "act_n" not in kv:
        raise RuntimeError(f"unexpected layout output: {text!r}")
    return {
        "env": kv.get("env", ""),
        "obs_size": int(kv["obs_size"]),
        "num_atns": int(kv["num_atns"]),
        "act_n": int(kv["act_n"]),
        "layout_hash": kv.get("layout_hash", "none"),
        "git_commit": kv.get("git_commit", "unknown"),
        "build_inputs_hash": kv.get("build_inputs_hash", "unknown"),
        "cuda_arch": kv.get("cuda_arch", "unknown"),
        "nvcc_version": kv.get("nvcc_version", "unknown"),
    }


def read_binary_build_info(bin_path: Path) -> dict[str, Any]:
    path = Path(bin_path).resolve()
    res = subprocess.run(
        [str(path), "layout", "--json"],
        capture_output=True,
        text=True,
        check=False,
    )
    if res.returncode != 0:
        res = subprocess.run(
            [str(path), "layout"],
            capture_output=True,
            text=True,
            check=False,
        )
    if res.returncode != 0:
        raise RuntimeError(f"binary layout failed (rc={res.returncode}): {res.stderr.strip()}")
    return parse_binary_layout_output(res.stdout)


def verify_binary_matches_source(puffer_dir: Path, bin_path: Path) -> dict[str, Any]:
    root = puffer_dir.resolve()
    source_inputs_hash = compute_build_inputs_hash(root)
    layout = read_layout(root)
    bin_info = read_binary_build_info(bin_path)
    inputs_match = (
        bin_info.get("build_inputs_hash") == source_inputs_hash
        and source_inputs_hash != "unknown"
    )
    layout_ok, layout_mode = check_layout_hash_compatible(
        bin_info.get("layout_hash"),
        bin_info.get("obs_size"),
        bin_info.get("act_n"),
        str(layout["layout_hash"]),
        int(layout["obs_size"]),
        int(layout["actions"]),
    )
    return {
        "matches": bool(inputs_match and layout_ok),
        "inputs_match": bool(inputs_match),
        "layout_match": bool(layout_ok),
        "layout_match_mode": layout_mode,
        "source_build_inputs_hash": source_inputs_hash,
        "binary_build_inputs_hash": bin_info.get("build_inputs_hash", "unknown"),
        "source_layout_hash": str(layout["layout_hash"]),
        "binary_layout_hash": bin_info.get("layout_hash", "none"),
        "binary_git_commit": bin_info.get("git_commit", "unknown"),
        "binary_cuda_arch": bin_info.get("cuda_arch", "unknown"),
        "binary_nvcc_version": bin_info.get("nvcc_version", "unknown"),
        "binary_info": bin_info,
    }


def read_supported_characters(core_dir: Path) -> list[dict[str, Any]]:
    header = (core_dir / "brotato_characters.h").read_text(encoding="utf-8", errors="replace")

    wpn_match = re.search(
        r"BT_CHARACTER_START_WEAPONS\s*\[\s*\d+\s*\]\s*=\s*\{([^}]*)\}",
        header,
        re.DOTALL,
    )
    start_weapons = re.findall(r'"([^"]+)"', wpn_match.group(1)) if wpn_match else []

    tbl_match = re.search(
        r"BT_CHARACTERS\s*\[[^\]]+\]\s*=\s*\{(.*?)\n\};",
        header,
        re.DOTALL,
    )
    if tbl_match is None:
        raise RuntimeError(f"cannot parse BT_CHARACTERS from {core_dir / 'brotato_characters.h'}")

    # 提取器会在起始武器之前插入角色效果字段，按声明名读取数值列。
    definition = re.search(r"typedef struct BtCharacterDef\s*\{(.*?)\}\s*BtCharacterDef;", header, re.DOTALL)
    if definition is None or wpn_match is None:
        raise RuntimeError("缺少角色定义或起始武器表")
    fields = re.findall(r"^\s*(?:unsigned\s+)?(?:char|short|int|float|double)\s+(\w+)\s*;",
                        definition.group(1), re.MULTILINE)
    entry_re = re.compile(
        r'\{\s*BT_HOST_ONLY\(\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*\)(.*?)\}',
        re.DOTALL,
    )
    characters: list[dict[str, Any]] = []
    for idx, match in enumerate(entry_re.finditer(tbl_match.group(1))):
        char_id, token, body = match.group(1), match.group(2), match.group(3)
        body_clean = re.sub(r"/\*.*?\*/", "", body, flags=re.DOTALL)
        nums = [t.strip() for t in body_clean.split(",") if t.strip()]
        values = dict(zip(fields, nums, strict=True))
        weapon_slots = int(values["weapon_slots"], 0)
        start_first = int(values["start_first"], 0)
        start_count = int(values["start_count"], 0)
        if start_first + start_count > len(start_weapons):
            raise RuntimeError(f"{char_id} 的起始武器范围越界")
        weapons = start_weapons[start_first : start_first + start_count]
        characters.append(
            {
                "index": idx,
                "id": char_id,
                "name": token,
                "weapon_slots": weapon_slots,
                "starting_weapons": weapons,
            }
        )
    if not characters:
        raise RuntimeError("no character rows parsed from brotato_characters.h")
    return characters


def read_layout(puffer_dir: Path, bin_path: Path | None = None) -> dict[str, Any]:
    core_dir = puffer_dir / "ocean" / "brotato"
    policy_dir = core_dir / "policy"
    if str(policy_dir) not in sys.path:
        sys.path.insert(0, str(policy_dir))
    import export_policy  # type: ignore

    schema = export_policy.read_core_schema(core_dir=core_dir)
    actions = int(schema.constants["actions"])
    slots = int(schema.constants["slots"])
    action_map = export_policy.build_action_map(actions, slots, schema.constants["action_bounds"])

    contract_path = core_dir / "bridge" / "state_contract.json"
    contract_bytes = contract_path.read_bytes()
    contract_json = json.loads(contract_bytes.decode("utf-8"))
    contract_sha256 = hashlib.sha256(contract_bytes).hexdigest()
    contract_version = contract_json.get("contract_version")

    hash_info = export_policy.compute_structural_layout_hash(
        obs_size=schema.obs_size,
        actions=actions,
        field_specs=schema.field_specs,
        action_bounds=schema.constants["action_bounds"],
        action_map=action_map,
        encoder_cfg=schema.constants.get("brotato_encoder"),
        state_contract_version=contract_version,
    )

    commit = _git_commit(puffer_dir)
    bin_info: dict[str, Any] | None = None
    if bin_path is not None and Path(bin_path).is_file():
        try:
            bin_info = read_binary_build_info(Path(bin_path))
        except Exception:
            bin_info = None
        if commit == "unknown" and bin_info is not None:
            emb_commit = str(bin_info.get("git_commit", "")).strip()
            if emb_commit and emb_commit not in ("unknown", "None"):
                commit = emb_commit

    characters = read_supported_characters(core_dir)
    out: dict[str, Any] = {
        "base_commit": commit,
        "build_inputs_hash": compute_build_inputs_hash(puffer_dir),
        "obs_size": schema.obs_size,
        "actions": actions,
        "num_atns": 1,
        "characters_count": len(characters),
        "characters": [c["name"] for c in characters],
        "character_profiles": characters,
        "hash_scheme": hash_info["hash_scheme"],
        "layout_hash": hash_info["layout_hash"],
        "obs_layout_sha256": hash_info["obs_layout_sha256"],
        "action_layout_sha256": hash_info["action_layout_sha256"],
        "encoder_layout_sha256": hash_info["encoder_layout_sha256"],
        "field_specs_count": len(schema.field_specs),
        "encoder": schema.constants.get("brotato_encoder"),
        "core_revision": schema.revision,
        "state_contract_version": contract_version,
        "state_contract_sha256": contract_sha256,
    }
    if bin_info is not None:
        out["binary_build_info"] = bin_info
    return out


def select_character(
    puffer_dir: Path,
    mode: str,
    character: str,
    pool: list[str] | None,
    rotation_index: int,
    seed: int,
    weapon: str,
) -> dict[str, Any]:
    profiles = read_supported_characters(puffer_dir / "ocean" / "brotato")
    by_name = {c["name"]: c for c in profiles}
    supported = [c["name"] for c in profiles]

    active_pool = list(pool) if pool else list(supported)
    invalid = [name for name in active_pool if name not in by_name]
    if invalid:
        raise ValueError(f"unsupported character(s) {invalid}; supported={supported}")
    if not active_pool:
        raise ValueError("character pool is empty")

    if mode == "fixed":
        if character not in by_name:
            raise ValueError(f"unsupported character '{character}'; supported={supported}")
        chosen_name = character
    elif mode == "rotate":
        chosen_name = active_pool[rotation_index % len(active_pool)]
    elif mode == "random":
        rng = random.Random(seed)
        chosen_name = rng.choice(active_pool)
    else:
        raise ValueError(f"invalid character mode '{mode}'; expected fixed|rotate|random")

    profile = by_name[chosen_name]
    if weapon != "auto":
        chosen_weapon = weapon
    elif profile["weapon_slots"] == 0 or not profile["starting_weapons"]:
        chosen_weapon = "none"
    elif chosen_name == "demon" and "weapon_ghost_scepter_1" in profile["starting_weapons"]:
        chosen_weapon = "weapon_ghost_scepter"
    else:
        chosen_weapon = profile["starting_weapons"][0]

    return {
        "mode": mode,
        "character": chosen_name,
        "starting_weapon": chosen_weapon,
        "pool": active_pool,
        "supported_characters": supported,
        "rotation_index": rotation_index,
        "seed": seed,
    }


def _parse_int_field(meta: dict[str, Any], key: str) -> int | None:
    val = meta.get(key)
    if isinstance(val, bool) or val is None:
        return None
    try:
        return int(val)
    except (TypeError, ValueError):
        return None


def _quantile(sorted_vals: list[float], q: float) -> float | None:
    n = len(sorted_vals)
    if n == 0:
        return None
    if n == 1:
        return float(sorted_vals[0])
    pos = q * (n - 1)
    lo = int(math.floor(pos))
    hi = min(n - 1, lo + 1)
    frac = pos - lo
    return float(sorted_vals[lo] + frac * (sorted_vals[hi] - sorted_vals[lo]))


def is_v3_config(config_path: str) -> bool:
    return bool(_V3_NAME_RE.search(Path(str(config_path)).name.lower()))


def parse_ini_text(text: str) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    current = ""
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1].strip()
            sections.setdefault(current, {})
            continue
        if "=" not in line:
            continue
        key, val = line.split("=", 1)
        key = key.strip()
        val = val.strip()
        for marker in (" ;", "\t;", " #", "\t#"):
            idx = val.find(marker)
            if idx >= 0:
                val = val[:idx].strip()
        if len(val) >= 2 and ((val[0] == "'" and val[-1] == "'") or (val[0] == '"' and val[-1] == '"')):
            val = val[1:-1]
        sections.setdefault(current, {})[key] = val
    return sections


def load_effective_ini(puffer_dir: Path, config_path: str) -> dict[str, dict[str, str]]:
    cfg_raw = Path(config_path)
    cfg_file = cfg_raw.resolve() if cfg_raw.is_absolute() else (puffer_dir / cfg_raw).resolve()
    if not cfg_file.is_file():
        raise FileNotFoundError(f"config file not found: {cfg_file}")

    merged: dict[str, dict[str, str]] = {}
    chain = [
        puffer_dir / "config" / "default.ini",
        puffer_dir / "config" / "brotato.ini",
        cfg_file,
    ]
    seen: set[Path] = set()
    for p in chain:
        rp = p.resolve()
        if rp in seen or not rp.is_file():
            continue
        seen.add(rp)
        parsed = parse_ini_text(rp.read_text(encoding="utf-8", errors="replace"))
        for sec, kv in parsed.items():
            merged.setdefault(sec, {}).update(kv)
    return merged


def _cfg_str(ini: dict[str, dict[str, str]], section: str, key: str, fallback: str = "") -> str:
    return ini.get(section, {}).get(key, fallback).strip()


def _cfg_float(ini: dict[str, dict[str, str]], section: str, key: str, fallback: float = 0.0) -> float:
    raw = _cfg_str(ini, section, key, "")
    if not raw or raw.lower() == "none":
        return float(fallback)
    return float(raw.replace("_", ""))


def _cfg_int(ini: dict[str, dict[str, str]], section: str, key: str, fallback: int = 0) -> int:
    return int(round(_cfg_float(ini, section, key, float(fallback))))


def read_state_bytes(puffer_dir: Path) -> int:
    baseline = puffer_dir / "tests" / "accept" / "baseline" / "state_bytes.txt"
    if baseline.is_file():
        for ln in baseline.read_text(encoding="utf-8").splitlines():
            tok = ln.strip()
            if tok and not tok.startswith("#"):
                return int(tok.split()[0])
    return DEFAULT_STATE_BYTES


def resolve_effective_config(puffer_dir: Path, config_path: str) -> dict[str, Any]:
    ini = load_effective_ini(puffer_dir, config_path)
    supported = [c["name"] for c in read_supported_characters(puffer_dir / "ocean" / "brotato")]
    supported_set = set(supported)

    characters_raw = _cfg_str(ini, "env", "characters", "")
    single_char = _cfg_str(ini, "env", "character", "demon") or "demon"
    starting_weapon = _cfg_str(ini, "env", "starting_weapon", "weapon_ghost_scepter")
    starting_weapons = _cfg_str(ini, "env", "starting_weapons", "")
    roster_weighting = _cfg_str(ini, "env", "roster_weighting", "uniform")

    is_multi = bool(characters_raw)
    if not is_multi:
        roster = [single_char]
    elif characters_raw.lower() == "all":
        roster = list(supported)
    else:
        roster = [tok.strip() for tok in characters_raw.split(",") if tok.strip()]
        invalid = [name for name in roster if name not in supported_set]
        if invalid:
            raise ValueError(f"unsupported character(s) in [env] characters: {invalid}")

    single_zone = _cfg_int(ini, "env", "zone", 0)
    if single_zone < 0 or single_zone >= 3:
        single_zone = 0
    zones_raw = _cfg_str(ini, "env", "zones", "")
    if not zones_raw:
        zone_list = [single_zone]
    elif zones_raw.lower() == "all":
        zone_list = [0, 1, 2]
    else:
        zone_list = []
        for raw_tok in zones_raw.split(","):
            tok = raw_tok.strip()
            if not tok or not re.fullmatch(r"\d+", tok):
                raise ValueError(f"invalid zone token '{tok}' in [env] zones: '{zones_raw}' (expected 0..2 or 'all')")
            z = int(tok)
            if z < 0 or z >= 3:
                raise ValueError(f"zone {z} out of range 0..2 in [env] zones: '{zones_raw}'")
            zone_list.append(z)
    is_multi_zone = len(zone_list) > 1

    return {
        "config_path": config_path,
        "is_v3": is_v3_config(config_path),
        "is_multi_character": is_multi,
        "characters_raw": characters_raw,
        "roster_characters": roster,
        "character": single_char,
        "starting_weapon": starting_weapon,
        "starting_weapons": starting_weapons,
        "roster_weighting": roster_weighting,
        "zone": single_zone,
        "zones_raw": zones_raw,
        "zones": zone_list,
        "is_multi_zone": is_multi_zone,
        "seed_offset": _cfg_int(ini, "env", "seed_offset", 0),
        "difficulty": _cfg_int(ini, "env", "difficulty", 6),
        "endless": _cfg_int(ini, "env", "endless", 1),
        "action_repeat": _cfg_int(ini, "env", "action_repeat", 1),
        "shop_action_budget": _cfg_int(ini, "env", "shop_action_budget", 64),
        "shop_lock_toggle_cap": _cfg_int(ini, "env", "shop_lock_toggle_cap", 0),
        "rw_concave": _cfg_int(ini, "env", "rw_concave", 0),
        "rw_anchor_init": _cfg_int(ini, "env", "rw_anchor_init", 0),
        "rw_wave": _cfg_float(ini, "env", "rw_wave", 1.0),
        "rw_wave_drip_max": _cfg_float(ini, "env", "rw_wave_drip_max", 0.0),
        "rw_terminal_phi_cap": _cfg_float(ini, "env", "rw_terminal_phi_cap", 0.0),
        "rw_dmg_norm": _cfg_int(ini, "env", "rw_dmg_norm", 0),
        "rw_gold": _cfg_float(ini, "env", "rw_gold", 0.0),
        "checkpoint_interval": _cfg_int(ini, "base", "checkpoint_interval", 100),
        "async_enabled": _cfg_int(ini, "base", "async", 1),
        "reset_every_horizon": _cfg_int(ini, "base", "reset_every_horizon", 0),
        "total_agents": _cfg_int(ini, "vec", "total_agents", 6144),
        "num_buffers": _cfg_int(ini, "vec", "num_buffers", 1),
        "hidden_size": _cfg_int(ini, "policy", "hidden_size", 256),
        "num_layers": _cfg_int(ini, "policy", "num_layers", 2),
        "total_timesteps": _cfg_int(ini, "train", "total_timesteps", 1_000_000_000),
        "horizon": _cfg_int(ini, "train", "horizon", 128),
        "minibatch_size": _cfg_int(ini, "train", "minibatch_size", 49152),
        "gamma": _cfg_float(ini, "train", "gamma", 0.999),
        "gae_lambda": _cfg_float(ini, "train", "gae_lambda", 0.95),
        "vtrace": _cfg_int(ini, "train", "vtrace", 0),
        "learning_rate": _cfg_float(ini, "train", "learning_rate", 0.001),
        "anneal_lr": _cfg_int(ini, "train", "anneal_lr", 1),
        "min_lr_ratio": _cfg_float(ini, "train", "min_lr_ratio", 0.0),
        "ent_coef": _cfg_float(ini, "train", "ent_coef", 0.02),
        "anneal_ent_coef": _cfg_int(ini, "train", "anneal_ent_coef", 0),
        "min_ent_coef_ratio": _cfg_float(ini, "train", "min_ent_coef_ratio", 0.1),
        "menu_ent_mult": _cfg_float(ini, "train", "menu_ent_mult", 1.0),
        "clip_coef": _cfg_float(ini, "train", "clip_coef", 0.2),
        "vf_coef": _cfg_float(ini, "train", "vf_coef", 2.0),
        "vf_clip_coef": _cfg_float(ini, "train", "vf_clip_coef", 0.2),
        "max_grad_norm": _cfg_float(ini, "train", "max_grad_norm", 1.5),
    }


def estimate_vram_gib(
    total_agents: int,
    obs_size: int,
    actions: int,
    horizon: int,
    state_bytes: int,
    async_enabled: bool = True,
    bf16: bool = True,
    hidden_size: int = 256,
    num_layers: int = 2,
) -> dict[str, float]:
    # Matches brotato.cu (n * sizeof(Env)) and pufferl.cu (rollouts + train_rollouts + env IO + CUDA context).
    gib = float(1024 ** 3)
    env_struct_bytes = int(state_bytes) + 144
    env_bytes = int(total_agents) * env_struct_bytes

    prec_bytes = 2 if bf16 else 4
    per_step_bytes = (int(obs_size) + int(actions) + 4) * prec_bytes + 4
    rollout_slots = 3 if async_enabled else 2
    rollout_bytes = rollout_slots * int(horizon) * int(total_agents) * per_step_bytes
    env_io_bytes = int(total_agents) * (int(obs_size) * 4 + int(actions) + 16)
    init_state_bytes = (2 if async_enabled else 1) * int(num_layers) * int(total_agents) * int(hidden_size) * prec_bytes

    env_gib = env_bytes / gib
    rollout_gib = (rollout_bytes + env_io_bytes + init_state_bytes) / gib
    overhead_gib = 1.25
    total_gib = env_gib + rollout_gib + overhead_gib
    return {
        "env_gib": round(env_gib, 3),
        "rollout_gib": round(rollout_gib, 3),
        "overhead_gib": round(overhead_gib, 3),
        "estimated_total_gib": round(total_gib, 3),
    }


def _validate_concurrency_divisibility(
    total_agents: int,
    horizon: int,
    minibatch_size: int,
    bf16: bool = True,
) -> tuple[int, int]:
    vec_width = 8 if bf16 else 4
    if total_agents <= 0:
        raise ValueError(f"total_agents must be positive, got {total_agents}")
    if horizon <= 0:
        raise ValueError(f"horizon must be positive, got {horizon}")
    if horizon % vec_width != 0:
        raise ValueError(f"horizon ({horizon}) must be a multiple of ADV_VEC_WIDTH ({vec_width})")
    if minibatch_size <= 0 or minibatch_size % horizon != 0:
        raise ValueError(f"minibatch_size ({minibatch_size}) must be a positive multiple of horizon ({horizon})")
    if minibatch_size > total_agents * horizon:
        raise ValueError(
            f"minibatch_size ({minibatch_size}) cannot exceed total_agents * horizon ({total_agents * horizon})"
        )
    mb_segments = minibatch_size // horizon
    if total_agents % mb_segments != 0:
        raise ValueError(
            f"total_agents ({total_agents}) must be divisible by minibatch_size // horizon ({mb_segments})"
        )
    return mb_segments, total_agents // mb_segments


def _pick_auto_minibatch_size(total_agents: int, horizon: int, target_minibatches: int = 16) -> int:
    for div in range(min(target_minibatches, total_agents), 0, -1):
        if total_agents % div == 0:
            return (total_agents // div) * horizon
    return total_agents * horizon


def resolve_gpu_concurrency(
    cuda_arch: str,
    gpu_mem_mib: int,
    obs_size: int,
    actions: int,
    state_bytes: int,
    cfg_total_agents: int,
    cfg_horizon: int,
    cfg_minibatch_size: int,
    total_agents_override: int | None = None,
    horizon_override: int | None = None,
    minibatch_size_override: int | None = None,
    async_enabled: bool = True,
    bf16: bool = True,
    hidden_size: int = 256,
    num_layers: int = 2,
    strict_vram: bool = True,
) -> dict[str, Any]:
    eff_horizon = int(horizon_override) if horizon_override is not None else int(cfg_horizon)
    gpu_mem_gib = float(gpu_mem_mib) / 1024.0

    if total_agents_override is not None:
        eff_agents = int(total_agents_override)
    else:
        if cuda_arch in ("sm_80", "sm_90") and gpu_mem_mib >= 70000:
            candidates = (16384, 12288, 8192, 6144, 4096)
        elif cuda_arch in ("sm_80", "sm_90") and gpu_mem_mib >= 36000:
            candidates = (12288, 8192, 6144, 4096)
        elif gpu_mem_mib >= 22000:
            candidates = (8192, 6144, 4096)
        elif gpu_mem_mib >= 20000:
            candidates = (6144, 4096)
        else:
            candidates = (4096,)

        eff_agents = candidates[-1]
        for cand in candidates:
            est = estimate_vram_gib(
                cand, obs_size, actions, eff_horizon, state_bytes,
                async_enabled=async_enabled, bf16=bf16,
                hidden_size=hidden_size, num_layers=num_layers,
            )
            if est["estimated_total_gib"] <= gpu_mem_gib * 0.96:
                eff_agents = cand
                break

    if minibatch_size_override is not None:
        eff_mb = int(minibatch_size_override)
    elif eff_agents == int(cfg_total_agents) and eff_horizon == int(cfg_horizon):
        try:
            _validate_concurrency_divisibility(eff_agents, eff_horizon, int(cfg_minibatch_size), bf16=bf16)
            eff_mb = int(cfg_minibatch_size)
        except ValueError:
            eff_mb = _pick_auto_minibatch_size(eff_agents, eff_horizon)
    else:
        eff_mb = _pick_auto_minibatch_size(eff_agents, eff_horizon)

    mb_segments, num_minibatches = _validate_concurrency_divisibility(eff_agents, eff_horizon, eff_mb, bf16=bf16)
    vram = estimate_vram_gib(
        eff_agents, obs_size, actions, eff_horizon, state_bytes,
        async_enabled=async_enabled, bf16=bf16,
        hidden_size=hidden_size, num_layers=num_layers,
    )
    headroom = round(gpu_mem_gib - vram["estimated_total_gib"], 3)
    fits = vram["estimated_total_gib"] <= gpu_mem_gib
    if strict_vram and not fits:
        raise ValueError(
            f"estimated VRAM ({vram['estimated_total_gib']:.2f} GiB) exceeds GPU memory ({gpu_mem_gib:.2f} GiB) "
            f"for total_agents={eff_agents}, horizon={eff_horizon}, obs_size={obs_size}"
        )

    return {
        "total_agents": eff_agents,
        "horizon": eff_horizon,
        "minibatch_size": eff_mb,
        "minibatch_segments": mb_segments,
        "num_minibatches": num_minibatches,
        "gpu_mem_gib": round(gpu_mem_gib, 3),
        "vram_estimate": vram,
        "vram_headroom_gib": headroom,
        "vram_fits": fits,
    }


def build_train_overrides(
    cfg: dict[str, Any],
    overrides: dict[str, Any],
    character_mode: str | None = None,
    selected_character: str | None = None,
    selected_weapon: str | None = None,
) -> list[str]:
    args: list[str] = []
    for key, section, ini_key in _TRAIN_OVERRIDE_KEYS:
        val = overrides.get(key)
        if val is None:
            continue
        args.append(f"--{section}.{ini_key}={val}")

    if overrides.get("zone") is not None and overrides.get("zones") is None and cfg.get("is_multi_zone"):
        args.append("--env.zones=")

    mode_norm = (character_mode or "config").strip().lower()
    if mode_norm != "config":
        if not selected_character:
            raise ValueError(f"selected_character is required when character_mode='{mode_norm}'")
        args.append(f"--env.character={selected_character}")
        if selected_weapon:
            args.append(f"--env.starting_weapon={selected_weapon}")
        if cfg.get("is_multi_character"):
            args.append("--env.characters=")
    return args


def resolve_eval_plan(
    cfg: dict[str, Any],
    eval_characters: str | None,
    eval_seeds: int | None,
    eval_action_mode: str | Sequence[str],
    eval_danger: int | None,
    eval_endless: bool | None,
    eval_zone: int | None,
    selected_character: str | None = None,
) -> dict[str, Any]:
    raw_chars = "" if eval_characters is None else str(eval_characters).strip()
    if not raw_chars or raw_chars.lower() == "auto":
        if cfg.get("is_multi_character"):
            eff_chars = str(cfg.get("characters_raw") or "all")
        else:
            eff_chars = str(selected_character or cfg.get("character") or "demon")
    else:
        eff_chars = raw_chars

    is_multi_eval = eff_chars.lower() == "all" or "," in eff_chars
    eff_seeds = int(eval_seeds) if eval_seeds is not None else (8 if is_multi_eval else 16)
    if eff_seeds <= 0:
        raise ValueError(f"eval_seeds must be positive, got {eff_seeds}")

    if isinstance(eval_action_mode, str):
        modes = [m.strip().lower() for m in eval_action_mode.split(",") if m.strip()]
    else:
        modes = [str(m).strip().lower() for m in eval_action_mode if str(m).strip()]
    if not modes:
        raise ValueError("eval_action_mode must specify at least one mode (argmax|sample)")
    for m in modes:
        if m not in ("argmax", "sample"):
            raise ValueError(f"unsupported eval_action_mode '{m}'; expected argmax|sample")

    eff_danger = int(eval_danger) if eval_danger is not None else int(cfg.get("difficulty", 6))
    eff_endless = bool(eval_endless) if eval_endless is not None else bool(cfg.get("endless", 1))
    eff_zone = int(eval_zone) if eval_zone is not None else int(cfg.get("zone", 0))

    return {
        "characters": eff_chars,
        "is_multi_eval": is_multi_eval,
        "seeds": eff_seeds,
        "action_modes": modes,
        "danger": eff_danger,
        "endless": eff_endless,
        "zone": eff_zone,
    }


def format_eval_ranked_table(report: dict[str, Any], sort_by: str = "mean_wave") -> str:
    rows = list(report.get("summary") or [])
    valid_key = sort_by or "mean_wave"
    rows.sort(
        key=lambda r: (
            r.get(valid_key) is not None,
            float(r.get(valid_key) or -1e9),
            str(r.get("character_name", "")),
        ),
        reverse=True,
    )
    overall = report.get("overall") or {}
    cfg = report.get("config") or {}
    lines = [
        f"按角色排序表 (sort_by={valid_key}, mode={cfg.get('action_mode', '-')}, "
        f"action_repeat={cfg.get('action_repeat', '-')}, "
        f"shop_budget={cfg.get('shop_action_budget', '-')}, "
        f"lock_cap={cfg.get('shop_lock_toggle_cap', '-')}, "
        f"chars={overall.get('characters', len(rows))}, "
        f"macro_mean_wave={overall.get('macro_mean_wave')}, "
        f"pooled_p50={overall.get('pooled_median_wave')}, "
        f"pooled_p90={overall.get('pooled_p90_wave')}, "
        f"max={overall.get('max_wave')})",
        "| # | 角色 | 起始武器 | 有效/总局 | 平均波次 | 中位波次 | p90 波次 | 最大波次 | 平均存活(s) | 通关率 |",
        "| ---: | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for rank, r in enumerate(rows, start=1):
        wr = r.get("win_rate")
        wr_s = f"{float(wr) * 100.0:.1f}%" if isinstance(wr, (int, float)) and math.isfinite(float(wr)) else "-"
        mean_w = f"{r['mean_wave']:.2f}" if r.get("mean_wave") is not None else "-"
        med_w = f"{r['median_wave']:.2f}" if r.get("median_wave") is not None else "-"
        p90_w = f"{r['p90_wave']:.2f}" if r.get("p90_wave") is not None else "-"
        max_w = f"{r['max_wave']:.0f}" if r.get("max_wave") is not None else "-"
        surv = f"{r['mean_survival_s']:.2f}" if r.get("mean_survival_s") is not None else "-"
        lines.append(
            f"| {rank} | {r.get('character_name', '-')} | {r.get('weapon_id') or 'none'} | "
            f"{r.get('episodes_usable', '-')}/{r.get('episodes_total', '-')} | "
            f"{mean_w} | {med_w} | {p90_w} | {max_w} | {surv} | {wr_s} |"
        )
    return "\n".join(lines) + "\n"


def _try_finite_float(raw: Any) -> float | None:
    if raw is None:
        return None
    s = str(raw).strip()
    if not s:
        return None
    try:
        v = float(s)
    except ValueError:
        return None
    return v if math.isfinite(v) else None


def _summarize_optional_series(vals: list[float], digits: int = 6) -> tuple[float | None, float | None, float | None]:
    if not vals:
        return None, None, None
    return (
        round(sum(vals) / len(vals), digits),
        round(max(vals), digits),
        round(vals[-1], digits),
    )


def summarize_chars_csv(chars_csv_path: Path, expected_characters: int = 74) -> dict[str, Any]:
    data_lines: list[str] = []
    with chars_csv_path.open("r", encoding="utf-8", newline="") as f:
        for raw_line in f:
            stripped = raw_line.strip()
            if not stripped or stripped.startswith("#"):
                continue
            data_lines.append(raw_line)
    rows = list(csv.DictReader(data_lines))
    per_char: dict[str, dict[str, Any]] = {}
    for row in rows:
        name = (row.get("character") or "").strip()
        if not name:
            continue
        entry = per_char.setdefault(
            name,
            {
                "character": name,
                "episodes": 0,
                "wave1_episodes": 0,
                "perf_wave1": None,
                "weight": None,
                "last_epoch": None,
                "last_agent_steps": None,
            },
        )
        ep = _try_finite_float(row.get("episodes"))
        if ep is not None:
            entry["episodes"] += int(round(ep))
        w1 = _try_finite_float(row.get("wave1_episodes"))
        if w1 is not None:
            entry["wave1_episodes"] += int(round(w1))
        pw1 = _try_finite_float(row.get("perf_wave1"))
        if pw1 is not None:
            entry["perf_wave1"] = round(pw1, 4)
        wt = _try_finite_float(row.get("weight"))
        if wt is not None:
            entry["weight"] = round(wt, 6)
        ep_no = _try_finite_float(row.get("epoch"))
        if ep_no is not None:
            entry["last_epoch"] = int(round(ep_no))
        st = _try_finite_float(row.get("agent_steps"))
        if st is not None:
            entry["last_agent_steps"] = int(round(st))

    with_perf = [e for e in per_char.values() if e["perf_wave1"] is not None]
    with_perf_asc = sorted(with_perf, key=lambda e: (float(e["perf_wave1"]), e["character"]))
    with_perf_desc = sorted(with_perf, key=lambda e: (-float(e["perf_wave1"]), e["character"]))
    vals = [float(e["perf_wave1"]) for e in with_perf_asc]

    def _public_char(e: dict[str, Any]) -> dict[str, Any]:
        return {
            "character": e["character"],
            "perf_wave1": e["perf_wave1"],
            "wave1_episodes": e["wave1_episodes"],
            "episodes": e["episodes"],
            "weight": e["weight"],
        }

    covered = len(with_perf)
    with_episodes = sum(1 for e in per_char.values() if e["episodes"] > 0)
    med = _quantile(vals, 0.50)
    p10 = _quantile(vals, 0.10)
    return {
        "rows": len(rows),
        "expected_characters": int(expected_characters),
        "characters_logged": len(per_char),
        "characters_with_episodes": with_episodes,
        "characters_covered": covered,
        "coverage_ratio": round(covered / expected_characters, 4) if expected_characters > 0 else 0.0,
        "perf_wave1_mean": round(sum(vals) / len(vals), 4) if vals else None,
        "perf_wave1_median": round(med, 4) if med is not None else None,
        "perf_wave1_p10": round(p10, 4) if p10 is not None else None,
        "perf_wave1_min": round(vals[0], 4) if vals else None,
        "perf_wave1_max": round(vals[-1], 4) if vals else None,
        "bottom5": [_public_char(e) for e in with_perf_asc[:5]],
        "top5": [_public_char(e) for e in with_perf_desc[:5]],
    }


def verify_checkpoint(
    puffer_dir: Path,
    ckpt_path: Path,
    bin_obs_size: int | None = None,
    bin_actions: int | None = None,
    bin_num_atns: int | None = None,
    expected_layout_hash: str | None = None,
    require_state: bool = False,
) -> dict[str, Any]:
    if not ckpt_path.is_file() or ckpt_path.stat().st_size <= 0:
        raise RuntimeError(f"checkpoint file missing or empty: {ckpt_path}")
    if require_state:
        state_path = Path(str(ckpt_path) + ".state")
        if not state_path.is_file() or state_path.stat().st_size <= 0:
            raise RuntimeError(f"checkpoint state sidecar missing or empty: {state_path}")

    layout = read_layout(puffer_dir)
    meta_path = Path(str(ckpt_path) + ".meta.json")
    if not meta_path.is_file():
        raise RuntimeError(
            f"checkpoint metadata missing: {meta_path}; cannot verify layout_hash={layout['layout_hash']}"
        )
    try:
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise RuntimeError(f"checkpoint metadata is invalid JSON: {meta_path}: {exc}") from exc
    if not isinstance(meta, dict):
        raise RuntimeError(f"checkpoint metadata must be a JSON object: {meta_path}")

    errors: list[str] = []
    schema_obs = int(layout["obs_size"])
    schema_actions = int(layout["actions"])
    target_obs = int(bin_obs_size) if bin_obs_size is not None else schema_obs
    target_actions = int(bin_actions) if bin_actions is not None else schema_actions
    target_hash = expected_layout_hash if expected_layout_hash else str(layout["layout_hash"])

    if bin_obs_size is not None and int(bin_obs_size) != schema_obs:
        errors.append(f"binary obs_size={bin_obs_size} != schema obs_size={schema_obs}")
    if bin_actions is not None and int(bin_actions) != schema_actions:
        errors.append(f"binary actions={bin_actions} != schema actions={schema_actions}")
    if expected_layout_hash:
        exp_ok, _ = check_layout_hash_compatible(
            expected_layout_hash,
            target_obs,
            target_actions,
            str(layout["layout_hash"]),
            schema_obs,
            schema_actions,
        )
        if not exp_ok:
            errors.append(
                f"expected layout_hash={expected_layout_hash} != schema layout_hash={layout['layout_hash']}"
            )

    meta_obs = _parse_int_field(meta, "obs_size")
    if meta_obs != target_obs:
        errors.append(f"obs_size ckpt={meta.get('obs_size')} != current={target_obs}")
    meta_actions = _parse_int_field(meta, "actions")
    if meta_actions != target_actions:
        errors.append(f"actions ckpt={meta.get('actions')} != current={target_actions}")
    if bin_num_atns is not None and "num_atns" in meta:
        meta_num_atns = _parse_int_field(meta, "num_atns")
        if meta_num_atns != int(bin_num_atns):
            errors.append(f"num_atns ckpt={meta.get('num_atns')} != current={bin_num_atns}")

    meta_hash = meta.get("layout_hash")
    hash_ok, hash_mode = check_layout_hash_compatible(
        meta_hash,
        meta_obs,
        meta_actions,
        target_hash,
        target_obs,
        target_actions,
    )
    if not hash_ok:
        errors.append(
            f"layout_hash ckpt={meta_hash} (commit={meta.get('base_commit')}) "
            f"!= current={target_hash} (commit={layout['base_commit']})"
        )
    if errors:
        raise RuntimeError("checkpoint layout mismatch: " + "; ".join(errors))
    return {
        "ok": True,
        "checkpoint": str(ckpt_path),
        "meta": meta,
        "current_obs_size": target_obs,
        "current_actions": target_actions,
        "current_layout_hash": target_hash,
        "layout_hash_match_mode": hash_mode,
    }


def _sample_points(points: list[dict[str, float]], max_points: int) -> list[dict[str, float]]:
    if len(points) <= max_points:
        return points
    if max_points <= 1:
        return [points[-1]]
    out: list[dict[str, float]] = []
    last_idx = len(points) - 1
    for i in range(max_points):
        idx = round(i * last_idx / (max_points - 1))
        out.append(points[idx])
    return out


def read_metrics_csv(csv_path: Path) -> tuple[list[dict[str, str]], list[dict[str, Any]]]:
    data_lines: list[str] = []
    resume_points: list[dict[str, Any]] = []
    with csv_path.open("r", encoding="utf-8", newline="") as f:
        for line_no, raw_line in enumerate(f, start=1):
            stripped = raw_line.strip()
            if not stripped:
                continue
            if stripped.startswith("#"):
                body = stripped.lstrip("#").strip()
                if body.startswith("resume"):
                    entry: dict[str, Any] = {"line": line_no, "raw": stripped}
                    for part in body.split(",")[1:]:
                        if "=" not in part:
                            continue
                        k, v = part.split("=", 1)
                        k = k.strip()
                        v = v.strip()
                        if k in ("agent_steps", "epoch"):
                            try:
                                entry[k] = int(v)
                            except ValueError:
                                entry[k] = v
                        else:
                            entry[k] = v
                    resume_points.append(entry)
                continue
            data_lines.append(raw_line)
    rows = list(csv.DictReader(data_lines))
    return rows, resume_points


def build_smoke_report(
    puffer_dir: Path,
    csv_path: Path,
    run_id: str,
    gpu_name: str,
    cuda_arch: str,
    config_path: str,
    character: str,
    starting_weapon: str,
    difficulty: int,
    endless: int,
    max_curve_points: int,
    prev_report_path: Path | None,
    resumed_from: str = "",
    chars_csv_path: Path | None = None,
) -> dict[str, Any]:
    layout = read_layout(puffer_dir)
    rows, resume_points = read_metrics_csv(csv_path)
    if not rows:
        raise RuntimeError(f"metrics csv is empty: {csv_path}")

    non_finite_records: list[dict[str, Any]] = []
    reward_anomalies: list[dict[str, Any]] = []
    steps: list[float] = []
    sps_vals: list[float] = []
    vram_vals: list[float] = []
    perf_curve: list[dict[str, float]] = []
    ret_vals: list[float] = []
    sps_decisions_vals: list[float] = []
    sps_frames_vals: list[float] = []
    shop_budget_hit_vals: list[float] = []
    rew_gold_vals: list[float] = []
    rw_clamp_loss_vals: list[float] = []
    rw_clamp_frac_vals: list[float] = []

    for idx, r in enumerate(rows):
        for k, v in r.items():
            if k is None or v is None or not str(v).strip():
                continue
            val = float(v)
            if not math.isfinite(val):
                non_finite_records.append({"row": idx, "step": r.get("agent_steps"), "field": k, "value": v})
        step = float(r["agent_steps"])
        sps = float(r["sps"])
        vram = float(r["vram_used_gb"])
        env_n = float(r.get("env_n", 0))
        perf = float(r["perf"])
        ep_ret = float(r["episode_return"])
        steps.append(step)
        if sps > 0:
            sps_vals.append(sps)
        vram_vals.append(vram)

        v_sd = _try_finite_float(r.get("sps_decisions"))
        if v_sd is not None and v_sd > 0:
            sps_decisions_vals.append(v_sd)
        v_sf = _try_finite_float(r.get("sps_frames"))
        if v_sf is not None and v_sf > 0:
            sps_frames_vals.append(v_sf)
        v_hit = _try_finite_float(r.get("shop_budget_hit_rate"))
        if v_hit is not None:
            shop_budget_hit_vals.append(v_hit)
        v_gold = _try_finite_float(r.get("rew_gold"))
        if v_gold is not None:
            rew_gold_vals.append(v_gold)
        v_closs = _try_finite_float(r.get("rw_clamp_loss"))
        if v_closs is not None:
            rw_clamp_loss_vals.append(v_closs)
        v_cfrac = _try_finite_float(r.get("rw_clamp_frac"))
        if v_cfrac is not None:
            rw_clamp_frac_vals.append(v_cfrac)

        if env_n > 0:
            perf_curve.append({"step": step, "perf": round(perf, 4), "episode_return": round(ep_ret, 4)})
            ret_vals.append(ep_ret)
            if abs(ep_ret) > 1e6 or perf < 0 or perf > 10000:
                reward_anomalies.append(
                    {"row": idx, "step": step, "perf": perf, "episode_return": ep_ret, "reason": "out_of_range"}
                )

    step_drops = sum(1 for i in range(1, len(steps)) if steps[i] < steps[i - 1])
    perf_first = perf_curve[0]["perf"] if perf_curve else None
    perf_last = perf_curve[-1]["perf"] if perf_curve else None
    perf_max = max((p["perf"] for p in perf_curve), default=None)

    sd_mean, sd_max, sd_last = _summarize_optional_series(sps_decisions_vals, digits=2)
    sf_mean, sf_max, sf_last = _summarize_optional_series(sps_frames_vals, digits=2)
    hit_mean, hit_max, hit_last = _summarize_optional_series(shop_budget_hit_vals, digits=6)
    gold_mean, gold_max, gold_last = _summarize_optional_series(rew_gold_vals, digits=6)
    closs_mean, closs_max, closs_last = _summarize_optional_series(rw_clamp_loss_vals, digits=6)
    cfrac_mean, cfrac_max, cfrac_last = _summarize_optional_series(rw_clamp_frac_vals, digits=6)

    v3_cfg = is_v3_config(config_path)
    clamp_warn = bool(v3_cfg and closs_max is not None and closs_max > V3_CLAMP_LOSS_WARN_THRESHOLD)
    clamp_warn_msg = (
        f"[WARN] v3 配置 ({config_path}) 检测到 [-1, 1] 奖励截断异常: "
        f"rw_clamp_loss_max={closs_max:.6f}, rw_clamp_loss_last={closs_last:.6f}, "
        f"rw_clamp_frac_max={cfrac_max if cfrac_max is not None else 0.0:.6f} "
        f"(阈值 > {V3_CLAMP_LOSS_WARN_THRESHOLD})"
        if clamp_warn
        else None
    )

    multi_char_summary: dict[str, Any] | None = None
    if chars_csv_path is not None and chars_csv_path.is_file() and chars_csv_path.stat().st_size > 0:
        parsed_chars = summarize_chars_csv(chars_csv_path, expected_characters=int(layout["characters_count"]))
        is_multi_hint = (
            character.strip().lower() in ("all", "all74")
            or "," in character
            or "all74" in Path(config_path).name.lower()
            or parsed_chars["characters_logged"] > 1
        )
        if is_multi_hint:
            multi_char_summary = parsed_chars

    report: dict[str, Any] = {
        "schema_version": 2,
        "run_id": run_id,
        "base_commit": layout["base_commit"],
        "obs_size": layout["obs_size"],
        "actions": layout["actions"],
        "layout_hash": layout["layout_hash"],
        "state_contract_version": layout["state_contract_version"],
        "state_contract_sha256": layout["state_contract_sha256"],
        "gpu_name": gpu_name,
        "cuda_arch": cuda_arch,
        "config_path": config_path,
        "is_v3_config": v3_cfg,
        "character": character,
        "starting_weapon": starting_weapon,
        "difficulty": difficulty,
        "endless": endless,
        "resumed_from_checkpoint": resumed_from if resumed_from else None,
        "resume_count": len(resume_points),
        "resume_points": resume_points,
        "rows": len(rows),
        "start_step": int(steps[0]),
        "end_step": int(steps[-1]),
        "step_monotonic": step_drops == 0,
        "uptime_sec": round(float(rows[-1]["uptime"]), 2),
        "sps_mean": round(sum(sps_vals) / len(sps_vals), 2) if sps_vals else 0.0,
        "sps_max": round(max(sps_vals), 2) if sps_vals else 0.0,
        "sps_decisions_mean": sd_mean,
        "sps_decisions_max": sd_max,
        "sps_decisions_last": sd_last,
        "sps_frames_mean": sf_mean,
        "sps_frames_max": sf_max,
        "sps_frames_last": sf_last,
        "shop_budget_hit_rate_mean": hit_mean,
        "shop_budget_hit_rate_max": hit_max,
        "shop_budget_hit_rate_last": hit_last,
        "rew_gold_mean": gold_mean,
        "rew_gold_max": gold_max,
        "rew_gold_last": gold_last,
        "rw_clamp_loss_mean": closs_mean,
        "rw_clamp_loss_max": closs_max,
        "rw_clamp_loss_last": closs_last,
        "rw_clamp_frac_mean": cfrac_mean,
        "rw_clamp_frac_max": cfrac_max,
        "rw_clamp_frac_last": cfrac_last,
        "rw_clamp_warning": clamp_warn,
        "rw_clamp_warning_message": clamp_warn_msg,
        "multi_character_summary": multi_char_summary,
        "vram_peak_gb": round(max(vram_vals), 3) if vram_vals else 0.0,
        "vram_total_gb": round(float(rows[-1]["vram_total_gb"]), 3),
        "perf_first": perf_first,
        "perf_last": perf_last,
        "perf_max": perf_max,
        "perf_curve": _sample_points(perf_curve, max_curve_points),
        "has_nan_or_inf": len(non_finite_records) > 0,
        "nan_or_inf_count": len(non_finite_records),
        "nan_or_inf_samples": non_finite_records[:10],
        "has_reward_anomaly": len(reward_anomalies) > 0,
        "reward_anomaly_samples": reward_anomalies[:10],
    }

    if prev_report_path and prev_report_path.is_file():
        prev = json.loads(prev_report_path.read_text(encoding="utf-8"))
        report["comparison_vs_prev"] = {
            "prev_commit": prev.get("base_commit"),
            "prev_run_id": prev.get("run_id"),
            "layout_hash_changed": prev.get("layout_hash") != report["layout_hash"],
            "sps_mean_delta": round(report["sps_mean"] - float(prev.get("sps_mean", 0.0)), 2),
            "vram_peak_gb_delta": round(report["vram_peak_gb"] - float(prev.get("vram_peak_gb", 0.0)), 3),
            "perf_last_delta": (
                round(report["perf_last"] - float(prev["perf_last"]), 4)
                if report["perf_last"] is not None and prev.get("perf_last") is not None
                else None
            ),
        }
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description="Brotato training layout, character, and smoke report utility")
    parser.add_argument("--puffer-dir", default=None)
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_layout = sub.add_parser("layout", help="Print live obs/action layout metadata and supported characters")
    p_layout.add_argument("--bin-path", default="")

    p_binfo = sub.add_parser("build-info", help="Compute deterministic git_commit, build_inputs_hash, and layout_hash")
    p_binfo.add_argument("--shell", action="store_true")
    p_binfo.add_argument("--bin-path", default="")

    p_vbin = sub.add_parser("verify-binary", help="Verify binary embedded build_inputs_hash and layout_hash against source tree")
    p_vbin.add_argument("--bin-path", required=True)

    p_char = sub.add_parser("select-character", help="Select character and starting weapon from supported list")
    p_char.add_argument("--mode", choices=("fixed", "rotate", "random"), required=True)
    p_char.add_argument("--character", required=True)
    p_char.add_argument("--pool", default="")
    p_char.add_argument("--rotation-index", type=int, required=True)
    p_char.add_argument("--seed", type=int, required=True)
    p_char.add_argument("--weapon", required=True)

    p_ver = sub.add_parser("verify-checkpoint", help="Verify checkpoint metadata against live layout")
    p_ver.add_argument("--checkpoint", required=True)
    p_ver.add_argument("--bin-obs-size", type=int, default=None)
    p_ver.add_argument("--bin-actions", type=int, default=None)
    p_ver.add_argument("--bin-num-atns", type=int, default=None)
    p_ver.add_argument("--expected-layout-hash", default=None)
    p_ver.add_argument("--require-state", action="store_true")

    p_smoke = sub.add_parser("smoke-report", help="Generate smoke JSON report from metrics CSV")
    p_smoke.add_argument("--csv", required=True)
    p_smoke.add_argument("--chars-csv", default="")
    p_smoke.add_argument("--out", required=True)
    p_smoke.add_argument("--run-id", required=True)
    p_smoke.add_argument("--gpu-name", required=True)
    p_smoke.add_argument("--cuda-arch", required=True)
    p_smoke.add_argument("--config-path", required=True)
    p_smoke.add_argument("--character", required=True)
    p_smoke.add_argument("--starting-weapon", required=True)
    p_smoke.add_argument("--difficulty", type=int, required=True)
    p_smoke.add_argument("--endless", type=int, required=True)
    p_smoke.add_argument("--max-curve-points", type=int, default=20)
    p_smoke.add_argument("--prev", default="")
    p_smoke.add_argument("--resumed-from", default="")

    p_cfg = sub.add_parser("inspect-config", help="Resolve effective merged INI configuration")
    p_cfg.add_argument("--config-path", required=True)

    args = parser.parse_args()
    puffer_dir = _puffer_root(args.puffer_dir)

    if args.cmd == "layout":
        bp = Path(args.bin_path) if args.bin_path else None
        print(json.dumps(read_layout(puffer_dir, bin_path=bp), indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "build-info":
        bp = Path(args.bin_path) if args.bin_path else None
        layout = read_layout(puffer_dir, bin_path=bp)
        info = {
            "git_commit": str(layout["base_commit"]),
            "build_inputs_hash": str(layout["build_inputs_hash"]),
            "layout_hash": str(layout["layout_hash"]),
            "obs_size": int(layout["obs_size"]),
            "actions": int(layout["actions"]),
            "num_atns": int(layout["num_atns"]),
        }
        if args.shell:
            for k, env_k in (
                ("git_commit", "PUFFER_GIT_COMMIT"),
                ("build_inputs_hash", "PUFFER_BUILD_INPUTS_HASH"),
                ("layout_hash", "PUFFER_LAYOUT_HASH"),
            ):
                val = str(info[k]).replace("'", "'\"'\"'")
                print(f"{env_k}='{val}'")
        else:
            print(json.dumps(info, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "verify-binary":
        res = verify_binary_matches_source(puffer_dir, Path(args.bin_path))
        print(json.dumps(res, indent=2, ensure_ascii=False))
        return 0 if res["matches"] else 1

    if args.cmd == "inspect-config":
        print(json.dumps(resolve_effective_config(puffer_dir, args.config_path), indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "select-character":
        pool = [x.strip() for x in args.pool.split(",") if x.strip()] if args.pool else None
        out = select_character(
            puffer_dir,
            args.mode,
            args.character,
            pool,
            args.rotation_index,
            args.seed,
            args.weapon,
        )
        print(json.dumps(out, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "verify-checkpoint":
        out = verify_checkpoint(
            puffer_dir,
            Path(args.checkpoint),
            bin_obs_size=args.bin_obs_size,
            bin_actions=args.bin_actions,
            bin_num_atns=args.bin_num_atns,
            expected_layout_hash=args.expected_layout_hash,
            require_state=args.require_state,
        )
        print(json.dumps(out, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "smoke-report":
        prev = Path(args.prev) if args.prev else None
        chars_csv = Path(args.chars_csv) if args.chars_csv else None
        report = build_smoke_report(
            puffer_dir=puffer_dir,
            csv_path=Path(args.csv),
            run_id=args.run_id,
            gpu_name=args.gpu_name,
            cuda_arch=args.cuda_arch,
            config_path=args.config_path,
            character=args.character,
            starting_weapon=args.starting_weapon,
            difficulty=args.difficulty,
            endless=args.endless,
            max_curve_points=args.max_curve_points,
            prev_report_path=prev,
            resumed_from=args.resumed_from,
            chars_csv_path=chars_csv,
        )
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(json.dumps(report, indent=2, ensure_ascii=False))
        if report.get("rw_clamp_warning") and report.get("rw_clamp_warning_message"):
            banner = "=" * 72
            print(f"\n{banner}\n{report['rw_clamp_warning_message']}\n{banner}", file=sys.stderr)
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
