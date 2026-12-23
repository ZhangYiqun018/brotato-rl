import argparse
import bisect
import csv
import json
from collections import defaultdict
from pathlib import Path

import numpy as np

from wave_distribution import wave_data


DIAGNOSTICS = ("hits", "damage_taken", "direct_damage", "acid_frames", "acid_pools",
               "structures", "pets", "burn_frames", "parts", "gold", "attack_speed", "shifts")


def signed_sums(values):
    totals = [0]
    for value in values:
        totals = [s + value for s in totals] + [s - value for s in totals]
    return totals


def paired_p(differences):
    observed = abs(sum(differences))
    if not observed:
        return 1.0
    values = [x for x in differences if x]
    if len(values) > 24:
        rng = np.random.default_rng(609)
        extreme = 0
        for _ in range(64):
            signs = 2 * rng.integers(2, size=(4096, len(values))) - 1
            extreme += int(np.count_nonzero(np.abs(signs @ values) >= observed))
        return (extreme + 1) / (64 * 4096 + 1)
    split = len(values) // 2
    left = signed_sums(values[:split])
    right = sorted(signed_sums(values[split:]))
    tail = sum(bisect.bisect_right(right, -observed - s) for s in left)
    return 2 * tail / (len(left) * len(right))


def holm(rows, column):
    adjusted = 0.0
    for i, row in enumerate(sorted(rows, key=lambda r: r["p"])):
        adjusted = max(adjusted, row["p"] * (len(rows) - i))
        row[column] = min(1.0, adjusted)


def metrics(wave):
    return dict(ticks=wave["ticks"], materials=wave["materials"], consumables=wave["consumables"],
                crates=wave["crates"], elites=wave["elites"], bosses=wave["bosses"],
                projectiles=wave["projectiles"], enemy_hp=sum(v[1] for v in wave["stats"].values()))


def episode_metrics(episode, until):
    completed = wave_data(episode, until)
    waves = [metrics(w) for w in episode["by_wave"].values()]
    totals = {key: sum(w[key] for w in waves) for key in waves[0]}
    details = [metrics(w) | {key: w[key] for key in DIAGNOSTICS} for w in completed]
    return [{"reached": len(waves), **totals}, *details]


def compare_characters(records, until):
    pairs = defaultdict(list)
    seen = set()
    for record in records:
        character = record["character"]
        key = (character, record["seed"])
        if key in seen:
            raise ValueError(f"重复配对 {key}")
        seen.add(key)
        game = episode_metrics(record["game"], until)
        sim = episode_metrics(record["sim"], until)
        # 整局包含死亡当波，逐波只比较两侧都完成的波次。
        for wave, (g, s) in enumerate(zip(game, sim)):
            for metric, value in g.items():
                pairs[character, wave, metric].append((value, s[metric]))

    groups = defaultdict(list)
    families = defaultdict(list)
    rows = []
    for (character, wave, metric), values in pairs.items():
        n = len(values)
        game, sim = map(sum, zip(*values))
        scale = n * (60 if metric == "ticks" else 1)
        row = dict(character=character, wave=wave or "all", metric="seconds" if metric == "ticks" else metric,
                   pairs=n, game=game/scale, sim=sim/scale, gap=sim/game - 1 if game else None,
                   p=paired_p([s - g for g, s in values]))
        rows.append(row)
        family = "diagnostics" if metric in DIAGNOSTICS else "wave" if wave else "episode"
        row["family"] = family
        groups[character, family].append(row)
        families[family].append(row)
    for group in groups.values():
        holm(group, "holm_character")
    for family in families.values():
        holm(family, "holm_all")
    return rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("pairs", type=Path)
    parser.add_argument("--csv", required=True, type=Path)
    args = parser.parse_args()
    records = json.loads(args.pairs.read_text())
    if not records:
        parser.error("缺少配对记录")
    rows = compare_characters(records, 20)
    with args.csv.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0])
        writer.writeheader()
        writer.writerows(rows)


if __name__ == "__main__":
    main()
