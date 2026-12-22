import math

import numpy as np

from distribution_stats import Comparison


METRICS = {
    "count": "生成数", "composition": "种类", "elites": "精英", "bosses": "首领",
    "horde": "敌群波", "evil_mob": "evil_mob", "materials": "材料",
    "consumables": "消耗品（不含箱）", "crates": "宝箱", "projectiles": "敌方弹幕",
    "seconds": "战斗秒数", "hp": "出生生命", "damage": "出生伤害",
    "matched_hp": "同类生命", "matched_damage": "同类伤害",
}
CONTINUOUS = {"seconds", "hp", "damage", "matched_hp", "matched_damage"}


def wave_data(episode, until):
    last = len(episode["waves"]) if episode["dead"] else until
    expected = {str(i) for i in range(1, last + 1)}
    if last > until or set(episode["by_wave"]) != expected or set(episode["waves"]) != expected:
        raise ValueError("无敌测量未完整覆盖指定波次")
    result = []
    for n in range(1, last+1):
        wave = episode["by_wave"][str(n)]
        if not wave["invulnerable"] or wave.get("dropped", 0):
            raise ValueError(f"第 {n} 波无敌关闭或弹幕池溢出")
        kinds = episode["waves"][str(n)]
        count = sum(kinds.values())
        if {k: v[0] for k, v in wave["stats"].items()} != kinds:
            raise ValueError(f"第 {n} 波出生属性与生成计数不符")
        result.append(wave | {"count": count, "composition": kinds, "evil_mob": kinds.get("evil_mob", 0),
                              "seconds": wave["ticks"] / 60,
                              "hp": sum(v[1] for v in wave["stats"].values())/count if count else np.nan,
                              "damage": sum(v[2] for v in wave["stats"].values())/count if count else np.nan})
    for field in ("ticks", "materials", "consumables", "crates"):
        if sum(w[field] for w in result) != episode[field]:
            raise ValueError(f"逐波 {field} 与整局不一致")
    if any("damage_taken" in w for w in result):
        if sum(w["damage_taken"] for w in result) != episode["damage"]:
            raise ValueError("逐波受伤量与整局不一致")
    return result[:-1] if episode["dead"] else result


def estimate(pairs, permutations):
    test = Comparison(pairs, permutations, 609)
    if len(pairs) <= 12:
        states = np.arange(1 << len(pairs))[:, None]
        test.swaps = ((states >> np.arange(len(pairs))) & 1).astype(float)
    return test


def compare_waves(records, until, permutations):
    pairs = [(wave_data(r["game"], until), wave_data(r["sim"], until)) for r in records]
    complete = [(a, b) for a, b in pairs if min(len(a), len(b)) == until]
    if len(complete) < 2:
        raise ValueError("至少需要两对完整通关指定波次的样本")
    waves = []
    for index in range(until):
        test = estimate([(a[index], b[index]) for a, b in pairs if index < min(len(a), len(b))], permutations)
        if index >= 20:
            for a, b in test.pairs:
                common = sorted(a["stats"].keys() & b["stats"].keys())
                for side in (a, b):
                    for key, col in (("matched_hp", 1), ("matched_damage", 2)):
                        means = [side["stats"][k][col] / side["stats"][k][0] for k in common]
                        side[key] = np.mean(means) if means else np.nan
        for key in METRICS:
            if key == "composition":
                test.composition(key, lambda w: w["composition"])
            elif index >= 20 or key == "seconds" or key not in CONTINUOUS:
                test.metric(key, lambda w: w[key], key in CONTINUOUS)
        waves.append({row.name: row for row in test.rows})
    overall = estimate(complete, permutations)
    for key in METRICS:
        if key != "composition" and (key == "seconds" or key not in CONTINUOUS):
            overall.metric(key, lambda ws: sum(w[key] for w in ws), key in CONTINUOUS)
    return waves, overall


def gap_text(gap):
    return "∞" if math.isinf(gap) else f"{gap:+.2%}"


def measurement_table(lines, comparisons, fields, first):
    lines += ["", "|波次|对数|" + "|".join(METRICS[k] for k in fields) + "|",
              "|---:|---:|" + "---:|"*len(fields)]
    for n, rows in enumerate(comparisons[first-1:], first):
        cells = []
        for key in fields:
            r = rows[key]
            means = "TV" if key == "composition" else f"{r.game:.2f}/{r.sim:.2f}"
            cells.append(f"{means} · {gap_text(r.gap)} · {r.p:.4f}")
        lines.append(f"|{n}|{rows['count'].sizes[0]}|" + "|".join(cells) + "|")


