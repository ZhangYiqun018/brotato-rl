#!/usr/bin/env python3
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import math
import random
import re
import subprocess
import sys
from pathlib import Path
from typing import Any


V7_STRUCTURAL_LAYOUT_HASH = "1b1c35998b58375a4f5bae5089c25811f8ded1e9f2748283a3f9a69624c9db8f"
V8_STRUCTURAL_LAYOUT_HASH = "05fff4189455f74010c5de87b8c59f6581c9f51d5478cdf43d8f5fdcb3f532b8"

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
    res = subprocess.run(
        ["git", "rev-parse", "HEAD"],
        cwd=str(repo_dir),
        capture_output=True,
        text=True,
        check=False,
    )
    if res.returncode != 0:
        return "unknown"
    return res.stdout.strip()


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


def read_layout(puffer_dir: Path) -> dict[str, Any]:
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

    characters = read_supported_characters(core_dir)
    return {
        "base_commit": _git_commit(puffer_dir),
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

    report: dict[str, Any] = {
        "schema_version": 1,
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

    sub.add_parser("layout", help="Print live obs/action layout metadata and supported characters")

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

    args = parser.parse_args()
    puffer_dir = _puffer_root(args.puffer_dir)

    if args.cmd == "layout":
        print(json.dumps(read_layout(puffer_dir), indent=2, ensure_ascii=False))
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
        )
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(json.dumps(report, indent=2, ensure_ascii=False))
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
