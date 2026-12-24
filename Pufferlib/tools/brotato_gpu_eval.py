#!/usr/bin/env python3
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile
import time
from typing import Any
import uuid

PUFFER_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = PUFFER_ROOT / "tools"
BRIDGE_DIR = PUFFER_ROOT / "ocean" / "brotato" / "bridge"
POLICY_DIR = PUFFER_ROOT / "ocean" / "brotato" / "policy"

for _p in (str(TOOLS_DIR), str(BRIDGE_DIR), str(POLICY_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import brotato_policy_io  # noqa: E402
import brotato_train_meta  # noqa: E402
import eval_game  # noqa: E402
import eval_policy_table  # noqa: E402
import export_policy  # noqa: E402

EVAL_TABLE_SCHEMA_VERSION = 1
DEFAULT_CONFIG_PATH = "config/brotato_d6_endless.ini"
_STEP_RE = re.compile(r"(\d+)\.bin$")
_GPU_SUMMARY_RE = re.compile(
    r"BROTATO_GPU_EVAL\s+tasks=(\d+)\s+total_steps=(\d+)\s+wall_s=([0-9.eE+-]+)\s+steps_per_second=([0-9.eE+-]+)"
)


def _atomic_write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.parent / f".{path.name}.tmp.{os.getpid()}.{uuid.uuid4().hex[:8]}"
    try:
        tmp.write_text(text, encoding="utf-8")
        os.replace(tmp, path)
    except BaseException:
        tmp.unlink(missing_ok=True)
        raise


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


def _parse_eval_config(config_path: Path) -> tuple[int, int, int]:
    repeat = 1
    hidden = 0
    layers = 0
    if not config_path.is_file():
        return hidden, layers, repeat
    section = ""
    for raw in config_path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip().lower()
            continue
        if section not in ("policy", "env") or "=" not in line:
            continue
        k, v = [x.strip() for x in line.split("=", 1)]
        for marker in (" ;", "\t;", " #", "\t#"):
            idx = v.find(marker)
            if idx >= 0:
                v = v[:idx].strip()
        if section == "env":
            if k == "action_repeat":
                repeat = int(v)
            continue
        if k == "hidden_size":
            hidden = int(float(v))
        elif k == "num_layers":
            layers = int(float(v))
    return hidden, layers, repeat


def resolve_checkpoint_path(ckpt_or_dir: Path) -> Path:
    if ckpt_or_dir.is_file():
        return ckpt_or_dir
    if ckpt_or_dir.is_dir():
        candidates: list[tuple[int, str, Path]] = []
        for entry in ckpt_or_dir.glob("*.bin"):
            name = entry.name
            if name.startswith(".") or ".tmp." in name or name.endswith(".tmp"):
                continue
            m = _STEP_RE.search(name)
            step = int(m.group(1)) if m else -1
            candidates.append((step, name, entry))
        if not candidates:
            raise RuntimeError(f"no finalized .bin checkpoints found in {ckpt_or_dir}")
        candidates.sort(key=lambda item: (item[0], item[1]))
        return candidates[-1][2]
    raise RuntimeError(f"checkpoint path not found: {ckpt_or_dir}")


def resolve_checkpoint_info(
    puffer_dir: Path,
    ckpt_path: Path,
    config_path: Path,
    hidden_override: int | None,
    layers_override: int | None,
    run_id_override: str,
    step_override: str,
    verify_layout: bool,
    bin_path: Path | None,
) -> dict[str, Any]:
    layout = brotato_train_meta.read_layout(puffer_dir)
    if bin_path is not None:
        if not bin_path.is_file():
            raise RuntimeError(f"GPU eval binary not found: {bin_path}")
        bin_layout = brotato_policy_io.read_binary_layout(bin_path, puffer_dir)
        if bin_layout["obs_size"] != int(layout["obs_size"]):
            raise RuntimeError(
                f"binary obs_size mismatch: binary={bin_layout['obs_size']} != schema={layout['obs_size']}"
            )
        if bin_layout["actions"] != int(layout["actions"]):
            raise RuntimeError(
                f"binary actions mismatch: binary={bin_layout['actions']} != schema={layout['actions']}"
            )

    meta_path = Path(str(ckpt_path) + ".meta.json")
    ckpt_meta: dict[str, Any] = {}
    if meta_path.is_file():
        if verify_layout:
            verified = brotato_train_meta.verify_checkpoint(
                puffer_dir=puffer_dir,
                ckpt_path=ckpt_path,
                bin_obs_size=int(layout["obs_size"]),
                bin_actions=int(layout["actions"]),
                bin_num_atns=int(layout["num_atns"]),
                expected_layout_hash=str(layout["layout_hash"]),
                require_state=False,
            )
            ckpt_meta = verified["meta"]
        else:
            ckpt_meta = json.loads(meta_path.read_text(encoding="utf-8"))
    elif verify_layout:
        raise RuntimeError(
            f"checkpoint metadata missing: {meta_path} (pass --no-verify-layout to evaluate a bare .bin)"
        )

    ini_hidden, ini_layers, ini_repeat = _parse_eval_config(config_path)
    hidden = (
        int(hidden_override)
        if hidden_override is not None
        else int(ckpt_meta.get("hidden_size") or ini_hidden)
    )
    layers = (
        int(layers_override)
        if layers_override is not None
        else int(ckpt_meta.get("num_layers") or ini_layers)
    )
    if hidden <= 0 or layers <= 0:
        raise RuntimeError(
            f"unable to determine policy hidden_size/num_layers (hidden={hidden}, layers={layers})"
        )

    obs_size = int(layout["obs_size"])
    actions = int(layout["actions"])
    core_schema = export_policy.read_core_schema(core_dir=puffer_dir / "ocean" / "brotato")
    weight_layout = export_policy.build_layout(
        obs_size, hidden, layers, actions, False,
        encoder_cfg=core_schema.constants.get("brotato_encoder"),
    )
    expected_bytes = export_policy.trainer_checkpoint_floats(weight_layout) * 4
    actual_bytes = ckpt_path.stat().st_size
    if actual_bytes != expected_bytes:
        raise RuntimeError(
            f"checkpoint size mismatch for {ckpt_path}: expected {expected_bytes} bytes "
            f"(obs={obs_size}, hidden={hidden}, layers={layers}, actions={actions}), got {actual_bytes} bytes"
        )

    run_id = run_id_override or str(ckpt_meta.get("run_id") or ckpt_path.parent.name or "eval")
    world_size = max(1, int(ckpt_meta.get("world_size") or 1))
    meta_agent_steps: int | None = None
    if ckpt_meta.get("agent_steps") is not None:
        meta_agent_steps = int(ckpt_meta["agent_steps"])
    elif ckpt_meta.get("global_step") is not None:
        meta_agent_steps = int(ckpt_meta["global_step"]) * world_size

    if step_override:
        step = step_override
    elif meta_agent_steps is not None:
        step = str(meta_agent_steps)
    elif ckpt_path.stem.isdigit():
        step = str(int(ckpt_path.stem))
    else:
        step = ckpt_path.stem

    return {
        "path": str(ckpt_path),
        "name": ckpt_path.name,
        "meta_path": str(meta_path) if meta_path.is_file() else None,
        "run_id": run_id,
        "step": step,
        "world_size": world_size,
        "agent_steps": meta_agent_steps,
        "base_commit": str(ckpt_meta.get("base_commit") or layout["base_commit"]),
        "eval_commit": str(layout["base_commit"]),
        "layout_hash": str(layout["layout_hash"]),
        "obs_size": obs_size,
        "actions": actions,
        "action_repeat": int(ckpt_meta.get("action_repeat", ini_repeat)),
        "hidden_size": hidden,
        "num_layers": layers,
        "binary_verified": bin_path is not None,
        "shop_lock_toggle_cap": export_policy.resolve_shop_lock_toggle_cap(ckpt_meta, config_path),
        "shop_action_budget": export_policy.resolve_shop_action_budget(ckpt_meta, config_path),
    }


def _normalize_episode_row(
    entry: dict[str, Any],
    seed: int,
    raw: dict[str, Any],
) -> dict[str, Any]:
    ticks = int(raw.get("ticks", 0) or 0)
    waves_reached = int(raw.get("waves_reached", 0) or 0)
    wave_end = int(raw.get("wave_end", waves_reached) or 0)
    endless_wave = int(raw.get("endless_wave", waves_reached) or 0)
    truncated = bool(raw.get("truncated", False)) or (raw.get("reason") == "tick_budget")
    return {
        "seed": int(seed),
        "character": str(entry["character_id"]),
        "character_name": str(entry["character_name"]),
        "character_index": int(entry["character_index"]),
        "weapon": str(entry["weapon_id"]),
        "weapon_index": int(entry["sim_weapon"]),
        "waves_reached": waves_reached,
        "wave_end": wave_end,
        "endless_wave": endless_wave,
        "won": bool(raw.get("won", False)),
        "kills": int(raw.get("kills", 0) or 0),
        "ticks": ticks,
        "survival_s": round(ticks / 60.0, 6),
        "steps": int(raw.get("steps", 0) or 0),
        "truncated": truncated,
        "status": str(raw.get("status", "ok")),
        "failure": raw.get("failure"),
    }


def run_gpu_episodes(
    puffer_dir: Path,
    bin_path: Path,
    ckpt_info: dict[str, Any],
    config_path: Path,
    roster: list[dict[str, Any]],
    seeds: list[int],
    zone: int,
    danger: int,
    endless: bool,
    max_seconds: int,
    action_mode: str,
    batch_size: int,
    audio_rng: int,
    particles_rng: int,
) -> tuple[dict[str, list[dict[str, Any]]], dict[str, Any]]:
    max_steps = int(max_seconds) * 60
    tasks_meta: list[tuple[dict[str, Any], int]] = []
    for entry in roster:
        for seed in seeds:
            tasks_meta.append((entry, int(seed)))

    with tempfile.TemporaryDirectory(prefix="bt_gpu_eval_") as td:
        tmp = Path(td)
        tasks_tsv = tmp / "tasks.tsv"
        out_jsonl = tmp / "results.jsonl"
        lines = [
            f"{entry['character_index']}\t{entry['sim_weapon']}\t{seed}\n"
            for entry, seed in tasks_meta
        ]
        tasks_tsv.write_text("".join(lines), encoding="utf-8")

        cmd = [
            str(bin_path),
            "eval-table",
            str(ckpt_info["path"]),
            f"--config={config_path}",
            f"--shop-action-budget={ckpt_info['shop_action_budget']}",
            f"--shop-lock-toggle-cap={ckpt_info['shop_lock_toggle_cap']}",
            f"--tasks={tasks_tsv}",
            f"--out={out_jsonl}",
            f"--action-mode={action_mode}",
            f"--action-repeat={ckpt_info['action_repeat']}",
            f"--danger={danger}",
            f"--endless={1 if endless else 0}",
            f"--zone={zone}",
            f"--max-steps={max_steps}",
            f"--batch-size={batch_size}",
            f"--hidden={ckpt_info['hidden_size']}",
            f"--layers={ckpt_info['num_layers']}",
            f"--audio-rng={audio_rng}",
            f"--particles-rng={particles_rng}",
        ]
        t0 = time.monotonic()
        res = subprocess.run(
            cmd,
            cwd=str(puffer_dir),
            capture_output=True,
            text=True,
            check=False,
        )
        wall_s = time.monotonic() - t0
        if res.returncode != 0:
            raise RuntimeError(
                f"GPU eval binary failed (rc={res.returncode}):\n"
                f"cmd: {' '.join(cmd)}\nstdout:\n{res.stdout}\nstderr:\n{res.stderr}"
            )
        if not out_jsonl.is_file():
            raise RuntimeError(f"GPU eval binary did not write output file {out_jsonl}")

        raw_rows = [
            json.loads(ln)
            for ln in out_jsonl.read_text(encoding="utf-8").splitlines()
            if ln.strip()
        ]
        if len(raw_rows) != len(tasks_meta):
            raise RuntimeError(
                f"GPU eval result count mismatch: expected {len(tasks_meta)}, got {len(raw_rows)}"
            )

    by_char: dict[str, list[dict[str, Any]]] = {e["character_id"]: [] for e in roster}
    total_steps = 0
    for row in raw_rows:
        idx = int(row["task_index"])
        entry, seed = tasks_meta[idx]
        norm = _normalize_episode_row(entry, seed, row)
        by_char[entry["character_id"]].append(norm)
        total_steps += int(norm["steps"])

    for rows in by_char.values():
        rows.sort(key=lambda r: int(r["seed"]))

    reported_wall = wall_s
    reported_sps = (total_steps / wall_s) if wall_s > 1e-6 else 0.0
    m = _GPU_SUMMARY_RE.search(res.stderr)
    if m:
        reported_wall = float(m.group(3))
        reported_sps = float(m.group(4))

    timing = {
        "wall_s": round(reported_wall, 4),
        "total_steps": int(total_steps),
        "steps_per_second": round(reported_sps, 1),
    }
    return by_char, timing


def run_cpu_episodes(
    puffer_dir: Path,
    ckpt_info: dict[str, Any],
    roster: list[dict[str, Any]],
    seeds: list[int],
    zone: int,
    danger: int,
    endless: bool,
    max_seconds: int,
    action_mode: str,
    sim_workers: int,
    run_root: Path,
    quiet: bool,
) -> tuple[dict[str, list[dict[str, Any]]], dict[str, Any]]:
    run_root.mkdir(parents=True, exist_ok=True)
    binary = eval_game.build_sim_driver(run_root, quiet=quiet)

    with tempfile.TemporaryDirectory(prefix="bt_cpu_eval_") as td:
        tmp = Path(td)
        policy_path = tmp / "policy.json"
        artifact = export_policy.export(
            checkpoint_path=str(ckpt_info["path"]),
            output_path=str(policy_path),
            obs_size=int(ckpt_info["obs_size"]),
            hidden=int(ckpt_info["hidden_size"]),
            layers=int(ckpt_info["num_layers"]),
            actions=int(ckpt_info["actions"]),
            continuous=False,
            overwrite=True,
            core_dir=puffer_dir / "ocean" / "brotato",
            train_revision=str(ckpt_info["base_commit"]),
            shop_action_budget=ckpt_info["shop_action_budget"],
            shop_lock_toggle_cap=ckpt_info["shop_lock_toggle_cap"],
        )
        weights, dims = eval_game.write_policy_weights(artifact, tmp)

        t0 = time.monotonic()
        raw_by_char = eval_policy_table.run_sim_table(
            binary=binary,
            weights=weights,
            dims=dims,
            artifact=artifact,
            roster=roster,
            seeds=seeds,
            zone=zone,
            danger=danger,
            endless=endless,
            start_wave=1,
            max_seconds=max_seconds,
            action_mode=action_mode,
            workers=sim_workers,
            action_repeat=ckpt_info["action_repeat"],
            order_hurts=True,
        )
        wall_s = time.monotonic() - t0

    by_char: dict[str, list[dict[str, Any]]] = {}
    total_steps = 0
    for entry in roster:
        cid = entry["character_id"]
        norm_rows: list[dict[str, Any]] = []
        for row in raw_by_char[cid]:
            norm = _normalize_episode_row(entry, int(row["seed"]), row)
            norm_rows.append(norm)
            total_steps += int(norm["steps"])
        norm_rows.sort(key=lambda r: int(r["seed"]))
        by_char[cid] = norm_rows

    timing = {
        "wall_s": round(wall_s, 4),
        "total_steps": int(total_steps),
        "steps_per_second": round((total_steps / wall_s) if wall_s > 1e-6 else 0.0, 1),
    }
    return by_char, timing


def summarize_character_episodes(entry: dict[str, Any], rows: list[dict[str, Any]]) -> dict[str, Any]:
    usable = [r for r in rows if r["status"] in ("ok", "bridge_warn")]
    waves = sorted(float(r["waves_reached"]) for r in usable)
    survivals = sorted(float(r["survival_s"]) for r in usable)
    kills = [float(r["kills"]) for r in usable if r.get("kills") is not None]
    wins = sum(1 for r in usable if r.get("won"))
    truncated = sum(1 for r in usable if r.get("truncated"))

    p50_wave = _quantile(waves, 0.50)
    p90_wave = _quantile(waves, 0.90)
    p50_surv = _quantile(survivals, 0.50)
    p90_surv = _quantile(survivals, 0.90)

    return {
        "character_id": entry["character_id"],
        "character_name": entry["character_name"],
        "character_index": int(entry["character_index"]),
        "weapon_id": entry["weapon_id"],
        "episodes_total": len(rows),
        "episodes_usable": len(usable),
        "mean_wave": round(statistics.fmean(waves), 2) if waves else None,
        "median_wave": round(p50_wave, 2) if p50_wave is not None else None,
        "p90_wave": round(p90_wave, 2) if p90_wave is not None else None,
        "min_wave": round(waves[0], 2) if waves else None,
        "max_wave": round(waves[-1], 2) if waves else None,
        "mean_survival_s": round(statistics.fmean(survivals), 2) if survivals else None,
        "median_survival_s": round(p50_surv, 2) if p50_surv is not None else None,
        "p90_survival_s": round(p90_surv, 2) if p90_surv is not None else None,
        "win_rate": round(wins / len(usable), 4) if usable else None,
        "mean_kills": round(statistics.fmean(kills), 1) if kills else None,
        "truncated_count": int(truncated),
        "failures": [
            {"seed": r["seed"], "status": r["status"], "failure": r.get("failure")}
            for r in rows
            if r["status"] not in ("ok", "bridge_warn")
        ],
    }


def summarize_overall(summary_rows: list[dict[str, Any]], by_char: dict[str, list[dict[str, Any]]]) -> dict[str, Any]:
    valid_means = [r["mean_wave"] for r in summary_rows if r["mean_wave"] is not None]
    valid_medians = [r["median_wave"] for r in summary_rows if r["median_wave"] is not None]
    valid_p90s = [r["p90_wave"] for r in summary_rows if r["p90_wave"] is not None]
    valid_surv = [r["mean_survival_s"] for r in summary_rows if r["mean_survival_s"] is not None]
    valid_wins = [r["win_rate"] for r in summary_rows if r["win_rate"] is not None]

    all_waves = sorted(
        float(ep["waves_reached"])
        for rows in by_char.values()
        for ep in rows
        if ep["status"] in ("ok", "bridge_warn")
    )
    all_surv = sorted(
        float(ep["survival_s"])
        for rows in by_char.values()
        for ep in rows
        if ep["status"] in ("ok", "bridge_warn")
    )

    pooled_med = _quantile(all_waves, 0.50)
    pooled_p90 = _quantile(all_waves, 0.90)
    return {
        "characters": len(summary_rows),
        "episodes_total": sum(r["episodes_total"] for r in summary_rows),
        "episodes_usable": sum(r["episodes_usable"] for r in summary_rows),
        "macro_mean_wave": round(statistics.fmean(valid_means), 2) if valid_means else None,
        "macro_median_wave": round(statistics.fmean(valid_medians), 2) if valid_medians else None,
        "macro_p90_wave": round(statistics.fmean(valid_p90s), 2) if valid_p90s else None,
        "pooled_median_wave": round(pooled_med, 2) if pooled_med is not None else None,
        "pooled_p90_wave": round(pooled_p90, 2) if pooled_p90 is not None else None,
        "max_wave": round(all_waves[-1], 2) if all_waves else None,
        "macro_mean_survival_s": round(statistics.fmean(valid_surv), 2) if valid_surv else None,
        "pooled_mean_survival_s": round(statistics.fmean(all_surv), 2) if all_surv else None,
        "macro_win_rate": round(statistics.fmean(valid_wins), 4) if valid_wins else None,
    }


def compare_episode_tables(
    gpu_by_char: dict[str, list[dict[str, Any]]],
    cpu_by_char: dict[str, list[dict[str, Any]]],
) -> dict[str, Any]:
    fields = ("status", "waves_reached", "steps", "ticks", "kills", "won", "truncated")
    mismatches: list[dict[str, Any]] = []
    total_compared = 0

    all_chars = sorted(set(gpu_by_char.keys()) | set(cpu_by_char.keys()))
    for cid in all_chars:
        g_map = {int(r["seed"]): r for r in gpu_by_char.get(cid, [])}
        c_map = {int(r["seed"]): r for r in cpu_by_char.get(cid, [])}
        for seed in sorted(set(g_map.keys()) | set(c_map.keys())):
            total_compared += 1
            g = g_map.get(seed)
            c = c_map.get(seed)
            if g is None or c is None:
                mismatches.append(
                    {"character": cid, "seed": seed, "reason": "missing_episode", "gpu": g, "cpu": c}
                )
                continue
            diffs = {}
            for k in fields:
                gv = g.get(k)
                cv = c.get(k)
                if k == "truncated":
                    gv = bool(gv) or (g.get("reason") == "tick_budget")
                    cv = bool(cv) or (c.get("reason") == "tick_budget")
                elif k == "won":
                    gv = bool(gv)
                    cv = bool(cv)
                if gv != cv:
                    diffs[k] = {"gpu": gv, "cpu": cv}
            if diffs:
                mismatches.append({"character": cid, "seed": seed, "diffs": diffs})

    return {
        "exact_match": len(mismatches) == 0 and total_compared > 0,
        "episodes_compared": total_compared,
        "episodes_matched": total_compared - len(mismatches),
        "mismatches": mismatches,
    }


def _fmt_num(val: float | None, fmt_str: str) -> str:
    if val is None or (isinstance(val, float) and not math.isfinite(val)):
        return "-"
    return fmt_str % val


def render_markdown_table(report: dict[str, Any]) -> str:
    ckpt = report["checkpoint"]
    cfg = report["config"]
    timing = report["timing"]
    overall = report["overall"]

    lines = [
        "# GPU 批量策略评估表",
        "",
        f"- Run：`{ckpt['run_id']}`，Step：`{ckpt['step']}`，Checkpoint：`{ckpt['name']}`",
        f"- 网络：`obs={ckpt['obs_size']}`，`actions={ckpt['actions']}`，`hidden={ckpt['hidden_size']}`，`layers={ckpt['num_layers']}`，`layout_hash={ckpt['layout_hash'][:12]}`",
        f"- 规则：危险 {cfg['danger']}，{'无尽' if cfg['endless'] else '战役'}，区域 {cfg['zone']}，起始波次 {cfg['start_wave']}（局面池关闭，课程关闭），动作模式 `{cfg['action_mode']}`，战斗动作重复 {cfg['action_repeat']} 帧，每角色 {len(cfg['seeds'])} 局，后端 `{report['backend']}`",
        f"- 耗时：{timing['wall_s']:.2f} s（决策 {timing['total_steps']} 步，游戏 {timing['total_frames']} 帧，{timing['steps_per_second']:.1f} 决策步/秒，{timing['frames_per_second']:.1f} 游戏帧/秒）",
        "",
        "## 按角色评估结果",
        "",
        "| 角色 | 起始武器 | 有效/总局 | 平均波次 | 中位波次 | p90 波次 | 最大波次 | 平均存活(s) | 通关率(>=21波) | 平均击杀 |",
        "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for row in report["summary"]:
        win_s = _fmt_num(row["win_rate"] * 100.0 if row["win_rate"] is not None else None, "%.1f%%")
        lines.append(
            f"| {row['character_name']} | {row['weapon_id'] or 'none'} | "
            f"{row['episodes_usable']}/{row['episodes_total']} | "
            f"{_fmt_num(row['mean_wave'], '%.2f')} | {_fmt_num(row['median_wave'], '%.2f')} | "
            f"{_fmt_num(row['p90_wave'], '%.2f')} | {_fmt_num(row['max_wave'], '%.0f')} | "
            f"{_fmt_num(row['mean_survival_s'], '%.2f')} | {win_s} | {_fmt_num(row['mean_kills'], '%.1f')} |"
        )

    lines += [
        "",
        "## 汇总指标",
        "",
        f"- 角色数：{overall['characters']}，有效局数：{overall['episodes_usable']}/{overall['episodes_total']}",
        f"- 角色宏平均到达波次：{_fmt_num(overall['macro_mean_wave'], '%.2f')}，"
        f"中位到达波次（宏/全量）：{_fmt_num(overall['macro_median_wave'], '%.2f')} / {_fmt_num(overall['pooled_median_wave'], '%.2f')}，"
        f"p90（宏/全量）：{_fmt_num(overall['macro_p90_wave'], '%.2f')} / {_fmt_num(overall['pooled_p90_wave'], '%.2f')}，"
        f"最大到达波次：{_fmt_num(overall['max_wave'], '%.0f')}",
        f"- 平均存活时间（宏/全量）：{_fmt_num(overall['macro_mean_survival_s'], '%.2f')} s / {_fmt_num(overall['pooled_mean_survival_s'], '%.2f')} s，"
        f"宏平均通关率：{_fmt_num(overall['macro_win_rate'] * 100.0 if overall['macro_win_rate'] is not None else None, '%.2f%%')}",
    ]

    parity = report.get("cpu_parity")
    if isinstance(parity, dict):
        lines += [
            "",
            "## GPU vs CPU 逐局一致性校验",
            "",
            f"- 逐局一致：{'是' if parity['exact_match'] else '否'}（{parity['episodes_matched']}/{parity['episodes_compared']} 局完全一致）",
        ]

    return "\n".join(lines) + "\n"


def write_eval_outputs(
    report: dict[str, Any],
    md_text: str,
    evals_root: Path | None,
    out_dir: Path | None,
    json_path: Path | None,
    md_path: Path | None,
    update_latest: bool,
) -> dict[str, str]:
    written: dict[str, str] = {}
    json_text = json.dumps(report, indent=2, ensure_ascii=False) + "\n"

    target_dir: Path | None = None
    if evals_root is not None:
        run_id = str(report["checkpoint"]["run_id"])
        step = str(report["checkpoint"]["step"])
        target_dir = evals_root / run_id / step
    elif out_dir is not None:
        target_dir = out_dir

    if target_dir is not None:
        p_json = target_dir / "eval_table.json"
        p_md = target_dir / "eval_table.md"
        _atomic_write_text(p_json, json_text)
        _atomic_write_text(p_md, md_text)
        written["eval_dir"] = str(target_dir)
        written["json_path"] = str(p_json)
        written["markdown_path"] = str(p_md)

        if evals_root is not None and update_latest:
            run_id = str(report["checkpoint"]["run_id"])
            step = str(report["checkpoint"]["step"])
            latest_payload = {
                "schema_version": EVAL_TABLE_SCHEMA_VERSION,
                "run_id": run_id,
                "step": step,
                "evaluated_at": report["evaluated_at"],
                "backend": report["backend"],
                "checkpoint_name": report["checkpoint"]["name"],
                "layout_hash": report["checkpoint"]["layout_hash"],
                "danger": report["config"]["danger"],
                "endless": report["config"]["endless"],
                "action_mode": report["config"]["action_mode"],
                "characters": report["overall"]["characters"],
                "seeds_per_character": len(report["config"]["seeds"]),
                "macro_mean_wave": report["overall"]["macro_mean_wave"],
                "pooled_median_wave": report["overall"]["pooled_median_wave"],
                "pooled_p90_wave": report["overall"]["pooled_p90_wave"],
                "max_wave": report["overall"]["max_wave"],
                "macro_mean_survival_s": report["overall"]["macro_mean_survival_s"],
                "eval_json_rel": f"{step}/eval_table.json",
                "eval_md_rel": f"{step}/eval_table.md",
            }
            latest_path = evals_root / run_id / "latest.json"
            _atomic_write_text(latest_path, json.dumps(latest_payload, indent=2, ensure_ascii=False) + "\n")
            written["latest_path"] = str(latest_path)

    if json_path is not None:
        _atomic_write_text(json_path, json_text)
        written["json_path"] = str(json_path)
    if md_path is not None:
        _atomic_write_text(md_path, md_text)
        written["markdown_path"] = str(md_path)
    return written


def evaluate_checkpoint(
    puffer_dir: Path,
    checkpoint: Path,
    backend: str,
    bin_path: Path,
    config_path: Path,
    characters: str,
    weapons: str,
    seeds_count: int,
    seed_start: int,
    seed_list: str,
    action_mode: str,
    danger: int,
    endless: bool,
    zone: int,
    max_seconds: int,
    batch_size: int,
    sim_workers: int,
    hidden: int | None,
    layers: int | None,
    run_id: str,
    step: str,
    verify_layout: bool,
    compare_cpu: bool,
    cpu_run_root: Path,
    quiet: bool,
    action_repeat: int | None = None,
    shop_lock_toggle_cap: int | None = None,
) -> tuple[dict[str, Any], str]:
    if backend not in ("gpu", "cpu"):
        raise ValueError(f"unsupported backend '{backend}'; expected gpu|cpu")

    ckpt_path = resolve_checkpoint_path(checkpoint)
    ckpt_info = resolve_checkpoint_info(
        puffer_dir=puffer_dir,
        ckpt_path=ckpt_path,
        config_path=config_path,
        hidden_override=hidden,
        layers_override=layers,
        run_id_override=run_id,
        step_override=step,
        verify_layout=verify_layout,
        bin_path=bin_path if backend == "gpu" else None,
    )

    if shop_lock_toggle_cap is not None:
        ckpt_info["shop_lock_toggle_cap"] = shop_lock_toggle_cap
    repeat = ckpt_info["action_repeat"] if action_repeat is None else action_repeat
    if not 1 <= repeat <= 2**31 - 1:
        raise ValueError("action_repeat must be a positive integer")
    roster = eval_policy_table.resolve_roster(puffer_dir, characters, weapons)
    seeds = eval_policy_table.resolve_seeds(seeds_count, seed_start, seed_list)

    if backend == "gpu":
        episodes_by_char, timing = run_gpu_episodes(
            puffer_dir=puffer_dir,
            bin_path=bin_path,
            ckpt_info={**ckpt_info, "action_repeat": repeat},
            config_path=config_path,
            roster=roster,
            seeds=seeds,
            zone=zone,
            danger=danger,
            endless=endless,
            max_seconds=max_seconds,
            action_mode=action_mode,
            batch_size=batch_size,
            audio_rng=0,
            particles_rng=0,
        )
    else:
        episodes_by_char, timing = run_cpu_episodes(
            puffer_dir=puffer_dir,
            ckpt_info={**ckpt_info, "action_repeat": repeat},
            roster=roster,
            seeds=seeds,
            zone=zone,
            danger=danger,
            endless=endless,
            max_seconds=max_seconds,
            action_mode=action_mode,
            sim_workers=sim_workers,
            run_root=cpu_run_root,
            quiet=quiet,
        )

    parity: dict[str, Any] | None = None
    if compare_cpu and backend == "gpu":
        cpu_episodes, cpu_timing = run_cpu_episodes(
            puffer_dir=puffer_dir,
            ckpt_info={**ckpt_info, "action_repeat": repeat},
            roster=roster,
            seeds=seeds,
            zone=zone,
            danger=danger,
            endless=endless,
            max_seconds=max_seconds,
            action_mode=action_mode,
            sim_workers=sim_workers,
            run_root=cpu_run_root,
            quiet=quiet,
        )
        parity = compare_episode_tables(episodes_by_char, cpu_episodes)
        parity["cpu_timing"] = cpu_timing

    summary_rows = [
        summarize_character_episodes(entry, episodes_by_char[entry["character_id"]])
        for entry in roster
    ]
    overall = summarize_overall(summary_rows, episodes_by_char)

    total_frames = sum(ep["ticks"] for rows in episodes_by_char.values() for ep in rows)
    timing["total_frames"] = total_frames
    timing["frames_per_second"] = round(total_frames / timing["wall_s"], 1) if timing["wall_s"] else 0.0
    report: dict[str, Any] = {
        "schema_version": EVAL_TABLE_SCHEMA_VERSION,
        "backend": backend,
        "evaluated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "checkpoint": ckpt_info,
        "config": {
            "danger": int(danger),
            "endless": bool(endless),
            "zone": int(zone),
            "start_wave": 1,
            "snapshot_pool_disabled": True,
            "shop_action_budget": ckpt_info["shop_action_budget"],
            "shop_lock_toggle_cap": ckpt_info["shop_lock_toggle_cap"],
            "curriculum_disabled": True,
            "action_mode": action_mode,
            "action_repeat": repeat,
            "order_hurts": True,
            "max_seconds": int(max_seconds),
            "seeds": seeds,
            "batch_size": int(batch_size),
            "audio_rng": 0,
            "particles_rng": 0,
        },
        "timing": timing,
        "overall": overall,
        "summary": summary_rows,
        "episodes": episodes_by_char,
    }
    if parity is not None:
        report["cpu_parity"] = parity

    md_text = render_markdown_table(report)
    return report, md_text


def _default_cpu_run_root() -> Path:
    if sys.platform.startswith("linux"):
        return Path("/mnt/e/brotato-work/tmp/eval_gpu_cpu_ref")
    return Path(r"E:\brotato-work\tmp\eval_gpu_cpu_ref")


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Batched GPU/CPU checkpoint evaluation across Brotato characters from wave 1 (snapshot pool & curriculum disabled)."
    )
    p.add_argument("--puffer-dir", default=str(PUFFER_ROOT))
    p.add_argument("--checkpoint", required=True, help="Checkpoint .bin file or directory containing .bin checkpoints")
    p.add_argument("--backend", choices=("gpu", "cpu"), default="gpu")
    p.add_argument("--bin-path", default="", help="Path to GPU puffer_brotato binary (default: <puffer-dir>/puffer_brotato)")
    p.add_argument("--config", default=DEFAULT_CONFIG_PATH, help="Base ini config for default policy dimensions")
    p.add_argument("--characters", default="all", help="Comma-separated characters or 'all' (all 74 characters)")
    p.add_argument("--weapons", default="", help="Optional comma-separated starting weapons (default: auto per character)")
    p.add_argument("--seeds", type=int, default=5, help="Episodes (seeds) per character")
    p.add_argument("--seed-start", type=int, default=1, help="Starting seed when --seed-list is omitted")
    p.add_argument("--seed-list", default="", help="Explicit comma-separated seed list")
    p.add_argument("--action-mode", choices=("sample", "argmax"), default="sample")
    p.add_argument("--danger", type=int, choices=range(7), default=6)
    p.add_argument("--endless", action=argparse.BooleanOptionalAction, default=True)
    p.add_argument("--zone", type=int, choices=range(3), default=0)
    p.add_argument("--max-seconds", type=int, default=1800)
    p.add_argument("--batch-size", type=int, default=1024)
    p.add_argument("--sim-workers", type=int, default=min(os.cpu_count() or 4, 8))
    p.add_argument("--hidden", type=int, default=None)
    p.add_argument("--layers", type=int, default=None)
    p.add_argument("--run-id", default="")
    p.add_argument("--shop-lock-toggle-cap", type=int, choices=range(4))
    p.add_argument("--action-repeat", type=int, help="Override checkpoint or config combat action repeat")
    p.add_argument("--step", default="")
    p.add_argument("--verify-layout", action=argparse.BooleanOptionalAction, default=True)
    p.add_argument("--compare-cpu", action="store_true", help="Also run CPU eval_policy_table path and assert episode-by-episode equality")
    p.add_argument("--cpu-run-root", default=str(_default_cpu_run_root()))
    p.add_argument("--evals-root", default="", help="Write artifacts to <evals-root>/<run_id>/<step>/ and update latest.json")
    p.add_argument("--out-dir", default="", help="Write eval_table.json and eval_table.md into this directory")
    p.add_argument("--json", default="", help="Explicit JSON output path")
    p.add_argument("--markdown", default="", help="Explicit Markdown output path")
    p.add_argument("--update-latest", action=argparse.BooleanOptionalAction, default=True)
    p.add_argument("--quiet", action="store_true")
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    puffer_dir = Path(args.puffer_dir).resolve()
    bin_path = Path(args.bin_path).resolve() if args.bin_path else (puffer_dir / "puffer_brotato")
    cfg_raw = Path(args.config)
    config_path = cfg_raw.resolve() if cfg_raw.is_absolute() else (puffer_dir / cfg_raw).resolve()

    report, md_text = evaluate_checkpoint(
        puffer_dir=puffer_dir,
        checkpoint=Path(args.checkpoint).resolve(),
        backend=args.backend,
        bin_path=bin_path,
        config_path=config_path,
        characters=args.characters,
        weapons=args.weapons,
        seeds_count=args.seeds,
        seed_start=args.seed_start,
        seed_list=args.seed_list,
        action_mode=args.action_mode,
        danger=args.danger,
        endless=bool(args.endless),
        zone=args.zone,
        max_seconds=args.max_seconds,
        batch_size=args.batch_size,
        sim_workers=args.sim_workers,
        hidden=args.hidden,
        layers=args.layers,
        run_id=args.run_id,
        step=args.step,
        action_repeat=args.action_repeat,
        shop_lock_toggle_cap=args.shop_lock_toggle_cap,
        verify_layout=bool(args.verify_layout),
        compare_cpu=bool(args.compare_cpu),
        cpu_run_root=Path(args.cpu_run_root).resolve(),
        quiet=bool(args.quiet),
    )

    written = write_eval_outputs(
        report=report,
        md_text=md_text,
        evals_root=Path(args.evals_root).resolve() if args.evals_root else None,
        out_dir=Path(args.out_dir).resolve() if args.out_dir else None,
        json_path=Path(args.json).resolve() if args.json else None,
        md_path=Path(args.markdown).resolve() if args.markdown else None,
        update_latest=bool(args.update_latest),
    )

    if not args.quiet:
        print(md_text, end="")
        if written:
            print(f"\n[eval] outputs: {json.dumps(written, ensure_ascii=False)}")

    parity = report.get("cpu_parity")
    if isinstance(parity, dict) and not parity.get("exact_match"):
        print(
            f"brotato_gpu_eval: GPU vs CPU mismatch ({parity['episodes_matched']}/{parity['episodes_compared']})",
            file=sys.stderr,
        )
        return 3

    bad = any(
        ep["status"] not in ("ok", "bridge_warn")
        for rows in report["episodes"].values()
        for ep in rows
    )
    return 1 if bad else 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (RuntimeError, ValueError, eval_game.EvalError, export_policy.ExportError) as exc:
        print(f"brotato_gpu_eval: {exc}", file=sys.stderr)
        raise SystemExit(2)