def stat_samples(lines, records, until):
    lines += ["", "## 无尽属性抽样", "",
              "按波次和种类列出双方各自遇到的首个实体。样本来自双方均遇到该类敌人的最小种子，"
              "每个实体取出生最大生命与当前基础攻击伤害。", "",
              "|波次|种类|种子 真机/仿真|生命 真机/仿真|伤害 真机/仿真|", "|---:|---|---:|---:|---:|"]
    for n in range(21, until + 1):
        sides = []
        for side in ("game", "sim"):
            samples = {}
            for r in sorted(records, key=lambda entry: entry["seed"]):
                if any(len(r[k]["waves"]) - int(r[k]["dead"]) < n for k in ("game", "sim")):
                    continue
                other = "sim" if side == "game" else "game"
                for kind, values in r[side]["by_wave"][str(n)]["stats"].items():
                    if kind not in r[other]["by_wave"][str(n)]["stats"]:
                        continue
                    samples.setdefault(kind, (r["seed"], *values[3:]))
            sides.append(samples)
        for kind in sorted(set(sides[0]) | set(sides[1])):
            cols = [" / ".join(str(s.get(kind, ("—",)*3)[i]) for s in sides) for i in range(3)]
            lines.append(f"|{n}|{kind}|" + "|".join(cols) + "|")


def reach_interval(records, draws):
    games, sims = np.asarray([[len(r["game"]["waves"]), len(r["sim"]["waves"])] for r in records]).T
    n = len(records)
    ratio = sims.mean() / games.mean()
    scale = np.std(sims - ratio * games, ddof=1) / games.mean()
    required = max(2, math.ceil((1.959963984540054 * scale / 0.05) ** 2)) if scale else 0
    rng = np.random.default_rng(609)
    gaps = []
    for start in range(0, draws, 2048):
        indices = rng.integers(n, size=(min(draws-start, 2048), n))
        gaps.append(sims[indices].sum(axis=1) / games[indices].sum(axis=1) - 1)
    lo, hi = np.quantile(np.concatenate(gaps), [0.025, 0.975])
    return lo, hi, required


def reach_comparison(records, permutations):
    runs = estimate([(r["game"], r["sim"]) for r in records], permutations)
    runs.metric("到达波次", lambda ep: len(ep["waves"]), False)
    runs.metric("完成指定波次的比例", lambda ep: int(not ep["dead"]), False)
    runs.metric("存活秒数", lambda ep: ep["ticks"] / 60, True)
    return runs.rows


