from dataclasses import dataclass
from math import ceil, sqrt
from statistics import NormalDist

import numpy as np


@dataclass(frozen=True)
class Result:
    name: str
    game: float
    sim: float
    gap: float
    test: str
    statistic: float
    p: float
    sizes: tuple[int, int]
    detail: str


@dataclass(frozen=True)
class Power:
    name: str
    required: int
    mde: float
    power: float
    method: str


def sensitivity(name, x, y, reference, comparisons):
    n = len(x)
    sd = np.std(y - x, ddof=1)
    method = "配对"
    if sd == 0:
        sd = np.hypot(np.std(x, ddof=1), np.std(y, ddof=1))
        method = "独立近似"
    if sd == 0 or not np.isfinite(reference) or reference <= 0:
        return Power(name, 0, np.nan, np.nan, "无变异或基数为零")
    normal = NormalDist()
    critical = normal.inv_cdf(1 - 0.025 / comparisons)
    scale = sd / reference
    target = scale * (critical + normal.inv_cdf(0.8))
    shift = 0.15 * sqrt(n) / scale
    power = normal.cdf(shift - critical) + normal.cdf(-shift - critical)
    return Power(name, ceil((target / 0.15)**2), target / sqrt(n), power, method)


def relative(a, b):
    if a == 0:
        return np.inf if b else 0.0
    return (b - a) / a


def chi_square(a, b):
    n = a.sum(axis=1, keepdims=True)
    m = b.sum(axis=1, keepdims=True)
    denominator = n * m * (a + b)
    terms = np.divide((a*m - b*n)**2, denominator, out=np.zeros_like(a), where=denominator > 0)
    return terms.sum(axis=1)


