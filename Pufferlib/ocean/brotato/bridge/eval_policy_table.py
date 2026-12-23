#!/usr/bin/env python3
from __future__ import annotations

import argparse
import concurrent.futures
import json
import math
import os
from pathlib import Path
import re
import statistics
import sys
from types import SimpleNamespace
from typing import Any

BRIDGE_DIR = Path(__file__).resolve().parent
PUFFER_ROOT = BRIDGE_DIR.parents[2]
TOOLS_DIR = PUFFER_ROOT / "tools"

for _p in (str(BRIDGE_DIR), str(TOOLS_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import brotato_policy_io  # noqa: E402
import brotato_train_meta  # noqa: E402
import eval_game  # noqa: E402

WAVE_GAP_LIMIT = 0.15


def _default_run_root() -> Path:
    if sys.platform.startswith("linux"):
        return Path("/mnt/e/brotato-work/tmp/eval_policy_table")
    return Path(r"E:\brotato-work\tmp\eval_policy_table")


def _load_weapon_index_map(core_dir: Path) -> dict[str, int]:
    header = (core_dir / "brotato_weapons.h").read_text(encoding="utf-8", errors="replace")
    pat = re.compile(r"^#define\s+BT_WEAPON_IDX_([A-Z0-9_]+)\s+(\d+)\b")
    out: dict[str, int] = {}
    for line in header.splitlines():
        m = pat.match(line.strip())
        if m:
            out[m.group(1).lower()] = int(m.group(2))
    return out


def _resolve_weapon_for_character(
    profile: dict[str, Any],
    weapon_token: str,
    weapon_map: dict[str, int],
) -> tuple[str, int]:
    tok = weapon_token.strip().lower()
    if tok in ("none", "-"):
        return "", eval_game.BT_WEAPON_NONE

    legal_starts: list[str] = list(profile["starting_weapons"])
    if not tok or tok == "auto":
        if profile["weapon_slots"] == 0 or not legal_starts:
            return "", eval_game.BT_WEAPON_NONE
        if profile["name"] == "demon" and "weapon_ghost_scepter_1" in legal_starts:
            chosen = "weapon_ghost_scepter_1"
        else:
            chosen = legal_starts[0]
    else:
        if profile["weapon_slots"] == 0 or not legal_starts:
            raise eval_game.EvalError(
                f"character '{profile['id']}' cannot equip starting weapon '{weapon_token}' "
                f"(weapon_slots={profile['weapon_slots']})"
            )
        if tok in legal_starts:
            chosen = tok
        else:
            # 优先在角色合法起始武器池内按武器族匹配，确保 T2+ 角色（如 knight/dwarf/king/sailor）
            # 传入 weapon_sword / weapon_fist 时解析为对应的合法高阶版本而非回退到 _1。
            stem_matches = [w for w in legal_starts if w.rsplit("_", 1)[0] == tok]
            if stem_matches:
                chosen = stem_matches[0]
            elif tok in weapon_map or f"{tok}_1" in weapon_map:
                raise eval_game.EvalError(
                    f"starting weapon '{weapon_token}' is not legal for {profile['id']}"
                )
            else:
                raise eval_game.EvalError(f"unknown starting weapon '{weapon_token}' for {profile['id']}")

    if chosen in weapon_map:
        return chosen, weapon_map[chosen]
    raise eval_game.EvalError(f"unknown starting weapon '{chosen}' for {profile['id']}")


def resolve_roster(
    puffer_dir: Path,
    characters_arg: str,
    weapons_arg: str,
) -> list[dict[str, Any]]:
    core_dir = puffer_dir / "ocean" / "brotato"
    profiles = brotato_train_meta.read_supported_characters(core_dir)
    by_id = {p["id"]: p for p in profiles}
    by_name = {p["name"]: p for p in profiles}
    weapon_map = _load_weapon_index_map(core_dir)

    raw_chars = characters_arg.strip()
    if not raw_chars:
        raise eval_game.EvalError("--characters must not be empty")
    if raw_chars.lower() == "all":
        selected_profiles = list(profiles)
    else:
        selected_profiles = []
        seen: set[str] = set()
        for tok in raw_chars.split(","):
            key = tok.strip().lower()
            if not key:
                continue
            prof = by_id.get(key) or by_name.get(key)
            if prof is None:
                raise eval_game.EvalError(f"unknown character '{tok.strip()}'")
            if prof["id"] in seen:
                continue
            seen.add(prof["id"])
            selected_profiles.append(prof)
    if not selected_profiles:
        raise eval_game.EvalError("no valid characters resolved from --characters")

    raw_weapons = [w.strip() for w in weapons_arg.split(",") if w.strip()] if weapons_arg.strip() else []
    roster: list[dict[str, Any]] = []
    for idx, prof in enumerate(selected_profiles):
        w_tok = raw_weapons[idx % len(raw_weapons)] if raw_weapons else "auto"
        weapon_id, sim_weapon = _resolve_weapon_for_character(prof, w_tok, weapon_map)
        roster.append(
            {
                "character_id": prof["id"],
                "character_name": prof["name"],
                "character_index": int(prof["index"]),
                "weapon_id": weapon_id,
                "sim_weapon": int(sim_weapon),
            }
        )
    return roster


def resolve_seeds(seeds_count: int, seed_start: int, seed_list: str) -> list[int]:
    if seed_list.strip():
        return eval_game.parse_seeds(seed_list)
    if seeds_count < 1:
        raise eval_game.EvalError("--seeds must be >= 1")
    return [seed_start + i for i in range(seeds_count)]


def _sim_worker(task: dict[str, Any]) -> dict[str, Any]:
    row = eval_game.run_sim_episode(
        binary=Path(task["binary"]),
        seed=int(task["seed"]),
        character=int(task["character_index"]),
        weapon=int(task["sim_weapon"]),
        zone=int(task["zone"]),
        shop_steps=1,
        shop_action_budget=task["shop_action_budget"],
        shop_lock_toggle_cap=task["shop_lock_toggle_cap"],
        policy=None,
        script=eval_game.ScriptPolicy(),
        max_steps=int(task["max_steps"]),
        wall_timeout=int(task["wall_timeout"]),
        danger=int(task["danger"]),
        endless=bool(task["endless"]),
        weights=Path(task["weights"]),
        dims=tuple(task["dims"]),
        gate_spec=str(task["gate_spec"]),
        print_every=int(task["print_every"]),
        obs_every=0,
        bot=None,
        bonus_hp=0.0,
        mask_spec=task["mask_spec"],
        mask_conditionals=str(task["mask_conditionals"]),
        masked_logit=float(task["masked_logit"]),
        mask_rules=task["mask_rules"],
        mask_selectors=str(task["mask_selectors"]),
        mask_phase_field=int(task["mask_phase_field"]),
        audio_rng=0,
        start_wave=int(task["start_wave"]),
        particles_rng=0,
        invulnerable=0,
        action_stream=None,
        action_mode=str(task["action_mode"]),
        action_repeat=int(task["action_repeat"]),
        order_hurts=task["order_hurts"],
    )
    row["character"] = str(task["character_id"])
    row["character_name"] = str(task["character_name"])
    row["weapon"] = str(task["weapon_id"])
    return row


def run_sim_table(
    binary: Path,
    weights: Path,
    dims: tuple[int, int, int, int],
    artifact: dict[str, Any],
    roster: list[dict[str, Any]],
    seeds: list[int],
    zone: int,
    danger: int,
    endless: bool,
    start_wave: int,
    max_seconds: int,
    action_mode: str,
    workers: int,
    action_repeat: int = 1,
    order_hurts: bool | None = None,
) -> dict[str, list[dict[str, Any]]]:
    eval_game.init_action_gate()
    mask_spec, mask_selectors, mask_phase_field, masked_logit = eval_game.artifact_mask_spec(artifact)
    mask_conditionals = eval_game.artifact_mask_conditionals(artifact)
    mask_rules = eval_game.artifact_mask_rules(artifact)
    gate = eval_game.gate_spec()
    max_steps = max_seconds * 60
    wall_timeout = max(300, max_seconds * 4)

    tasks: list[dict[str, Any]] = []
    for entry in roster:
        for seed in seeds:
            tasks.append(
                {
                    "binary": str(binary),
                    "shop_lock_toggle_cap": artifact["layout"].get("shop_lock_toggle_cap", 0),
                    "shop_action_budget": artifact["layout"].get("shop_action_budget", 64),
                    "weights": str(weights),
                    "dims": list(dims),
                    "seed": seed,
                    "character_id": entry["character_id"],
                    "character_name": entry["character_name"],
                    "character_index": entry["character_index"],
                    "weapon_id": entry["weapon_id"],
                    "sim_weapon": entry["sim_weapon"],
                    "zone": zone,
                    "danger": danger,
                    "endless": endless,
                    "start_wave": start_wave,
                    "max_steps": max_steps,
                    "wall_timeout": wall_timeout,
                    "gate_spec": gate,
                    "print_every": 60,
                    "mask_spec": mask_spec,
                    "mask_conditionals": mask_conditionals,
                    "masked_logit": masked_logit,
                    "mask_rules": mask_rules,
                    "mask_selectors": mask_selectors or "",
                    "mask_phase_field": int(mask_phase_field),
                    "action_mode": action_mode,
                    "action_repeat": action_repeat,
                    "order_hurts": order_hurts,
                }
            )

    by_char: dict[str, list[dict[str, Any]]] = {e["character_id"]: [] for e in roster}
    eff_workers = max(1, min(workers, len(tasks)))
    if eff_workers == 1:
        for task in tasks:
            row = _sim_worker(task)
            by_char[row["character"]].append(row)
    else:
        with concurrent.futures.ProcessPoolExecutor(max_workers=eff_workers) as pool:
            for row in pool.map(_sim_worker, tasks):
                by_char[row["character"]].append(row)

    for rows in by_char.values():
        rows.sort(key=lambda r: int(r["seed"]))
    return by_char


def summarize_character_rows(entry: dict[str, Any], rows: list[dict[str, Any]]) -> dict[str, Any]:
    usable = [r for r in rows if r["status"] in ("ok", "bridge_warn")]
    waves = [float(r["waves_reached"]) for r in usable if isinstance(r.get("waves_reached"), (int, float))]
    kills = [float(r["kills"]) for r in usable if isinstance(r.get("kills"), (int, float))]
    walls = [float(r["wall_s"]) for r in usable if isinstance(r.get("wall_s"), (int, float))]
    wins = sum(1 for r in usable if r.get("won"))
    return {
        "character_id": entry["character_id"],
        "character_name": entry["character_name"],
        "weapon_id": entry["weapon_id"],
        "episodes_total": len(rows),
        "episodes_usable": len(usable),
        "mean_wave": round(statistics.fmean(waves), 2) if waves else None,
        "median_wave": round(statistics.median(waves), 2) if waves else None,
        "min_wave": min(waves) if waves else None,
        "max_wave": max(waves) if waves else None,
        "win_rate": round(wins / len(usable), 4) if usable else None,
        "mean_kills": round(statistics.fmean(kills), 1) if kills else None,
        "mean_wall_s": round(statistics.fmean(walls), 2) if walls else None,
        "failures": [
            {"seed": r["seed"], "status": r["status"], "failure": r.get("failure")}
            for r in rows
            if r["status"] not in ("ok", "bridge_warn")
        ],
    }


def run_real_episodes(
    policy_path: Path,
    real_roster: list[dict[str, Any]],
    seeds: list[int],
    run_root: Path,
    danger: int,
    endless: bool,
    start_wave: int,
    max_seconds: int,
    watchdog: int,
    sample_every: int,
    action_mode: str,
    requested_parallel: int,
    native_policy: bool,
    reuse_pack: bool,
    zone: int,
    policy_so: Path | None,
    action_repeat: int | None = None,
    shop_lock_toggle_cap: int | None = None,
) -> dict[str, list[dict[str, Any]]]:
    eff_parallel = eval_game.game_parallel(requested_parallel)
    eval_game.wait_for_game_memory()
    stage = eval_game.stage_shared(run_root, force=False, quiet=False, reuse=reuse_pack)
    launcher, _ = eval_game.snapshot_launcher(run_root)

    game_args = SimpleNamespace(
        run_root=run_root,
        policy=policy_path,
        policy_so=policy_so,
        action_repeat=action_repeat,
        shop_lock_toggle_cap=shop_lock_toggle_cap,
        zone=zone,
        action_source="policy",
        action_mode=action_mode,
        action_file=None,
        danger=danger,
        endless=endless,
        invulnerable=False,
        start_wave=0 if start_wave <= 1 else start_wave,
        max_seconds=max_seconds,
        watchdog=watchdog,
        sample_every=sample_every,
        native_policy=native_policy,
        fast_eval=False,
        game_char=real_roster[0]["character_id"],
        game_weapon=real_roster[0]["weapon_id"],
        characters="",
        weapons="",
        prune_traces=False,
        keep_trace_bytes=50 * 1024 * 1024,
    )

    jobs: list[tuple[int, dict[str, Any], int, str]] = []
    idx = 0
    for entry in real_roster:
        short_name = re.sub(r"[^a-z0-9_]", "", entry["character_name"].lower())
        for seed in seeds:
            tag = f"pt_{short_name}_s{seed}"
            jobs.append((idx, entry, seed, tag))
            idx += 1

    def _run_one(item: tuple[int, dict[str, Any], int, str]) -> dict[str, Any]:
        env_idx, entry, seed, tag = item
        eval_game.wait_for_game_memory()
        row = eval_game.run_game_episode(
            args=game_args,
            tag=tag,
            seed=seed,
            stage=stage,
            launcher=launcher,
            char_id=entry["character_id"],
            weapon_id=entry["weapon_id"],
            env_index=env_idx,
        )
        row["character_name"] = entry["character_name"]
        return row

    by_char: dict[str, list[dict[str, Any]]] = {e["character_id"]: [] for e in real_roster}
    with concurrent.futures.ThreadPoolExecutor(max_workers=eff_parallel) as pool:
        for row in pool.map(_run_one, jobs):
            by_char[row["character"]].append(row)

    for rows in by_char.values():
        rows.sort(key=lambda r: int(r["seed"]))
    return by_char


def compare_real_vs_sim_with_r_stats(
    character_id: str,
    game_rows: list[dict[str, Any]],
    sim_rows: list[dict[str, Any]],
    permutations: int,
) -> dict[str, Any]:
    sim_by_seed = {int(r["seed"]): r for r in sim_rows if r["status"] in ("ok", "bridge_warn")}
    pairs: list[tuple[dict[str, Any], dict[str, Any]]] = []
    paired_seeds: list[int] = []
    for g in game_rows:
        if g["status"] not in ("ok", "bridge_warn"):
            continue
        seed = int(g["seed"])
        s = sim_by_seed.get(seed)
        if s is None:
            continue
        if not isinstance(g.get("waves_reached"), (int, float)) or not isinstance(s.get("waves_reached"), (int, float)):
            continue
        pairs.append((g, s))
        paired_seeds.append(seed)

    if not pairs:
        return {
            "character_id": character_id,
            "paired_episodes": 0,
            "paired_seeds": [],
            "metrics": [],
            "rates": [],
            "power": [],
            "wave_gap_within_limit": None,
        }

    # 延迟导入以允许 brotato_gpu_eval / brotato_real_eval 在无 numpy 环境下独立运行。
    from distribution_stats import Comparison

    comp = Comparison(pairs, permutations, 609)
    comp.metric("到达波次", lambda r: float(r["waves_reached"]), False)
    comp.metric(
        "存活时间（秒）",
        lambda r: float(r["ticks"]) / 60.0 if isinstance(r.get("ticks"), (int, float)) else math.nan,
        True,
    )
    comp.metric(
        "结算材料",
        lambda r: float(r["materials"]) if isinstance(r.get("materials"), (int, float)) else math.nan,
        False,
    )
    comp.metric(
        "击杀数",
        lambda r: float(r["kills"]) if isinstance(r.get("kills"), (int, float)) else math.nan,
        False,
    )
    comp.rate("通过第20波", lambda r: 1.0 if r.get("won") else 0.0)

    def _ser_result(r) -> dict[str, Any]:
        return {
            "name": r.name,
            "game": None if math.isnan(r.game) else round(float(r.game), 4),
            "sim": None if math.isnan(r.sim) else round(float(r.sim), 4),
            "gap": None if math.isnan(r.gap) else (float("inf") if math.isinf(r.gap) else round(float(r.gap), 6)),
            "test": r.test,
            "statistic": None if math.isnan(r.statistic) else round(float(r.statistic), 6),
            "p": None if math.isnan(r.p) else round(float(r.p), 6),
            "sizes": [int(r.sizes[0]), int(r.sizes[1])],
            "detail": r.detail,
        }

    def _ser_power(p) -> dict[str, Any]:
        return {
            "name": p.name,
            "required": int(p.required),
            "mde": None if math.isnan(p.mde) else round(float(p.mde), 6),
            "power": None if math.isnan(p.power) else round(float(p.power), 6),
            "method": p.method,
        }

    metrics_out = [_ser_result(r) for r in comp.rows]
    wave_row = next((m for m in metrics_out if m["name"] == "到达波次"), None)
    wave_gap = wave_row["gap"] if wave_row else None
    within_limit = (
        abs(wave_gap) <= WAVE_GAP_LIMIT
        if isinstance(wave_gap, (int, float)) and math.isfinite(wave_gap)
        else None
    )

    return {
        "character_id": character_id,
        "paired_episodes": len(pairs),
        "paired_seeds": paired_seeds,
        "metrics": metrics_out,
        "rates": [_ser_result(r) for r in comp.rates],
        "power": [_ser_power(p) for p in comp.power],
        "wave_gap_within_limit": within_limit,
    }


def _fmt_num(val: float | None, fmt_str: str) -> str:
    if val is None or (isinstance(val, float) and math.isnan(val)):
        return "n/a"
    if isinstance(val, float) and math.isinf(val):
        return "inf"
    return fmt_str % val


def render_markdown_report(report: dict[str, Any]) -> str:
    cfg = report["config"]
    lines = [
        "# 策略多角色评估表",
        "",
        f"- 策略：`{report['policy']['policy_path']}`（obs={report['policy']['obs_size']}，actions={report['policy']['actions']}，hidden={report['policy']['hidden_size']}，layers={report['policy']['num_layers']}）",
        f"- 规则：危险 {cfg['danger']}，{'无尽' if cfg['endless'] else '战役'}，起始波次 {cfg['start_wave']}，动作模式 {cfg['action_mode']}，每角色仿真种子数 {len(cfg['seeds'])}",
        "",
        "## 仿真按角色平均到达波次表",
        "",
        "| 角色 | 起始武器 | 有效/总局 | 平均到达波次 | 中位波次 | 最小/最大 | 通关率(>=21波) | 平均击杀 | 平均耗时(s) |",
        "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]

    for row in report["sim_summary"]:
        min_max = (
            f"{int(row['min_wave'])}/{int(row['max_wave'])}"
            if row["min_wave"] is not None and row["max_wave"] is not None
            else "n/a"
        )
        win_s = _fmt_num(row["win_rate"] * 100.0 if row["win_rate"] is not None else None, "%.1f%%")
        lines.append(
            f"| {row['character_name']} | {row['weapon_id'] or 'none'} | "
            f"{row['episodes_usable']}/{row['episodes_total']} | "
            f"{_fmt_num(row['mean_wave'], '%.2f')} | {_fmt_num(row['median_wave'], '%.2f')} | "
            f"{min_max} | {win_s} | {_fmt_num(row['mean_kills'], '%.1f')} | "
            f"{_fmt_num(row['mean_wall_s'], '%.2f')} |"
        )

    overall = report["sim_overall"]
    lines += [
        "",
        f"仿真汇总：角色数={overall['characters']}，有效局数={overall['episodes_usable']}/{overall['episodes_total']}，"
        f"角色宏平均到达波次={_fmt_num(overall['macro_mean_wave'], '%.2f')}",
    ]

    comparisons = report.get("real_vs_sim") or []
    if comparisons:
        lines += [
            "",
            "## 真机与仿真对比（R 线 distribution_stats.Comparison）",
            "",
            "| 角色 | 配对局数 | 指标 | 真机均值 | 仿真均值 | 相对差距 | 检验 | 统计量 | p 值 | 15%阈值 |",
            "| --- | ---: | --- | ---: | ---: | ---: | --- | ---: | ---: | --- |",
        ]
        for item in comparisons:
            if item["paired_episodes"] == 0:
                lines.append(f"| {item['character_id']} | 0 | 到达波次 | n/a | n/a | n/a | — | n/a | n/a | 无有效配对 |")
                continue
            for m in item["metrics"]:
                gap_s = _fmt_num(m["gap"] * 100.0 if isinstance(m["gap"], (int, float)) and math.isfinite(m["gap"]) else m["gap"], "%+.2f%%")
                verdict = "—"
                if m["name"] == "到达波次":
                    verdict = "通过" if item["wave_gap_within_limit"] else ("超限" if item["wave_gap_within_limit"] is False else "—")
                lines.append(
                    f"| {item['character_id']} | {item['paired_episodes']} | {m['name']} | "
                    f"{_fmt_num(m['game'], '%.2f')} | {_fmt_num(m['sim'], '%.2f')} | {gap_s} | "
                    f"{m['test']} | {_fmt_num(m['statistic'], '%.4f')} | {_fmt_num(m['p'], '%.4f')} | {verdict} |"
                )

    return "\n".join(lines) + "\n"


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Evaluate a Brotato policy across multiple characters in CPU sim and optional real-game comparison."
    )
    p.add_argument("--policy", required=True, help="Path to policy.json, policy.json.gz, or policy directory")
    p.add_argument("--config", type=Path)
    p.add_argument("--shop-lock-toggle-cap", type=int, choices=range(4))
    p.add_argument("--meta", default="", help="Optional explicit policy.meta.json path")
    p.add_argument("--characters", required=True, help="Comma-separated characters (e.g. demon,bull,knight) or 'all'")
    p.add_argument("--weapons", default="", help="Optional comma-separated starting weapons (default: auto per character)")
    p.add_argument("--seeds", type=int, default=5, help="Number of seeds per character in sim (default: 5)")
    p.add_argument("--seed-start", type=int, default=1, help="First seed value when --seed-list is omitted (default: 1)")
    p.add_argument("--seed-list", default="", help="Explicit comma-separated seed list (overrides --seeds/--seed-start)")
    p.add_argument("--sim-workers", type=int, default=min(os.cpu_count() or 4, 8), help="CPU sim worker processes")
    p.add_argument("--zone", type=int, default=0, help="Zone index (0=Crash Zone, 1=Abyss, 2=Jungle)")
    p.add_argument("--danger", type=int, choices=range(7), default=6, help="Danger level (default: 6)")
    p.add_argument("--endless", action=argparse.BooleanOptionalAction, default=True, help="Endless mode (default: on)")
    p.add_argument("--start-wave", type=int, default=1, help="Starting wave (default: 1)")
    p.add_argument("--max-seconds", type=int, default=1800, help="Simulated seconds budget per episode")
    p.add_argument("--action-mode", choices=("sample", "argmax"), default="sample")
    p.add_argument("--verify-layout", action=argparse.BooleanOptionalAction, default=True)
    p.add_argument("--real", action="store_true", help="Also evaluate selected characters in the real Godot client")
    p.add_argument("--real-characters", default="", help="Subset of characters for --real (default: all --characters)")
    p.add_argument("--real-episodes", type=int, default=0, help="Real-game episodes M per character (default: min(3, N))")
    p.add_argument("--real-parallel", type=int, default=4, help="Real-game concurrency (capped at 6)")
    p.add_argument("--real-watchdog", type=int, default=0, help="Wall timeout per real episode (default: max(300, 4*max_seconds))")
    p.add_argument("--real-sample-every", type=int, default=60, help="Bridge trace sample stride for --real")
    p.add_argument("--real-native-policy", action=argparse.BooleanOptionalAction, default=True)
    p.add_argument("--reuse-pack", action="store_true")
    p.add_argument("--permutations", type=int, default=2000, help="Permutations for distribution_stats.Comparison")
    p.add_argument("--run-root", default=str(_default_run_root()))
    p.add_argument("--json", default="", help="Write structured JSON report to this path")
    p.add_argument("--markdown", default="", help="Write Markdown table report to this path")
    p.add_argument("--quiet", action="store_true")
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    run_root = Path(args.run_root).resolve()
    run_root.mkdir(parents=True, exist_ok=True)

    policy_path, meta_path = brotato_policy_io.resolve_policy_paths(
        Path(args.policy).resolve(),
        Path(args.meta).resolve() if args.meta else None,
    )
    binary = eval_game.build_sim_driver(run_root, quiet=bool(args.quiet))

    if args.verify_layout:
        policy_info = brotato_policy_io.verify_policy_bundle(
            puffer_dir=PUFFER_ROOT,
            policy_or_dir=policy_path,
            meta_override=meta_path if meta_path.is_file() else None,
            bin_path=binary,
            require_meta=meta_path.is_file(),
        )
    else:
        art_head = json.loads(policy_path.read_text(encoding="utf-8"))
        lay = art_head.get("layout") or {}
        policy_info = {
            "ok": True,
            "policy_path": str(policy_path),
            "meta_path": str(meta_path) if meta_path.is_file() else None,
            "layout_hash": None,
            "obs_size": int(lay.get("obs_size", 0)),
            "actions": int(lay.get("actions", 0)),
            "hidden_size": int(lay.get("hidden", 0)),
            "num_layers": int(lay.get("layers", 0)),
            "binary_verified": False,
        }

    artifact = json.loads(policy_path.read_text(encoding="utf-8"))
    meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.is_file() else {}
    cap = eval_game.resolve_shop_lock_toggle_cap(args, {**meta, **artifact["layout"]})
    artifact["layout"]["shop_lock_toggle_cap"] = cap
    weights, dims = eval_game.write_policy_weights(artifact, run_root)

    roster = resolve_roster(PUFFER_ROOT, args.characters, args.weapons)
    seeds = resolve_seeds(args.seeds, args.seed_start, args.seed_list)

    sim_by_char = run_sim_table(
        binary=binary,
        weights=weights,
        dims=dims,
        artifact=artifact,
        roster=roster,
        seeds=seeds,
        zone=args.zone,
        danger=args.danger,
        endless=bool(args.endless),
        start_wave=args.start_wave,
        max_seconds=args.max_seconds,
        action_mode=args.action_mode,
        workers=args.sim_workers,
    )

    sim_summary = [summarize_character_rows(entry, sim_by_char[entry["character_id"]]) for entry in roster]
    valid_means = [r["mean_wave"] for r in sim_summary if r["mean_wave"] is not None]
    sim_overall = {
        "characters": len(roster),
        "episodes_total": sum(r["episodes_total"] for r in sim_summary),
        "episodes_usable": sum(r["episodes_usable"] for r in sim_summary),
        "macro_mean_wave": round(statistics.fmean(valid_means), 2) if valid_means else None,
    }

    real_by_char: dict[str, list[dict[str, Any]]] = {}
    real_vs_sim: list[dict[str, Any]] = []
    if args.real:
        if args.real_characters.strip():
            real_roster = resolve_roster(PUFFER_ROOT, args.real_characters, "")
            roster_map = {e["character_id"]: e for e in roster}
            for item in real_roster:
                if item["character_id"] in roster_map:
                    item["weapon_id"] = roster_map[item["character_id"]]["weapon_id"]
                    item["sim_weapon"] = roster_map[item["character_id"]]["sim_weapon"]
        else:
            real_roster = roster

        real_m = args.real_episodes if args.real_episodes > 0 else min(3, len(seeds))
        if real_m > len(seeds):
            raise eval_game.EvalError(f"--real-episodes ({real_m}) exceeds sim seeds ({len(seeds)})")
        real_seeds = seeds[:real_m]
        real_watchdog = args.real_watchdog if args.real_watchdog > 0 else max(300, args.max_seconds * 4)

        real_by_char = run_real_episodes(
            policy_path=policy_path,
            real_roster=real_roster,
            seeds=real_seeds,
            run_root=run_root,
            danger=args.danger,
            endless=bool(args.endless),
            start_wave=args.start_wave,
            max_seconds=args.max_seconds,
            watchdog=real_watchdog,
            sample_every=args.real_sample_every,
            action_mode=args.action_mode,
            requested_parallel=args.real_parallel,
            native_policy=bool(args.real_native_policy),
            reuse_pack=bool(args.reuse_pack),
            zone=args.zone,
            policy_so=None,
            shop_lock_toggle_cap=cap,
        )

        # Ensure any real-only character also has matching sim rows for paired comparison.
        missing_real_chars = [e for e in real_roster if e["character_id"] not in sim_by_char]
        if missing_real_chars:
            extra_sim = run_sim_table(
                binary=binary,
                weights=weights,
                dims=dims,
                artifact=artifact,
                roster=missing_real_chars,
                seeds=real_seeds,
                zone=args.zone,
                danger=args.danger,
                endless=bool(args.endless),
                start_wave=args.start_wave,
                max_seconds=args.max_seconds,
                action_mode=args.action_mode,
                workers=args.sim_workers,
            )
            sim_by_char.update(extra_sim)

        for entry in real_roster:
            cid = entry["character_id"]
            real_vs_sim.append(
                compare_real_vs_sim_with_r_stats(
                    character_id=cid,
                    game_rows=real_by_char[cid],
                    sim_rows=sim_by_char[cid],
                    permutations=args.permutations,
                )
            )

    report = {
        "policy": policy_info,
        "config": {
            "zone": args.zone,
            "danger": args.danger,
            "endless": bool(args.endless),
            "start_wave": args.start_wave,
            "max_seconds": args.max_seconds,
            "action_mode": args.action_mode,
            "seeds": seeds,
            "sim_workers": args.sim_workers,
            "shop_lock_toggle_cap": cap,
            "real_enabled": bool(args.real),
            "real_parallel_cap": eval_game.MAX_GAME_JOBS,
        },
        "roster": roster,
        "sim_summary": sim_summary,
        "sim_overall": sim_overall,
        "sim_episodes": sim_by_char,
        "real_episodes": real_by_char,
        "real_vs_sim": real_vs_sim,
    }

    md = render_markdown_report(report)
    if not args.quiet:
        print(md, end="")
    if args.json:
        out_json = Path(args.json).resolve()
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    if args.markdown:
        out_md = Path(args.markdown).resolve()
        out_md.parent.mkdir(parents=True, exist_ok=True)
        out_md.write_text(md, encoding="utf-8")

    bad_sim = any(r["status"] not in ("ok", "bridge_warn") for rows in sim_by_char.values() for r in rows)
    bad_real = any(r["status"] not in ("ok", "bridge_warn") for rows in real_by_char.values() for r in rows)
    return 1 if (bad_sim or bad_real) else 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (eval_game.EvalError, RuntimeError, ValueError) as exc:
        print(f"eval_policy_table: {exc}", file=sys.stderr)
        raise SystemExit(2)
