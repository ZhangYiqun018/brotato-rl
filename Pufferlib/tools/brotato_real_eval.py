#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

import brotato_gpu_eval as gpu
import brotato_policy_io
import eval_game
import eval_policy_table as table

ROOT = gpu.PUFFER_ROOT
CAUSES = {
    "enemy": "敌人直接伤害", "projectile": "投射物", "self": "自身伤害",
    "effect": "效果伤害", "other_hitbox": "其他碰撞伤害", "unknown": "来源未知",
}


def build_native(root: Path, headers: Path) -> Path:
    source = ROOT / "ocean/brotato/policy/gdnative_policy.cpp"
    if not (headers / "gdnative_api_struct.gen.h").is_file():
        raise ValueError("请用 --godot-headers 指定 Godot 3 的 modules/gdnative/include 目录")
    library = root / "libbrotato_rl_policy.so"
    subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O3", "-march=native",
                    "-ffp-contract=off", "-shared", "-fPIC", "-I", str(headers),
                    "-I", str(source.parent.parent), str(source), "-o", str(library)], check=True)
    return library


def simulate(args, checkpoint: Path, output: Path) -> dict:
    cmd = [sys.executable, str(ROOT / "tools/brotato_gpu_eval.py"),
           "--checkpoint", str(checkpoint), "--backend", args.backend,
           "--config", str(args.config.resolve()),
           "--bin-path", str(args.bin_path), "--characters", args.characters,
           "--weapons", args.weapons, "--seeds", str(args.seeds),
           "--seed-start", str(args.seed_start), "--seed-list", args.seed_list,
           "--action-mode", args.action_mode, "--danger", str(args.danger),
           "--endless" if args.endless else "--no-endless", "--zone", str(args.zone),
           "--max-seconds", str(args.max_seconds), "--batch-size", str(args.batch_size),
           "--cpu-run-root", str(output / "cpu"), "--out-dir", str(output), "--quiet"]
    if args.action_repeat is not None:
        cmd.extend(["--action-repeat", str(args.action_repeat)])
    if args.shop_lock_toggle_cap is not None:
        cmd.extend(["--shop-lock-toggle-cap", str(args.shop_lock_toggle_cap)])
    if args.backend == "gpu":
        cmd = ["bash", str(ROOT / "tests/accept/gpu_lock.sh"), *cmd]
    subprocess.run(cmd, check=True)
    return json.loads((output / "eval_table.json").read_text(encoding="utf-8"))


