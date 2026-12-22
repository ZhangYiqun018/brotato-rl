import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import time

import numpy as np

from distribution_stats import Comparison
from eval_game import game_parallel, wait_for_game_memory

HERE = Path(__file__).resolve().parent
CONTRACT = json.loads((HERE / "state_contract.json").read_text(encoding="utf-8"))
FULL_LAYOUTS = {("full_v6", 484),
                (f"full_v{CONTRACT['contract_version']}", CONTRACT["observation"]["size"])}
# crash_zone/elites/* 的场景使用 enemy_id，精英计划使用对应数据资源的 my_id。
ENEMY_IDS = {
    "butcher": "elite_butcher", "colossus": "elite_colossus", "croc": "elite_croco",
    "gargoyle": "elite_demon", "mantis": "elite_insect", "mom": "elite_mom",
    "monk": "elite_monk", "rhino": "elite_rhino",
    "invoker": "boss_wizard", "predator": "boss_crab",
}
PROFILE = {
    "character_id": "character_demon", "starting_weapon": "weapon_ghost_scepter_1",
    "danger": 6, "endless": True, "zone": 0, "wave": 0, "invulnerable": False,
    "action_source": "script", "script_actions": "3,5,7,1", "script_hold_ticks": 90,
    "script_shop_actions": "", "script_level_up_actions": "", "full_unlock": True,
    "instant_waves": False, "always_crates": False, "grant_items": "", "grant_weapons": "",
    "order_hurts": False, "audio_rng": 0, "wave_seconds": -1,
}


def run_game(root, seeds, parallel, seconds, elite_probe, until_wave):
    path = root / "game.json"
    env = {k: v for k, v in os.environ.items() if not k.startswith("BROTATO_RL_")}
    env.update(BROTATO_RL_DISTRIBUTION="1", BROTATO_RL_SCRIPT_ACTIONS=PROFILE["script_actions"],
               BROTATO_RL_SCRIPT_HOLD_TICKS=str(PROFILE["script_hold_ticks"]))
    env["BROTATO_RL_UNTIL_WAVE"] = str(until_wave)
    wait_for_game_memory()
    subprocess.run([sys.executable, str(HERE / "eval_game.py"), "--game-only", "--endless",
                    "--danger", "6", "--action-source", "script", "--tag-prefix", "dist",
                    "--character", PROFILE["character_id"], "--weapon", PROFILE["starting_weapon"],
                    "--run-root", str(root), "--seeds", ",".join(map(str, seeds)),
                    "--parallel", str(game_parallel(parallel)), "--max-seconds", str(seconds),
                    "--watchdog", str(max(240, seconds * 4)), "--sample-every", "240" if until_wave else "60",
                    *(["--invulnerable"] if until_wave else []),
                    "--start-wave", "11" if elite_probe else "0",
                    "--json", str(path)], env=env, check=True)
    return path


def read_game(row, elite_probe, until_wave, profile, verified_retries):
    seed = row["seed"]
    if row["status"] != "ok" or not row["check_ok"]:
        raise ValueError(f"种子 {seed} 真机运行异常，{row['status']} {row['failure']}")
    summary = json.loads(Path(row["summary"]).read_text())
    config = summary["config"]
    expected = profile | {"seed": str(seed)}
    if elite_probe:
        expected.update(wave=11, max_ticks=240)
    if until_wave:
        expected.update(invulnerable=True)
    for key, value in expected.items():
        if config[key] != value:
            raise ValueError(f"种子 {seed} 配置不符，{key}={config[key]}")
    facts = summary["run_boot"]["facts"]
    if (not summary["ok"] or (summary["contract"], summary["obs"]["obs_size"]) not in FULL_LAYOUTS
            or summary["particles_rng"] or summary["incomplete_rows"] or summary["action"]["verify_mismatches"]
            or summary["progression"]["failures"] != verified_retries or facts["difficulty"] != 6
            or facts["character_found"] != profile["character_id"]
            or facts["starting_weapon"] != profile["starting_weapon"] or not facts["is_endless_run"]):
        raise ValueError(f"种子 {seed} 桥接校验失败，见 {row['summary']}")
    result = summary["distribution"]
    complete = summary["reason"] == "death" and result["dead"]
    if until_wave:
        complete = complete or (summary["reason"] == "wave_limit" and not result["dead"])
    if not complete and not (elite_probe and summary["reason"] == "tick_budget" and summary["ticks"] == 240):
        raise ValueError(f"种子 {seed} 未达到终止条件，检查 --max-seconds")
    for wave, counts in result["waves"].items():
        result["waves"][wave] = {ENEMY_IDS.get(k, k): v for k, v in counts.items()}
        if until_wave:
            detail = result["by_wave"][wave]
            detail["stats"] = {ENEMY_IDS.get(k, k): v for k, v in detail["stats"].items()}
    return result, config["max_ticks"]