def wave_report(records, permutations, until):
    until = until or max(len(r["game"]["by_wave"]) for r in records)
    comparisons, overall = compare_waves(records, until, permutations)
    n = len(records)
    tests = [(i, r) for i, rows in enumerate(comparisons, 1) for r in rows.values()]
    flagged = [(i, r) for i, r in tests if abs(r.gap) > 0.15 or r.p < 0.05]
    lines = [f"# 危险 6 无敌脚本第 1 至 {until} 波对比", "",
             f"真机与仿真各 {n} 局。平均耗时为真机 {np.mean([r['game_s'] for r in records]):.1f} 秒、"
             f"仿真 {np.mean([r['sim_s'] for r in records]):.2f} 秒。"
             "角色为 Demon，初始武器 Ghost Scepter I。无尽模式、全解锁、无敌、区域 0。"
             "每波按东南西北循环移动，每 90 帧转向。升级选首项，回收宝箱，首次商店重掷一次，不购买。",
             "", f"逐波共 {len(tests)} 项，差距超过 15% 的有 {sum(abs(r.gap)>0.15 for _,r in tests)} 项，"
             f"未校正 p<0.05 的有 {sum(r.p<0.05 for _,r in tests)} 项。"
             f"对全部逐波检验作 Bonferroni 校正后有 {sum(r.p<0.05/len(tests) for _,r in tests)} 项显著。",
             "", f"每波纳入双方均完成该波的配对，死亡当波及之后不计。整局合计使用全部完成的 {len(overall.pairs)} 对。"]
    for r in records:
        for side, name in (("game", "真机"), ("sim", "仿真")):
            run = r[side]
            if run["dead"]:
                lines.append(f"- {name}种子 {r['seed']} 在第 {len(run['waves'])} 波死亡，累计损血 {run['damage']} 点。")
    lines += ["", "## 全部对局", "",
              f"到达波次包含死亡当波，存活时间累计至死亡或完成第 {until} 波。", "",
              "|指标|真机均值|仿真均值|差距|检验|统计量|p|",
              "|---|---:|---:|---:|---|---:|---:|"]
    for r in reach_comparison(records, permutations):
        lines.append(f"|{r.name}|{r.game:.4f}|{r.sim:.4f}|{gap_text(r.gap)}|{r.test}|"
                     f"{r.statistic:.4f}|{r.p:.4f}|")
    lo, hi, required = reach_interval(records, 200000)
    lines += ["", f"以整对种子为单位自助重采样 200,000 次，取均值比减一的第 2.5 和 97.5 百分位，"
              f"平均到达波次相对差距的 95% 区间为 [{lo:+.2%}, {hi:+.2%}]。"]
    if required:
        lines += ["", "按当前配对方差用 Delta 法估算，以 95% 区间半宽 5 个百分点为目标，"
                  f"需约 {required} 对，还需 {max(0, required-n)} 对。"]
    else:
        lines += ["", "配对残差没有变异，暂不估算所需对数。"]
    lines += ["", "## 完整对局合计", "",
             "|指标|真机均值|仿真均值|差距|检验|统计量|p|15% 所需局数/侧|最小可检出差距|当前功效|",
             "|---|---:|---:|---:|---|---:|---:|---:|---:|---:|"]
    for r, power in zip(overall.rows, overall.power, strict=True):
        estimate_text = f"{power.required}|{power.mde:.2%}|{power.power:.1%}" if power.required else "—|—|—"
        lines.append(f"|{METRICS[r.name]}|{r.game:.3f}|{r.sim:.3f}|{gap_text(r.gap)}|{r.test}|"
                     f"{r.statistic:.4f}|{r.p:.4f}|{estimate_text}|")
    if not any(w["crates"] for pair in overall.pairs for ws in pair for w in ws):
        upper = 1 - 0.05 ** (1 / len(overall.pairs))
        lines += ["", f"双方完整局均无宝箱。按每局是否出现宝箱计算，单侧 95% 发生率上界为 {upper:.2%}。"
                  "观测基数为零，15% 相对差距的功效和所需局数无法从这些对局估计。"]
    lines += ["", "## 检验方法", "",
              "按种子配对，交换整局标签。计数和种类构成用 Pearson χ²。"
              "时间、生命与伤害用双样本 KS。"
              + f"每项至多 12 对时枚举所有交换，其余随机置换 {permutations} 次。",
              "计数取值超过十种或超过两种且均不重复时按合并分位数分箱，箱数取每侧局数除以 5 向下取整后限制在 2 至 10。"
              "每一项的统计单位是种子。同波同种类的属性先按该类实体求均值，再对两侧共有的种类等权平均。",
              "均值差距按（仿真 − 真机）/ 真机计算，真机为零且仿真非零记 ∞。构成采用总变差距离 TV。"
              "功效按双侧 α=0.05、80% 目标功效的配对均值正态近似估算，"
              "最小相对差距为 2.802 × 配对差标准差 /（真机均值 × √局数），稀有计数估算受少量观测影响。",
              "", "## 逐波结果", "",
              "单元格依次为真机均值/仿真均值、相对差距、未校正 p 值。精英、首领和特殊敌人按实际入场计数，"
              "敌群波为该波发生率，时长为战斗计时器运行帧数除以 60。弹幕按发射量计。"]
    measurement_table(lines, comparisons, ("count", "composition", "seconds", "projectiles"), 1)
    measurement_table(lines, comparisons, ("elites", "bosses", "horde", "evil_mob"), 1)
    measurement_table(lines, comparisons, ("materials", "consumables", "crates"), 1)
    if until > 20:
        lines += ["", "属性先在每局每波内按所有入场实体求均值，再跨种子比较。种类占比会影响均值。"]
        measurement_table(lines, comparisons, ("hp", "damage", "matched_hp", "matched_damage"), 21)
    lines += ["", "## 超过 15% 或 p<0.05 的逐波指标", "",
              "|波次|指标|差距|检验|统计量|p|", "|---:|---|---:|---|---:|---:|"]
    for i, r in flagged:
        lines.append(f"|{i}|{METRICS[r.name]}|{gap_text(r.gap)}|{r.test}|{r.statistic:.4f}|{r.p:.4f}|")
    lines += ["", "## 各波敌人构成", "", "每种敌人依次为真机/仿真总数、占比、相对差距及该类对其余种类的 p 值。", ""]
    for i, rows in enumerate(comparisons, 1):
        lines.append(f"- 第 {i} 波　{rows['composition'].detail}")
    if until > 20:
        stat_samples(lines, records, until)
    return "\n".join(lines).replace("+inf%", "∞") + "\n"