def read_episode(row: dict, config: dict, obs_size: int) -> dict:
    result = dict(row, death_cause=None, survival_s=None, truncated=False)
    if row["status"] not in ("ok", "bridge_warn"):
        return result
    summary = eval_game.read_json(Path(row["summary"])) or {}
    facts = (summary.get("run_boot") or {}).get("facts") or {}
    cfg = summary.get("config") or {}
    policy = summary.get("policy") or {}
    action = summary.get("action") or {}
    progress = summary.get("progression") or {}
    reason = summary.get("reason")
    ticks = int((summary.get("phase_ticks") or {}).get("combat", 0))
    wave = int(summary.get("waves_seen", 0))
    expected = {"character_found": row["character"], "starting_weapon": row["weapon"],
                "difficulty": config["danger"], "is_endless_run": config["endless"],
                "zone": config["zone"], "wave": 1, "engine_physics_fps": 60}
    errors = [key for key, value in expected.items() if facts.get(key) != value]
    if progress.get("shop_action_budget") != config["shop_action_budget"]:
        errors.append("商店动作预算")
    if progress.get("shop_lock_toggle_cap") != config["shop_lock_toggle_cap"]:
        errors.append("商店锁定切换上限")
    if not {"primal_dread", "abyssal_terrors"}.issubset(facts.get("available_dlc_ids", [])):
        errors.append("双 DLC")
    if (cfg.get("seed") != str(row["seed"]) or cfg.get("invulnerable") or cfg.get("instant_waves")
            or cfg.get("always_crates") or cfg.get("wave_seconds") != -1 or cfg.get("grant_items")
            or cfg.get("grant_weapons") or cfg.get("max_ticks") != config["max_seconds"] * 60
            or summary.get("audio_rng") != config["audio_rng"] or summary.get("particles_rng") != config["particles_rng"]):
        errors.append("种子或调试配置")
    if (not row["check_ok"] or not summary.get("obs_complete") or summary.get("incomplete_rows")
            or row.get("obs_size") != obs_size or policy.get("obs_size") != obs_size):
        errors.append("观测或轨迹校验")
    if (action.get("source") != "policy" or action.get("policy_fallbacks") != 0
            or not action.get("policy_steps_used") or not policy.get("loaded")
            or policy.get("step_calls") != policy.get("step_ok") or not policy.get("step_ok")
            or policy.get("action_mode") != config["action_mode"]
            or policy.get("sample_seed") != row["seed"]
            or policy.get("samples_drawn") != (policy.get("step_ok") if config["action_mode"] == "sample" else 0)
            or summary.get("action_repeat") != config["action_repeat"]):
        errors.append("策略推理或动作重复")
    if ticks <= 0 or wave < 1 or reason not in ("death", "tick_budget"):
        errors.append(f"终局 {reason}")
    if errors:
        result.update(status="invalid", failure="、".join(errors), waves_reached=None)
        return result
    result.update(waves_reached=wave, ticks=ticks, survival_s=round(ticks / 60, 6),
                  steps=policy["step_ok"], truncated=reason == "tick_budget",
                  policy_fallbacks=action["policy_fallbacks"], phase_ticks=summary["phase_ticks"],
                  progression_failures=progress.get("failures"), shop_budget_hits=progress.get("shop_budget_hits"),
                  death_cause=(summary.get("death_cause") or "unknown") if reason == "death" else None)
    return result


def compare(sim: dict, real: dict, roster: list[dict], repeat: int) -> dict:
    config = dict(sim["config"], action_repeat=repeat)
    seeds = config["seeds"]
    rows, summaries = {}, []
    for entry in roster:
        cid = entry["character_id"]
        games = [read_episode(r, config, sim["checkpoint"]["obs_size"]) for r in real[cid]]
        rows[cid] = games
        sims = sim["episodes"][cid]
        for group in (games, sims):
            if sorted(r["seed"] for r in group) != sorted(seeds) or any(
                    r["character"] != cid or r["weapon"] != entry["weapon_id"] for r in group):
                raise ValueError(f"{cid} 的种子、角色或起始武器不匹配")
        game_summary = gpu.summarize_character_episodes(entry, games)
        sim_summary = gpu.summarize_character_episodes(entry, sims)
        deaths = Counter(r["death_cause"] for r in games if r["death_cause"])
        complete = game_summary["episodes_usable"] == sim_summary["episodes_usable"] == len(seeds)
        gap = None
        if complete:
            # 与 distribution_stats.relative 一致，用真机均值作分母，判定前保留全部精度。
            total = sum(r["waves_reached"] for r in games)
            gap = (sum(r["waves_reached"] for r in sims) - total) / total
        summaries.append({"character_id": cid, "real": game_summary, "sim": sim_summary,
                          "death_causes": dict(deaths), "wave_gap": gap,
                          "accepted": complete and abs(gap) <= table.WAVE_GAP_LIMIT})
    return {"checkpoint": sim["checkpoint"], "config": config, "backend": sim["backend"],
            "summary": summaries, "real_episodes": rows, "sim_episodes": sim["episodes"],
            "accepted": all(s["accepted"] for s in summaries)}