def compile_sim(root):
    exe = root / "distribution_sim"
    subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++17", "-O2", "-Wno-comment",
                    "-ffp-contract=off", str(HERE / "distribution_sim.cpp"), "-o", str(exe)], check=True)
    return exe


def simulate(exe, seed, ticks, elite_probe):
    result = json.loads(subprocess.check_output([str(exe), str(seed), str(ticks), "11" if elite_probe else "1"]))
    if not result["dead"] and not elite_probe:
        raise ValueError(f"种子 {seed} 仿真未死亡，需增加 --max-seconds")
    return result


def collect(root, paths, elite_probe, until_wave):
    runs = [json.loads(path.read_text()) for path in paths]
    seeds = [seed for run in runs for seed in run["seeds"]]
    game_rows = [row for run in runs for row in run["game"]]
    if sorted(seeds) != sorted({r["seed"] for r in game_rows}) or len(seeds) != len(game_rows):
        raise ValueError("真机记录缺失或种子重复")
    exe = compile_sim(root)
    records = []
    for row in sorted(game_rows, key=lambda r: r["seed"]):
        game, ticks = read_game(row, elite_probe, until_wave, PROFILE, 0)
        start = time.perf_counter()
        if until_wave:
            sim = json.loads(subprocess.check_output(
                [str(exe), str(row["seed"]), str(ticks), "1", str(until_wave), str(int(PROFILE["order_hurts"]))]))
        else:
            sim = simulate(exe, row["seed"], ticks, elite_probe)
        records.append(dict(seed=row["seed"], game=game, sim=sim, game_s=row["wall_s"],
                            sim_s=time.perf_counter()-start))
    return records


def add_schedule(records, path):
    schedules = {}
    for line in path.read_text().splitlines():
        row = json.loads(line)
        key = row["seed"]
        if row["bosses"] or key in schedules or len(row["events"]) != 3:
            raise ValueError(f"精英计划重复或不完整，种子 {key}")
        schedules[key] = row["events"]
    for record in records:
        if len(record["sim"]["events"]) != 3:
            raise ValueError("仿真精英计划不完整")
        record["game"]["events"] = schedules[record["seed"]]


def method_lines(comparison):
    lines = ["", "## 出现率", "",
             "按至少出现一次的局数计算。分波统计只含进入该波的局。精英实际入场按战斗记录统计，若附精英计划则另列 Godot 开局测量。",
             "", "|事件|真机|仿真|相对差距|χ²|p 值|", "|---|---:|---:|---:|---:|"]
    for row in comparison.rates:
        if not min(row.sizes):
            lines.append(f"|{row.name}|—|—|—|—|—|")
            continue
        x, y = row.sizes
        gap = f"{row.gap:+.2%}" if row.game else "—"
        lines.append(f"|{row.name}|{round(row.game*x)}/{x} ({row.game:.2%})|"
                     f"{round(row.sim*y)}/{y} ({row.sim:.2%})|{gap}|{row.statistic:.4f}|{row.p:.4f}|")
    lines += ["", "## 样本量与统计功效", "",
              "每个种子是一对独立实验单位。按双侧 α=0.05、目标功效 80% 估算均值或占比的相对差异。"
              "以真机均值或占比为基数 B，配对差标准差为 s，N 为总局数。"
              "最小可检出相对差距为 (z₀.₉₇₅ + z₀.₈) × s / (B√N)，"
              "检测 15% 差距所需每侧总局数为 [(z₀.₉₇₅ + z₀.₈) × s / (0.15B)]² 向上取整。"
              "功效为在差异达到 15% 时，正态近似下越过双侧临界值的概率。",
              "",
              "按波或类别的比例用每局（分子 − 总体比例 × 分母）/ 平均分母计算线性化偏差，保留未进入该波的种子。"
              "总变差按 15 个百分点计算。K 类中必有一类差距至少为总变差除以 ⌊K/2⌋，故按最大标准差和这一保守下界估算，K>2 时按 K 次比较作 Bonferroni 校正。"
              "配对差恰为常数时，若两端有变异，改用两侧方差之和估算独立重采样功效。"
              "结构性零、单一类别、样本过少均列为缺值。罕见事件的估算对少数观测敏感。"
              "这些估算针对指定的均值或占比效应，分布检验的功效另取决于分布形状。",
              "", "|指标|每侧所需总局数|当前最小可检出差距|15% 差距的功效|估算方法|",
              "|---|---:|---:|---:|---|"]
    for row in comparison.power:
        numbers = f"{row.required}|{row.mde:.2%}|{row.power:.1%}" if row.required else "—|—|—"
        lines.append(f"|{row.name}|{numbers}|{row.method}|")
    return lines


