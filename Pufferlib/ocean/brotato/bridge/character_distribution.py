import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from compare_distribution import HERE, PROFILE, compile_sim, read_game
from eval_game import game_parallel, wait_for_game_memory
from wave_distribution import wave_data


ROSTER = {
    "gangster": "weapon_smg_1",
    "engineer": "weapon_wrench_1",
    "arsonist": "weapon_molotov_1",
    "beast_master": "none",
    "mad_scientist": "weapon_pistol_1",
    "time_shifter": "weapon_stick_1",
    "droid": "weapon_laser_gun_1",
    "brawler": "weapon_fist_1",
    "survivor": "weapon_hatchet_1",
    "variant": "weapon_pistol_1",
    "romantic": "weapon_smg_1",
    "builder": "weapon_smg_1",
    "technomage": "weapon_torch_1",
    "knight": "weapon_hammer_2",
    "ogre": "weapon_rock_1",
    "mage": "weapon_wand_1",
    "saver": "weapon_pistol_1",
    "sick": "weapon_smg_1",
    "doctor": "weapon_scissors_1",
    "ghost": "weapon_ghost_flint_1",
    "creature": "weapon_smg_1",
    "farmer": "weapon_stick_1",
    "one_arm": "weapon_slingshot_1",
    "veteran": "weapon_smg_1",
    "sailor": "weapon_trident_2",
    "wounded": "weapon_smg_1",
    "archaeologist": "weapon_revolver_1",
    "caveman": "weapon_hatchet_1",
    "poacher": "weapon_smg_1",
    "mutant": "weapon_shredder_1",
    "arms_dealer": "weapon_pistol_1",
    "baby": "weapon_wrench_1",
    "pacifist": "weapon_hand_1",
    "hiker": "weapon_hiking_stick_1",
    "buccaneer": "weapon_laser_gun_1",
    "cyborg": "weapon_wrench_1",
    "druid": "weapon_pruner_1",
    "jack": "weapon_laser_gun_1",
    "entrepreneur": "weapon_double_barrel_shotgun_1",
    "glutton": "weapon_pruner_1",
    "captain": "weapon_revolver_1",
    "renegade": "weapon_revolver_1",
    "vampire": "weapon_sharp_tooth_1",
    "curious": "weapon_pistol_1",
}


def play(root, path, seeds, parallel, roster):
    env = {k: v for k, v in os.environ.items() if not k.startswith("BROTATO_RL_")}
    env.update(BROTATO_RL_DISTRIBUTION="1", BROTATO_RL_CHARACTER_DISTRIBUTION="1",
               BROTATO_RL_UNTIL_WAVE="20", BROTATO_RL_SCRIPT_ACTIONS=PROFILE["script_actions"],
               BROTATO_RL_SCRIPT_HOLD_TICKS=str(PROFILE["script_hold_ticks"]))
    wait_for_game_memory()
    subprocess.run([sys.executable, str(HERE / "eval_game.py"), "--game-only", "--action-source",
                    "script", "--danger", "6", "--endless", "--invulnerable", "--characters",
                    ",".join(roster), "--weapons", ",".join(ROSTER[c] for c in roster), "--run-root", str(root),
                    "--seeds", ",".join(map(str, seeds)), "--parallel", str(game_parallel(parallel)),
                    "--max-seconds", "1600", "--watchdog", "4200", "--sample-every", "240",
                    "--tag-prefix", "r", "--json", str(path)], env=env, check=True)


def crate_retries(row):
    summary = json.loads(Path(row["summary"]).read_text())
    progression = summary["progression"]
    waves = summary["distribution"]["by_wave"].values()
    if progression["shop_buys"]:
        raise ValueError(f"出现脚本外的购买，见 {row['summary']}")
    if progression["shop_steals"] != sum(w["steals"] for w in waves):
        raise ValueError(f"偷窃次数不一致，见 {row['summary']}")
    if not progression["failures"]:
        return 0
    trace = Path(row["trace"])
    log = trace.with_name(trace.name.replace("rl_trace.", "smoke.").replace(".jsonl", ".log"))
    delays = log.read_text(errors="replace").count("RLBRIDGE: level-up action 30 failed: crate_button_delay_active")
    episode = summary["distribution"]
    completed = len(episode["waves"]) - episode["dead"]
    expected = sum(episode["by_wave"][str(i)]["crates"] for i in range(1, completed + 1))
    if progression["crate_recycles"] != expected:
        raise ValueError(f"延迟后完整波次的宝箱未全部回收，见 {log}")
    return delays


def read_samples(trace, waves):
    # enemy_respawned 的监听顺序早于进化处理，阵营取自战斗中已结算的 v7 观测。
    for wave in waves.values():
        wave.update(samples=0, mutants=0, mechs=0)
    for line in trace.read_text().splitlines():
        row = json.loads(line)
        if row["phase"] != 0 or row["wave_time_left"] <= 0:
            continue
        wave = waves[str(row["wave"])]
        obs = row["obs"]
        if not wave["samples"]:
            wave["evolution"] = round(obs[501] * 100)
            wave["weapon_damage"] = round(obs[83] * 10)
            wave["weapon_range"] = round(obs[84] * 2048)
        wave["samples"] += 1
        for camp in obs[518:557:7]:
            wave["mutants"] += camp < 0
            wave["mechs"] += camp > 0


def collect(row, character, exe):
    weapon = ROSTER[character]
    profile = PROFILE | {"character_id": "character_" + character, "sample_every": 240,
                         "starting_weapon": "" if weapon == "none" else weapon}
    retries = crate_retries(row)
    game, ticks = read_game(row, False, 20, profile, retries)
    read_samples(Path(row["trace"]), game["by_wave"])
    sim = json.loads(subprocess.check_output([str(exe), str(row["seed"]), str(ticks), "1", "20",
                                              str(int(profile["order_hurts"])), character, weapon]))
    for episode in (game, sim):
        wave_data(episode, 20)
    return dict(seed=row["seed"], character=character, weapon=weapon, retries=retries, game=game, sim=sim)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--run-root", required=True, type=Path)
    parser.add_argument("--game-json", type=Path)
    parser.add_argument("--first-seed", type=int, default=601)
    parser.add_argument("--episodes", type=int, default=16, help="每个角色每侧局数")
    parser.add_argument("--parallel", type=int, default=6)
    parser.add_argument("--characters", nargs="+", choices=ROSTER, default=list(ROSTER))
    args = parser.parse_args()
    if len(set(args.characters)) != len(args.characters):
        parser.error("--characters 角色重复")
    if args.episodes < 1:
        parser.error("--episodes 必须为正数")
    root = args.run_root.resolve()
    root.mkdir(parents=True, exist_ok=True)
    path = args.game_json or root / "game.json"
    seeds = list(range(args.first_seed, args.first_seed + len(args.characters) * args.episodes))
    if not args.game_json:
        play(root, path, seeds, args.parallel, args.characters)
    rows = sorted(json.loads(path.read_text())["game"], key=lambda row: row["seed"])
    if [row["seed"] for row in rows] != seeds:
        raise ValueError("种子范围不符或记录缺失")
    exe = compile_sim(root)
    records = [collect(row, character, exe) for row, character in zip(rows, args.characters * args.episodes, strict=True)]
    (root / "pairs.json").write_text(json.dumps(records, ensure_ascii=False) + "\n")


if __name__ == "__main__":
    main()