class Comparison:
    def __init__(self, pairs, permutations, seed):
        self.pairs = pairs
        self.rows = []
        self.power = []
        self.rates = []
        self.swaps = np.random.default_rng(seed).integers(2, size=(permutations + 1, len(pairs))).astype(float)
        self.swaps[0] = 0

    def test(self, a, b, ks):
        left = a.sum(axis=0) + self.swaps @ (b - a)
        right = (a+b).sum(axis=0) - left
        if ks:
            stats = np.abs((left - right).cumsum(axis=1)).max(axis=1) / len(self.pairs)
        else:
            stats = chi_square(left, right)
        return stats[0], np.mean(stats >= stats[0] - 1e-12)

    def values(self, key):
        return np.asarray([[key(g), key(s)] for g, s in self.pairs], dtype=float).T

    def metric(self, name, key, ks):
        x, y = self.values(key)
        pooled = np.r_[x, y]
        pooled = pooled[np.isfinite(pooled)]
        cuts = np.unique(pooled)
        if not ks and (cuts.size > 10 or (cuts.size > 2 and cuts.size == pooled.size)):
            # 稀疏计数若每个取值自成一格，置换后 χ² 恒定。
            bins_n = min(10, max(2, len(self.pairs) // 5))
            cuts = np.unique(np.quantile(pooled, np.arange(1, bins_n+1)/bins_n, method="higher"))
        def bins(v):
            return np.eye(len(cuts)+1)[np.searchsorted(cuts, v), :-1]
        a, b = bins(x), bins(y)
        sizes = int(a.sum()), int(b.sum())
        if not min(sizes):
            self.missing(name, sizes)
            return
        stat, p = self.test(a, b, ks)
        g, s = np.nanmean(x), np.nanmean(y)
        self.rows.append(Result(name, g, s, relative(g, s), "KS" if ks else "χ²", stat, p, sizes, ""))
        if min(sizes) < 2:
            self.power.append(Power(name, 0, np.nan, np.nan, "样本过少"))
            return
        ix = np.nan_to_num(x - g) * len(x) / sizes[0]
        iy = np.nan_to_num(y - s) * len(y) / sizes[1]
        self.power.append(sensitivity(name, ix, iy, g, 1))

    def missing(self, name, sizes):
        self.rows.append(Result(name, np.nan, np.nan, np.nan, "χ²", np.nan, np.nan, sizes, "一侧无样本"))
        self.power.append(Power(name, 0, np.nan, np.nan, "一侧无样本"))

    def rate(self, name, key):
        self.metric(name, key, False)
        row = self.rows.pop()
        self.rates.append(row)

    def composition(self, name, key):
        counts = [[key(g), key(s)] for g, s in self.pairs]
        labels = sorted({k for pair in counts for group in pair for k in group})
        a, b = np.asarray([[[d.get(k, 0) for k in labels] for d in pair]
                           for pair in counts], dtype=float).transpose(1, 0, 2)
        sizes = int(a.sum()), int(b.sum())
        if not min(sizes):
            self.missing(name, sizes)
            return
        x, y = a.sum(axis=0)/sizes[0], b.sum(axis=0)/sizes[1]
        tv = 0.5 * np.abs(x-y).sum()
        stat, p = self.test(a, b, False)
        ix = (a - a.sum(axis=1, keepdims=True)*x) * len(a)/sizes[0]
        iy = (b - b.sum(axis=1, keepdims=True)*y) * len(b)/sizes[1]
        sufficient = min(np.count_nonzero(a.sum(axis=1)), np.count_nonzero(b.sum(axis=1))) >= 2
        if len(labels) == 1 or not sufficient:
            reason = "单一类别" if len(labels) == 1 else "样本过少"
            self.power.append(Power(name, 0, np.nan, np.nan, reason))
        else:
            # TV 至少为 δ 时，必有一类占比差至少为 δ / floor(类别数 / 2)。
            k = len(labels)
            worst = np.std(iy - ix, axis=0, ddof=1).argmax()
            self.power.append(sensitivity(name, ix[:, worst], iy[:, worst], 1 / (k // 2), 1 if k == 2 else k))
        parts = []
        for i, label in enumerate(labels):
            gap = relative(x[i], y[i])
            left = np.column_stack((a[:, i], a.sum(axis=1) - a[:, i]))
            right = np.column_stack((b[:, i], b.sum(axis=1) - b[:, i]))
            _, category_p = self.test(left, right, False)
            if sufficient and len(labels) > 1:
                self.power.append(sensitivity(f"{name} · {label}", ix[:, i], iy[:, i], x[i], 1))
            parts.append(f"{label} {int(a[:, i].sum())} / {int(b[:, i].sum())} 次，"
                         f"{x[i]:.2%} / {y[i]:.2%}（{gap:+.2%}，p={category_p:.4f}）")
        self.rows.append(Result(name, np.nan, np.nan, tv, "χ²", stat, p, sizes, "。".join(parts)))

    def compute(self):
        self.metric("到达波次", lambda r: len(r["waves"]), False)
        self.metric("存活时间（秒）", lambda r: r["ticks"] / 60, True)
        self.metric("材料掉落量", lambda r: r["materials"], False)
        self.metric("消耗品次数（不含宝箱）", lambda r: r["consumables"], False)
        self.metric("宝箱次数", lambda r: r["crates"], False)
        self.metric("实受伤害", lambda r: r["damage"], True)
        self.rate("宝箱", lambda r: r["crates"] > 0)
        self.rate("消耗品（不含宝箱）", lambda r: r["consumables"] > 0)
        self.rate("精英实际入场", lambda r: any(k.startswith("elite_") for d in r["waves"].values() for k in d))
        self.rate("evil_mob 全局", lambda r: any(d.get("evil_mob", 0) for d in r["waves"].values()))
        self.rate("looter 全局", lambda r: any(d.get("looter", 0) for d in r["waves"].values()))
        if all("events" in r for pair in self.pairs for r in pair):
            self.metric("首批计划精英数", lambda r: sum(t == 0 for _, t, _ in r["events"]), False)
            for index in range(3):
                self.rate(f"第 {index + 1} 场计划精英", lambda r: r["events"][index][1] == 0)
        for w in sorted({k for pair in self.pairs for r in pair for k in r["waves"]}, key=int):
            def count(r):
                return sum(r["waves"][w].values()) if w in r["waves"] else np.nan
            self.metric(f"第 {w} 波生成数", count, False)
            self.rate(f"第 {w} 波 evil_mob", lambda r: r["waves"][w].get("evil_mob", 0) > 0
                      if w in r["waves"] else np.nan)
            self.composition(f"第 {w} 波敌人构成", lambda r: r["waves"].get(w, {}))
        self.composition("商店道具稀有度", lambda r: r["items"])
        self.composition("商店武器稀有度", lambda r: r["weapons"])
        return self.rows
