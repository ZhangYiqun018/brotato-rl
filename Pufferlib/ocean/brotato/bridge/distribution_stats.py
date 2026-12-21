from dataclasses import dataclass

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
        if not ks and cuts.size > 10:
            cuts = np.unique(np.quantile(pooled, np.arange(1, 11)/10, method="higher"))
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

    def missing(self, name, sizes):
        self.rows.append(Result(name, np.nan, np.nan, np.nan, "χ²", np.nan, np.nan, sizes, "一侧无样本"))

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
        parts = []
        for i, label in enumerate(labels):
            gap = relative(x[i], y[i])
            def versus_rest(table):
                return np.column_stack((table[:, i], table.sum(axis=1) - table[:, i]))
            _, category_p = self.test(versus_rest(a), versus_rest(b), False)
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
        for w in sorted({k for pair in self.pairs for r in pair for k in r["waves"]}, key=int):
            def count(r):
                return sum(r["waves"][w].values()) if w in r["waves"] else np.nan
            self.metric(f"第 {w} 波生成数", count, False)
            self.composition(f"第 {w} 波敌人构成", lambda r: r["waves"].get(w, {}))
        self.composition("商店道具稀有度", lambda r: r["items"])
        self.composition("商店武器稀有度", lambda r: r["weapons"])
        return self.rows