def render(report: dict) -> str:
    cfg = report["config"]
    ckpt = report["checkpoint"]
    lines = [
        "# 真机与仿真策略验收", "",
        (f"`{ckpt['run_id']}`，第 {ckpt['step']} 步，观测 {ckpt['obs_size']} 维，"
        f"危险 {cfg['danger']}，{'无尽' if cfg['endless'] else '战役'}，区域 {cfg['zone']}，"
        f"{cfg['action_mode']}，战斗动作重复 {cfg['action_repeat']} 帧，商店动作预算 {cfg['shop_action_budget']}，"
        f"每件商品锁定切换上限 {cfg['shop_lock_toggle_cap']}（0 表示不限），"
        f"仿真后端 {report['backend']}。"),
        "", ("波次差距按（仿真平均波次 − 真机平均波次）/ 真机平均波次计算。"
        "全部种子配对有效且差距绝对值不超过 15% 时通过。达到步数上限的局计入统计，单列截断数。"),
        "", ("| 角色 | 武器 | 有效/总局 | 真机平均 | 中位 | p90 | 最大 | 仿真平均 | 中位 | p90 | 最大 | "
        "差距 | 结果 | 真机平均存活秒 | 仿真平均存活秒 | 截断（真机/仿真） | 真机死因 |"),
        "|" + "---|" * 17,
    ]
    for item in report["summary"]:
        g, s = item["real"], item["sim"]
        gap = item["wave_gap"]
        causes = "、".join(f"{CAUSES[k]} {n}" for k, n in item["death_causes"].items())
        fields = [g["character_name"], g["weapon_id"] or "无", f"{g['episodes_usable']}/{g['episodes_total']}"]
        fields.extend(side[k] for side in (g, s) for k in ("mean_wave", "median_wave", "p90_wave", "max_wave"))
        fields += [f"{gap:+.2%}" if gap is not None else None,
                   "通过" if item["accepted"] else ("缺失" if gap is None else "超限"),
                   g["mean_survival_s"], s["mean_survival_s"],
                   f"{g['truncated_count']}/{s['truncated_count']}", causes]
        lines.append("| " + " | ".join(str(x) if x is not None and x != "" else "—" for x in fields) + " |")
    lines += ["", "| 角色 | 种子 | 真机波次 | 仿真波次 | 真机存活秒 | 仿真存活秒 | 真机结局 | 仿真截断 |",
              "|" + "---|" * 8]
    for cid, games in report["real_episodes"].items():
        sims = {r["seed"]: r for r in report["sim_episodes"][cid]}
        for g in games:
            s = sims[g["seed"]]
            reason = CAUSES.get(g["death_cause"], "截断" if g["truncated"] else g["failure"])
            lines.append(f"| {g['character_name']} | {g['seed']} | {g['waves_reached'] or '—'} | "
                         f"{s['waves_reached']} | {g['survival_s'] or '—'} | {s['survival_s']} | "
                         f"{reason} | {'是' if s['truncated'] else '否'} |")
    return "\n".join(lines) + "\n"


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="使用同一 checkpoint、角色、武器和种子对比 Godot 与仿真")
    parser.add_argument("--checkpoint", type=Path, required=True)
    parser.add_argument("--shop-lock-toggle-cap", type=int, choices=range(4))
    parser.add_argument("--config", type=Path, default=ROOT / gpu.DEFAULT_CONFIG_PATH)
    parser.add_argument("--action-repeat", type=int, help="同时覆盖真机和仿真的战斗动作重复帧数")
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--characters", required=True)
    parser.add_argument("--weapons", default="")
    parser.add_argument("--seeds", type=int, default=16)
    parser.add_argument("--seed-list", default="")
    parser.add_argument("--seed-start", type=int, default=1)
    parser.add_argument("--action-mode", choices=("sample", "argmax"), default="sample")
    parser.add_argument("--danger", type=int, choices=range(7), default=6)
    parser.add_argument("--zone", type=int, choices=range(3), default=0)
    parser.add_argument("--endless", action=argparse.BooleanOptionalAction, default=True)
    parser.add_argument("--max-seconds", type=int, default=1800)
    parser.add_argument("--watchdog", type=int, default=7200)
    parser.add_argument("--parallel", type=int, default=4)
    parser.add_argument("--backend", choices=("gpu", "cpu"), default="gpu")
    parser.add_argument("--batch-size", type=int, default=1024)
    parser.add_argument("--bin-path", type=Path, default=ROOT / "puffer_brotato")
    parser.add_argument("--godot-headers", type=Path,
                        default=Path.home() / "tools/godot-src/modules/gdnative/include")
    args = parser.parse_args(argv)
    if args.action_repeat is not None and not 1 <= args.action_repeat <= 2**31 - 1:
        parser.error("action_repeat 必须是正的 32 位整数")
    seeds = table.resolve_seeds(args.seeds, args.seed_start, args.seed_list)
    if len(set(seeds)) != len(seeds) or not seeds:
        parser.error("种子列表需要非空且无重复")
    if min(args.max_seconds, args.watchdog, args.parallel, args.batch_size) < 1:
        parser.error("时限、并行数和批量大小必须为正数")
    root = args.out_dir.resolve()
    root.mkdir(parents=True, exist_ok=True)
    roster = table.resolve_roster(ROOT, args.characters, args.weapons)
    checkpoint = gpu.resolve_checkpoint_path(args.checkpoint.resolve())
    bundle = brotato_policy_io.export_checkpoint_bundle(
        puffer_dir=ROOT, ckpt_path=checkpoint, policies_root=root / "policies",
        run_id="", step_label="", hidden=None, layers=None, actions=None, compress=False,
        update_latest=False, bin_path=None, config_path=args.config.resolve())
    policy_path = Path(bundle["policy_path"])
    meta = json.loads(Path(bundle["meta_path"]).read_text(encoding="utf-8"))
    repeat = args.action_repeat or meta.get("action_repeat", gpu._parse_eval_config(args.config)[2])
    cap = meta["shop_lock_toggle_cap"] if args.shop_lock_toggle_cap is None else args.shop_lock_toggle_cap
    sim = simulate(args, checkpoint, root / "sim")
    if cap != sim["config"]["shop_lock_toggle_cap"]:
        raise ValueError("仿真后端的商店锁定切换上限与真机配置不匹配")
    if repeat != sim["config"]["action_repeat"] or meta["shop_action_budget"] != sim["config"]["shop_action_budget"]:
        raise ValueError("仿真后端的动作重复帧数或商店动作预算与真机配置不匹配")
    library = build_native(root, args.godot_headers)
    retail = Path.home() / "game/v1.2.0.7/retail"
    if retail.is_dir():
        os.environ.setdefault("BROTATO_RETAIL_SRC", str(retail / "Brotato.pck"))
        os.environ.setdefault("BROTATO_STEAM_DATA_SRC", str(retail / "steam_data.json"))
    # 失败时启动器保留上次发布的轨迹，逐批隔离以免误读。
    run_root = Path(tempfile.mkdtemp(prefix="godot_", dir=root))
    real = table.run_real_episodes(
        policy_path=policy_path, real_roster=roster, seeds=seeds, run_root=run_root,
        danger=args.danger, endless=args.endless, start_wave=1, max_seconds=args.max_seconds,
        watchdog=args.watchdog, sample_every=60, action_mode=args.action_mode,
        requested_parallel=args.parallel, native_policy=True, reuse_pack=False,
        zone=args.zone, policy_so=library, action_repeat=repeat, shop_lock_toggle_cap=cap)
    report = compare(sim, real, roster, repeat)
    markdown = render(report)
    (root / "real_table.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    (root / "real_table.md").write_text(markdown, encoding="utf-8")
    print(markdown)
    return 0 if report["accepted"] else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main(sys.argv[1:]))
    except (RuntimeError, ValueError, OSError, subprocess.CalledProcessError, eval_game.EvalError) as exc:
        print(f"brotato_real_eval: {exc}", file=sys.stderr)
        raise SystemExit(2)
