import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import time

import numpy as np

from distribution_stats import Comparison

HERE = Path(__file__).resolve().parent
PROFILE = {
    "character_id": "character_demon", "starting_weapon": "weapon_ghost_scepter_1",
    "danger": 6, "endless": True, "zone": 0, "wave": 0, "invulnerable": False,
    "action_source": "script", "script_actions": "3,5,7,1", "script_hold_ticks": 90,
    "script_shop_actions": "", "script_level_up_actions": "", "full_unlock": True,
    "instant_waves": False, "always_crates": False, "grant_items": "", "grant_weapons": "",
    "order_hurts": False, "audio_rng": 0, "wave_seconds": -1,
}


def run_game(root, seeds, parallel, seconds):
    path = root / "game.json"
    env = {k: v for k, v in os.environ.items() if not k.startswith("BROTATO_RL_")}
    env.update(BROTATO_RL_DISTRIBUTION="1", BROTATO_RL_SCRIPT_ACTIONS=PROFILE["script_actions"],
               BROTATO_RL_SCRIPT_HOLD_TICKS=str(PROFILE["script_hold_ticks"]))
    subprocess.run([sys.executable, str(HERE / "eval_game.py"), "--game-only", "--endless",
                    "--danger", "6", "--action-source", "script", "--tag-prefix", "dist",
                    "--character", PROFILE["character_id"], "--weapon", PROFILE["starting_weapon"],
                    "--run-root", str(root), "--seeds", ",".join(map(str, seeds)),
                    "--parallel", str(parallel), "--max-seconds", str(seconds),
                    "--watchdog", str(max(240, seconds * 4)), "--sample-every", "60",
                    "--json", str(path)], env=env, check=True)
    return path


def read_game(row):
    seed = row["seed"]
    if row["status"] != "ok" or not row["check_ok"]:
        raise ValueError(f"种子 {seed} 真机运行异常，{row['status']} {row['failure']}")
    summary = json.loads(Path(row["summary"]).read_text())
    config = summary["config"]
    for key, value in (PROFILE | {"seed": str(seed)}).items():
        if config[key] != value:
            raise ValueError(f"种子 {seed} 配置不符，{key}={config[key]}")
    facts = summary["run_boot"]["facts"]
    if (not summary["ok"] or summary["contract"] != "full_v6" or summary["obs"]["obs_size"] != 484
            or summary["particles_rng"] or summary["incomplete_rows"] or summary["action"]["verify_mismatches"]
            or summary["progression"]["failures"] or facts["difficulty"] != 6
            or facts["character_found"] != PROFILE["character_id"]
            or facts["starting_weapon"] != PROFILE["starting_weapon"] or not facts["is_endless_run"]):
        raise ValueError(f"种子 {seed} 桥接校验失败，见 {row['summary']}")
    if summary["reason"] != "death" or not summary["distribution"]["dead"]:
        raise ValueError(f"种子 {seed} 未死亡，需增加 --max-seconds")
    return summary["distribution"], config["max_ticks"]


def compile_sim(root):
    exe = root / "distribution_sim"
    subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++17", "-O2", "-Wno-comment",
                    "-ffp-contract=off", str(HERE / "distribution_sim.cpp"), "-o", str(exe)], check=True)
    return exe


def simulate(exe, seed, ticks):
    result = json.loads(subprocess.check_output([str(exe), str(seed), str(ticks)]))
    if not result["dead"]:
        raise ValueError(f"种子 {seed} 仿真未死亡，需增加 --max-seconds")
    return result


def collect(root, path):
    run = json.loads(path.read_text())
    seeds = run["seeds"]
    if sorted(seeds) != sorted({r["seed"] for r in run["game"]}) or len(seeds) != len(run["game"]):
        raise ValueError("真机记录缺失或种子重复")
    exe = compile_sim(root)
    records = []
    for row in run["game"]:
        game, ticks = read_game(row)
        start = time.perf_counter()
        sim = simulate(exe, row["seed"], ticks)
        records.append(dict(seed=row["seed"], game=game, sim=sim, game_s=row["wall_s"],
                            sim_s=time.perf_counter()-start))
    return records