def report(records, permutations):
    pairs = [(r["game"], r["sim"]) for r in records]
    comparison = Comparison(pairs, permutations, 609)
    if all(set(r["waves"]) == {"11"} for pair in pairs for r in pair):
        comparison.rate("精英实际入场", lambda r: any(k.startswith("elite_") for k in r["waves"]["11"]))
        lines = ["# 第 11 波精英入场核验", "", "直接从第 11 波开局，每局观察前 4 秒或至角色死亡，单独统计。"]
        return "\n".join(lines + method_lines(comparison)) + "\n"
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
        f"KS 比较经验分布，Pearson χ² 比较计数频数表或类别构成。计数取值超过十种或超过两种且均不重复时，按合并样本分位数分为 2 至 10 组。"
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
    lines.extend(method_lines(comparison))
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
    p.add_argument("--parallel", type=int, default=6, help="并行局数上限 6，Linux 可用内存低于 12 GiB 时等待")
    p.add_argument("--max-seconds", type=int)
    p.add_argument("--until-wave", type=int, default=0, help="双方开启调试无敌，统计到指定波次结束")
    p.add_argument("--permutations", type=int, default=9999)
    p.add_argument("--elite-probe", action="store_true", help="从第 11 波开始，单独核验前 4 秒精英入场率")
    p.add_argument("--schedule-oracle", type=Path, help="由 elite_schedule.gd 生成的开局精英计划 JSONL")
    source = p.add_mutually_exclusive_group()
    source.add_argument("--game-json", type=Path, nargs="+", help="读取一批或多批 eval_game.py 结果，重跑仿真")
    source.add_argument("--pairs", type=Path, help="从保存的 pairs.json 重算检验")
    args = p.parse_args()
    if args.until_wave < 0 or (args.until_wave and args.elite_probe):
        p.error("--until-wave 需为正数，且不可与 --elite-probe 同用")
    if args.max_seconds is None:
        args.max_seconds = 2100 if args.until_wave else 240
    root = args.run_root.resolve()
    root.mkdir(parents=True, exist_ok=True)
    if args.permutations < 1 or args.episodes < 2 or args.parallel < 1 or args.max_seconds < 1:
        p.error("至少需要两局，置换次数、并行度和时限须为正数")
    if args.pairs:
        records = json.loads(args.pairs.read_text())
    else:
        seeds = range(args.first_seed, args.first_seed + args.episodes)
        seconds = 4 if args.elite_probe else args.max_seconds
        paths = args.game_json or [run_game(root, seeds, args.parallel, seconds, args.elite_probe, args.until_wave)]
        records = collect(root, paths, args.elite_probe, args.until_wave)
    if args.schedule_oracle:
        add_schedule(records, args.schedule_oracle)
    if len(records) < 2 or len({r["seed"] for r in records}) != len(records):
        p.error("至少需要两对不同种子的记录")
    if not args.pairs:
        (root / "pairs.json").write_text(json.dumps(records, indent=2) + "\n")
    if args.until_wave or "by_wave" in records[0]["game"]:
        from wave_distribution import wave_report
        output = wave_report(records, args.permutations, args.until_wave)
    else:
        output = report(records, args.permutations)
    (root / "report.md").write_text(output, encoding="utf-8")


if __name__ == "__main__":
    main()