def report(records, permutations):
    pairs = [(r["game"], r["sim"]) for r in records]
    comparison = Comparison(pairs, permutations, 609)
    rows = comparison.compute()
    x, y = comparison.values(lambda r: len(r["waves"]))
    n = len(records)
    rng = np.random.default_rng(609)
    picks = rng.integers(n, size=(5000, n))
    low, high = np.quantile(y[picks].mean(axis=1)/x[picks].mean(axis=1)-1, [0.025, 0.975])
    mde = 2.8 * np.std(y-x, ddof=1)/np.sqrt(n)/x.mean()
    lines = [
        "# 危险 6 真机与仿真分布对比", "",
        f"双方各 {n} 局，种子见逐局表。平均耗时为真机 {np.mean([r['game_s'] for r in records]):.2f} 秒，"
        f"仿真 {np.mean([r['sim_s'] for r in records]):.3f} 秒，均不含打包和编译。",
        "Demon、Ghost Scepter I、无尽模式、区域 0、全解锁。每波从向东开始，按东南西北顺序每 90 帧转向。"
        "升级选首项，宝箱回收，首个商店重掷一次，所有商店跳过购买。存活时间只计战斗计时器运行期间的帧，每秒 60 帧。",
        "材料按掉落时面值累计，含上波留存加成。消耗品另列宝箱。伤害按扣除的生命值统计，含致死一击的实际扣血。"
        "敌人按实际入场计数，排除中立单位，按到达该波的局统计，含未完成波。商店按首屏和重掷的新报价计数。",
        "",
        f"平均波次相对差距为 {rows[0].gap:+.2%}，按种子配对自助抽样 5000 次的 95% 区间为 [{low:+.2%}, {high:+.2%}]。"
        f"按配对均值差的样本标准差估算，双侧 α=0.05、功效 80% 时最小可检出差距约 {mde:.2%}。",
        "",
        "相对差距按（仿真均值 − 真机均值）/ 真机均值计算。两侧均为零记 0，仅真机为零记 ∞。"
        "构成以总变差距离衡量，等于各类别占比差绝对值之和的一半。明细按真机和仿真顺序列出频数、占比、相对差距及该类对其余类别的检验。",
        f"KS 比较经验分布，Pearson χ² 比较计数频数表或类别构成，计数取值超过十种时按合并样本十分位数分箱。"
        f"各检验在同种子内成对交换整局 {permutations} 次，p 值未作多重比较校正。单一类别的检验统计量为 0。",
        "",
        "|指标|真机 / 仿真样本数|真机均值|仿真均值|差距|检验|统计量|p 值|超过 15%|",
        "|---|---:|---:|---:|---:|---|---:|---:|---|",
    ]
    for r in rows:
        means = "—|—" if r.detail else f"{r.game:.3f}|{r.sim:.3f}"
        gap = f"{r.gap:+.2%}" if not r.detail else f"{r.gap:.2%}"
        flag = "是" if abs(r.gap) > 0.15 else "否"
        scores = f"{r.statistic:.4f}|{r.p:.4f}"
        if np.isnan(r.gap):
            gap, scores, flag = "—", "—|—", "缺样"
        lines.append(f"|{r.name}|{r.sizes[0]} / {r.sizes[1]}|{means}|{gap}|{r.test}|{scores}|{flag}|")
    lines.append("")
    lines.extend(f"- {r.name}　{r.detail}" for r in rows if r.detail)
    lines += ["", "## 逐局结果", "", "|种子|真机波次|仿真波次|真机存活秒数|仿真存活秒数|",
              "|---:|---:|---:|---:|---:|"]
    for r in records:
        g, s = r["game"], r["sim"]
        lines.append(f"|{r['seed']}|{len(g['waves'])}|{len(s['waves'])}|{g['ticks']/60:.2f}|{s['ticks']/60:.2f}|")
    return "\n".join(lines).replace("+inf%", "∞") + "\n"


def main():
    p = argparse.ArgumentParser(description="危险 6 Demon + Ghost Scepter 双端脚本对比")
    p.add_argument("--run-root", required=True, type=Path)
    p.add_argument("--first-seed", type=int, default=101)
    p.add_argument("--episodes", type=int, default=192)
    p.add_argument("--parallel", type=int, default=8)
    p.add_argument("--max-seconds", type=int, default=240)
    p.add_argument("--permutations", type=int, default=9999)
    source = p.add_mutually_exclusive_group()
    source.add_argument("--game-json", type=Path, help="读取带分布统计的 eval_game.py 结果，重跑仿真")
    source.add_argument("--pairs", type=Path, help="从保存的 pairs.json 重算检验")
    args = p.parse_args()
    root = args.run_root.resolve()
    root.mkdir(parents=True, exist_ok=True)
    if args.permutations < 1 or args.episodes < 2 or args.parallel < 1 or args.max_seconds < 1:
        p.error("至少需要两局，置换次数、并行度和时限须为正数")
    if args.pairs:
        records = json.loads(args.pairs.read_text())
    else:
        seeds = range(args.first_seed, args.first_seed + args.episodes)
        path = args.game_json or run_game(root, seeds, args.parallel, args.max_seconds)
        records = collect(root, path)
        (root / "pairs.json").write_text(json.dumps(records, indent=2) + "\n")
    if len(records) < 2 or len({r["seed"] for r in records}) != len(records):
        p.error("至少需要两对不同种子的记录")
    (root / "report.md").write_text(report(records, args.permutations), encoding="utf-8")


if __name__ == "__main__":
    main()
