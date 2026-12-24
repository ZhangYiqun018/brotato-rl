#!/usr/bin/env python3
from __future__ import annotations

import ast
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

PUFFER_DIR = Path(__file__).resolve().parents[1]
TOOLS_DIR = PUFFER_DIR / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import brotato_train_meta  # noqa: E402
import brotato_train_sync  # noqa: E402

NOTEBOOK_PATH = PUFFER_DIR / "colab" / "brotato_train.ipynb"
META_TOOL = TOOLS_DIR / "brotato_train_meta.py"

FULL_CSV_HEADER = (
    "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,"
    "episode_length,endless_wave,loss_total,loss_policy,loss_value,"
    "loss_entropy,kl,clipfrac,vram_used_gb,vram_total_gb,gpu_percent,"
    "perf_wave1,perf_snapshot,episode_return_wave1,episode_return_snapshot,"
    "snapshot_starts,start_wave_mean,lr,ent_coef,"
    "shop_actions,shop_budget_hit_rate,"
    "rew_kill,rew_wave,rew_death,rew_buy,rew_upgrade,rew_shaping,"
    "sps_decisions,sps_frames,episode_length_decisions,episode_length_frames,"
    "rew_gold,rw_clamp_loss,rw_clamp_frac\n"
)


def _strip_magic_lines(src: str) -> str:
    cleaned = []
    for line in src.splitlines(keepends=True):
        stripped = line.lstrip()
        if stripped.startswith("!") or stripped.startswith("%"):
            cleaned.append("\n")
        else:
            cleaned.append(line)
    return "".join(cleaned)


def _run_meta(*args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(META_TOOL), "--puffer-dir", str(PUFFER_DIR), *args],
        capture_output=True,
        text=True,
        check=check,
    )


class TestBrotatoColabNotebook(unittest.TestCase):
    def test_notebook_json_ast_and_v3_defaults(self) -> None:
        nb = json.loads(NOTEBOOK_PATH.read_text(encoding="utf-8"))
        self.assertGreaterEqual(nb["nbformat"], 4)
        self.assertIsInstance(nb["cells"], list)
        self.assertGreaterEqual(len(nb["cells"]), 9)

        code_cells: list[str] = []
        for idx, cell in enumerate(nb["cells"]):
            self.assertIn(cell["cell_type"], ("markdown", "code"))
            src = "".join(cell["source"])
            if cell["cell_type"] == "code":
                ast.parse(_strip_magic_lines(src), filename=f"brotato_train.ipynb:cell_{idx}")
                code_cells.append(src)

        param_ns: dict[str, object] = {}
        exec(compile(code_cells[0], "brotato_train.ipynb:cell_1", "exec"), param_ns)
        self.assertEqual(param_ns["CONFIG_PATH"], "config/brotato_d6_endless_v3.ini")
        self.assertTrue((PUFFER_DIR / str(param_ns["CONFIG_PATH"])).is_file())

        presets = param_ns["CONFIG_PRESETS"]
        self.assertIsInstance(presets, dict)
        self.assertEqual(presets["demon_v3"], "config/brotato_d6_endless_v3.ini")
        self.assertEqual(presets["all74_v3"], "config/brotato_d6_endless_all74_v3.ini")
        self.assertEqual(presets["all74_allzones_v3"], "config/brotato_d6_endless_all74_allzones_v3.ini")
        self.assertEqual(presets["demon_v2"], "config/brotato_d6_endless_v2.ini")
        for cfg_rel in presets.values():
            self.assertTrue((PUFFER_DIR / cfg_rel).is_file(), f"missing preset config: {cfg_rel}")

        self.assertEqual(param_ns["CHARACTER_MODE"], "config")
        for opt_key in (
            "ZONE",
            "ZONES",
            "ACTION_REPEAT",
            "SHOP_ACTION_BUDGET",
            "SHOP_LOCK_TOGGLE_CAP",
            "CHECKPOINT_INTERVAL",
            "HORIZON",
            "GAMMA",
            "GAE_LAMBDA",
            "VTRACE",
            "LEARNING_RATE",
            "ENT_COEF",
            "CLIP_COEF",
            "VF_COEF",
            "VF_CLIP_COEF",
            "MAX_GRAD_NORM",
            "TOTAL_AGENTS",
            "MINIBATCH_SIZE",
            "EVAL_SEEDS",
            "EVAL_DANGER",
            "EVAL_ENDLESS",
        ):
            self.assertIsNone(param_ns[opt_key], f"{opt_key} must default to None to respect CONFIG_PATH")

        joined = "\n".join(code_cells)
        self.assertIn("brotato_d6_endless_all74_v3.ini", joined)
        self.assertIn("brotato_d6_endless_v2.ini", joined)
        self.assertIn("build_train_overrides", joined)
        self.assertIn("resolve_gpu_concurrency", joined)
        self.assertIn("resolve_eval_plan", joined)
        self.assertIn("format_eval_ranked_table", joined)
        self.assertIn("--chars-csv", joined)
        self.assertIn("_chars.csv", joined)
        self.assertIn("rw_clamp_warning", joined)
        self.assertIn("multi_character_summary", joined)

        cell8 = code_cells[7]
        self.assertIn("brotato_gpu_eval.py", cell8)
        self.assertIn('"--config", CONFIG_PATH', cell8)
        self.assertIn("format_eval_ranked_table", cell8)

    def test_v3_all74_v2_config_resolution_and_override_isolation(self) -> None:
        v3 = brotato_train_meta.resolve_effective_config(PUFFER_DIR, "config/brotato_d6_endless_v3.ini")
        self.assertTrue(v3["is_v3"])
        self.assertFalse(v3["is_multi_character"])
        self.assertEqual(v3["character"], "demon")
        self.assertEqual(v3["starting_weapon"], "weapon_ghost_scepter")
        self.assertAlmostEqual(v3["gamma"], 0.9995, places=6)
        self.assertEqual(v3["vtrace"], 1)
        self.assertAlmostEqual(v3["learning_rate"], 0.0025, places=6)
        self.assertAlmostEqual(v3["ent_coef"], 0.0005, places=6)
        self.assertAlmostEqual(v3["min_ent_coef_ratio"], 0.25, places=6)
        self.assertAlmostEqual(v3["menu_ent_mult"], 10.0, places=6)
        self.assertEqual(v3["action_repeat"], 2)
        self.assertEqual(v3["shop_action_budget"], 64)
        self.assertEqual(v3["shop_lock_toggle_cap"], 1)
        self.assertEqual(v3["rw_concave"], 1)
        self.assertEqual(v3["rw_anchor_init"], 1)
        self.assertEqual(v3["rw_dmg_norm"], 1)
        self.assertAlmostEqual(v3["rw_wave_drip_max"], 0.20, places=6)
        self.assertAlmostEqual(v3["rw_terminal_phi_cap"], 0.20, places=6)

        all74 = brotato_train_meta.resolve_effective_config(PUFFER_DIR, "config/brotato_d6_endless_all74_v3.ini")
        self.assertTrue(all74["is_v3"])
        self.assertTrue(all74["is_multi_character"])
        self.assertEqual(all74["characters_raw"], "all")
        self.assertEqual(len(all74["roster_characters"]), 74)
        self.assertEqual(all74["roster_weighting"], "adaptive")
        self.assertAlmostEqual(all74["gamma"], 0.9995, places=6)
        self.assertEqual(all74["vtrace"], 1)
        self.assertEqual(all74["action_repeat"], 2)
        self.assertEqual(all74["shop_lock_toggle_cap"], 1)
        self.assertAlmostEqual(all74["ent_coef"], 0.0005, places=6)
        self.assertAlmostEqual(all74["min_ent_coef_ratio"], 0.25, places=6)
        self.assertAlmostEqual(all74["menu_ent_mult"], 10.0, places=6)
        self.assertEqual(all74["rw_anchor_init"], 1)
        self.assertFalse(all74["is_multi_zone"])
        self.assertEqual(all74["zones"], [0])

        allzones = brotato_train_meta.resolve_effective_config(
            PUFFER_DIR, "config/brotato_d6_endless_all74_allzones_v3.ini"
        )
        self.assertTrue(allzones["is_v3"])
        self.assertTrue(allzones["is_multi_character"])
        self.assertEqual(len(allzones["roster_characters"]), 74)
        self.assertTrue(allzones["is_multi_zone"])
        self.assertEqual(allzones["zones_raw"], "all")
        self.assertEqual(allzones["zones"], [0, 1, 2])
        self.assertEqual(allzones["roster_weighting"], "adaptive")
        self.assertEqual(allzones["action_repeat"], 2)
        self.assertEqual(allzones["shop_lock_toggle_cap"], 1)
        self.assertAlmostEqual(allzones["menu_ent_mult"], 10.0, places=6)
        self.assertEqual(allzones["rw_anchor_init"], 1)

        with tempfile.TemporaryDirectory(prefix="bt_f30_zones_cfg_") as td:
            bad_cfg = Path(td) / "bad_zones.ini"
            bad_cfg.write_text("[env]\nzones = 0,3\n", encoding="utf-8")
            with self.assertRaises(ValueError):
                brotato_train_meta.resolve_effective_config(PUFFER_DIR, str(bad_cfg))

        v2 = brotato_train_meta.resolve_effective_config(PUFFER_DIR, "config/brotato_d6_endless_v2.ini")
        self.assertFalse(v2["is_v3"])
        self.assertFalse(v2["is_multi_character"])
        self.assertEqual(v2["action_repeat"], 1)
        self.assertEqual(v2["vtrace"], 0)
        self.assertAlmostEqual(v2["gamma"], 0.999, places=6)
        self.assertAlmostEqual(v2["menu_ent_mult"], 1.0, places=6)

        empty_overrides = {
            "checkpoint_interval": None,
            "zone": None,
            "action_repeat": None,
            "shop_action_budget": None,
            "shop_lock_toggle_cap": None,
            "horizon": None,
            "gamma": None,
            "gae_lambda": None,
            "vtrace": None,
            "learning_rate": None,
            "ent_coef": None,
            "menu_ent_mult": None,
            "clip_coef": None,
            "vf_coef": None,
            "vf_clip_coef": None,
            "max_grad_norm": None,
        }
        self.assertEqual(
            brotato_train_meta.build_train_overrides(v3, empty_overrides, character_mode="config"),
            [],
        )
        self.assertEqual(
            brotato_train_meta.build_train_overrides(all74, empty_overrides, character_mode="config"),
            [],
        )
        self.assertEqual(
            brotato_train_meta.build_train_overrides(allzones, {**empty_overrides, "zones": None}, character_mode="config"),
            [],
        )
        self.assertEqual(
            brotato_train_meta.build_train_overrides(allzones, {**empty_overrides, "zone": 1, "zones": None}, character_mode="config"),
            ["--env.zone=1", "--env.zones="],
        )
        self.assertEqual(
            brotato_train_meta.build_train_overrides(all74, {**empty_overrides, "zones": "0,2"}, character_mode="config"),
            ["--env.zones=0,2"],
        )

        explicit_args = brotato_train_meta.build_train_overrides(
            all74,
            {**empty_overrides, "learning_rate": 0.001, "action_repeat": 1, "checkpoint_interval": 50},
            character_mode="fixed",
            selected_character="bull",
            selected_weapon="none",
        )
        self.assertIn("--base.checkpoint_interval=50", explicit_args)
        self.assertIn("--env.action_repeat=1", explicit_args)
        self.assertIn("--train.learning_rate=0.001", explicit_args)
        self.assertIn("--env.character=bull", explicit_args)
        self.assertIn("--env.starting_weapon=none", explicit_args)
        self.assertIn("--env.characters=", explicit_args)

    def test_gpu_vram_budget_and_divisibility_l4_and_a100(self) -> None:
        layout = brotato_train_meta.read_layout(PUFFER_DIR)
        state_bytes = brotato_train_meta.read_state_bytes(PUFFER_DIR)
        self.assertEqual(layout["obs_size"], 875)
        self.assertEqual(layout["actions"], 56)

        l4 = brotato_train_meta.resolve_gpu_concurrency(
            cuda_arch="sm_89",
            gpu_mem_mib=23034,
            obs_size=layout["obs_size"],
            actions=layout["actions"],
            state_bytes=state_bytes,
            cfg_total_agents=8192,
            cfg_horizon=128,
            cfg_minibatch_size=65536,
        )
        self.assertEqual(l4["total_agents"], 8192)
        self.assertEqual(l4["horizon"], 128)
        self.assertEqual(l4["minibatch_size"], 65536)
        self.assertEqual(l4["num_minibatches"], 16)
        self.assertEqual(l4["minibatch_segments"], 512)
        self.assertTrue(l4["vram_fits"])
        self.assertGreater(l4["vram_estimate"]["estimated_total_gib"], 16.0)
        self.assertLess(l4["vram_estimate"]["estimated_total_gib"], 22.0)

        a100_40 = brotato_train_meta.resolve_gpu_concurrency(
            cuda_arch="sm_80",
            gpu_mem_mib=40960,
            obs_size=layout["obs_size"],
            actions=layout["actions"],
            state_bytes=state_bytes,
            cfg_total_agents=8192,
            cfg_horizon=128,
            cfg_minibatch_size=65536,
        )
        self.assertEqual(a100_40["total_agents"], 12288)
        self.assertEqual(a100_40["minibatch_size"], 98304)
        self.assertEqual(a100_40["num_minibatches"], 16)
        self.assertTrue(a100_40["vram_fits"])

        a100_40_16k = brotato_train_meta.resolve_gpu_concurrency(
            cuda_arch="sm_80",
            gpu_mem_mib=40960,
            obs_size=layout["obs_size"],
            actions=layout["actions"],
            state_bytes=state_bytes,
            cfg_total_agents=8192,
            cfg_horizon=128,
            cfg_minibatch_size=65536,
            total_agents_override=16384,
        )
        self.assertEqual(a100_40_16k["total_agents"], 16384)
        self.assertEqual(a100_40_16k["minibatch_size"], 131072)
        self.assertTrue(a100_40_16k["vram_fits"])

        a100_80 = brotato_train_meta.resolve_gpu_concurrency(
            cuda_arch="sm_80",
            gpu_mem_mib=81920,
            obs_size=layout["obs_size"],
            actions=layout["actions"],
            state_bytes=state_bytes,
            cfg_total_agents=8192,
            cfg_horizon=128,
            cfg_minibatch_size=65536,
        )
        self.assertEqual(a100_80["total_agents"], 16384)
        self.assertEqual(a100_80["minibatch_size"], 131072)
        self.assertTrue(a100_80["vram_fits"])

        with self.assertRaises(ValueError):
            brotato_train_meta.resolve_gpu_concurrency(
                cuda_arch="sm_89",
                gpu_mem_mib=23034,
                obs_size=layout["obs_size"],
                actions=layout["actions"],
                state_bytes=state_bytes,
                cfg_total_agents=8192,
                cfg_horizon=128,
                cfg_minibatch_size=65536,
                total_agents_override=12288,
            )

        with self.assertRaises(ValueError):
            brotato_train_meta.resolve_gpu_concurrency(
                cuda_arch="sm_89",
                gpu_mem_mib=23034,
                obs_size=layout["obs_size"],
                actions=layout["actions"],
                state_bytes=state_bytes,
                cfg_total_agents=8192,
                cfg_horizon=128,
                cfg_minibatch_size=65536,
                horizon_override=100,
            )

        with self.assertRaises(ValueError):
            brotato_train_meta.resolve_gpu_concurrency(
                cuda_arch="sm_89",
                gpu_mem_mib=23034,
                obs_size=layout["obs_size"],
                actions=layout["actions"],
                state_bytes=state_bytes,
                cfg_total_agents=8192,
                cfg_horizon=128,
                cfg_minibatch_size=65536,
                minibatch_size_override=50000,
            )

        with self.assertRaises(ValueError):
            brotato_train_meta.resolve_gpu_concurrency(
                cuda_arch="sm_89",
                gpu_mem_mib=23034,
                obs_size=layout["obs_size"],
                actions=layout["actions"],
                state_bytes=state_bytes,
                cfg_total_agents=8192,
                cfg_horizon=128,
                cfg_minibatch_size=65536,
                minibatch_size_override=38400,
            )

    def test_v3_metrics_clamp_warning_and_all74_chars_csv_summary(self) -> None:
        layout = brotato_train_meta.read_layout(PUFFER_DIR)
        all_chars = list(layout["characters"])
        self.assertEqual(len(all_chars), 74)

        with tempfile.TemporaryDirectory(prefix="bt_f22_report_") as td:
            root = Path(td)

            # 1. Construct realistic 74-character chars.csv (72 covered with perf_wave1, 2 logged with 0 wave1).
            chars_lines = ["epoch,agent_steps,character,episodes,wave1_episodes,perf_wave1,episode_return,weight\n"]
            expected_perf: dict[str, float] = {}
            for idx, cname in enumerate(all_chars):
                if idx < 72:
                    pw1_epoch1 = round(1.0 + idx * 0.25, 4)
                    pw1_epoch2 = round(1.5 + idx * 0.25, 4)
                    chars_lines.append(f"1,1048576,{cname},4,4,{pw1_epoch1},2.5,0.0135\n")
                    if idx == 0:
                        # Latest epoch has empty perf_wave1; must retain last valid value from epoch 1.
                        chars_lines.append(f"2,2097152,{cname},1,0,,1.0,0.0250\n")
                        expected_perf[cname] = pw1_epoch1
                    else:
                        chars_lines.append(f"2,2097152,{cname},6,5,{pw1_epoch2},3.5,0.0135\n")
                        expected_perf[cname] = pw1_epoch2
                else:
                    chars_lines.append(f"1,1048576,{cname},0,0,,,0.0135\n")
            chars_csv = root / "all74_v3_chars.csv"
            chars_csv.write_text("".join(chars_lines), encoding="utf-8")

            # 2. v3 zero-clamp metrics CSV.
            metrics_ok = root / "all74_v3_ok_metrics.csv"
            metrics_ok.write_text(
                FULL_CSV_HEADER
                + "1048576,1,12.0,610000,64,2.4,24,1.8,900,2.4,0.2,0.02,0.18,1.8,0.01,0.03,18.9,22.0,96,"
                + "2.4,,1.8,,0,1.0,0.0025,0.0008,15.0,0.025,0.3,0.45,-0.7,0.0,0.0,0.1,610000,1205000,455,900,"
                + "0.18,0.000000,0.000000\n"
                + "2097152,2,24.0,630000,72,3.1,31,2.6,1020,3.1,0.18,0.01,0.17,1.7,0.01,0.02,19.1,22.0,97,"
                + "3.1,,2.6,,0,1.0,0.0024,0.0008,18.0,0.075,0.4,0.90,-0.7,0.0,0.0,0.2,630000,1245000,515,1020,"
                + "0.26,0.002000,0.001000\n",
                encoding="utf-8",
            )
            out_ok = root / "report_ok.json"
            res_ok = _run_meta(
                "smoke-report",
                "--csv", str(metrics_ok),
                "--chars-csv", str(chars_csv),
                "--out", str(out_ok),
                "--run-id", "all74_v3_ok",
                "--gpu-name", "NVIDIA L4",
                "--cuda-arch", "sm_89",
                "--config-path", "config/brotato_d6_endless_all74_v3.ini",
                "--character", "all",
                "--starting-weapon", "auto",
                "--difficulty", "6",
                "--endless", "1",
            )
            self.assertEqual(res_ok.stderr.strip(), "")
            rep_ok = json.loads(res_ok.stdout)
            self.assertTrue(rep_ok["is_v3_config"])
            self.assertFalse(rep_ok["rw_clamp_warning"])
            self.assertIsNone(rep_ok["rw_clamp_warning_message"])
            self.assertAlmostEqual(rep_ok["sps_decisions_mean"], 620000.0, places=2)
            self.assertAlmostEqual(rep_ok["sps_frames_mean"], 1225000.0, places=2)
            self.assertAlmostEqual(rep_ok["shop_budget_hit_rate_mean"], 0.05, places=6)
            self.assertAlmostEqual(rep_ok["shop_budget_hit_rate_last"], 0.075, places=6)
            self.assertAlmostEqual(rep_ok["rew_gold_mean"], 0.22, places=6)
            self.assertAlmostEqual(rep_ok["rew_gold_last"], 0.26, places=6)
            self.assertAlmostEqual(rep_ok["rw_clamp_loss_max"], 0.002, places=6)
            self.assertAlmostEqual(rep_ok["rw_clamp_frac_max"], 0.001, places=6)

            mc = rep_ok["multi_character_summary"]
            self.assertIsNotNone(mc)
            self.assertEqual(mc["expected_characters"], 74)
            self.assertEqual(mc["characters_logged"], 74)
            self.assertEqual(mc["characters_covered"], 72)
            sorted_expected = sorted(expected_perf.items(), key=lambda kv: (kv[1], kv[0]))
            vals_expected = [v for _, v in sorted_expected]
            self.assertAlmostEqual(mc["perf_wave1_mean"], sum(vals_expected) / len(vals_expected), places=3)
            self.assertAlmostEqual(mc["perf_wave1_median"], brotato_train_meta._quantile(vals_expected, 0.50), places=3)
            self.assertAlmostEqual(mc["perf_wave1_p10"], brotato_train_meta._quantile(vals_expected, 0.10), places=3)
            self.assertEqual([x["character"] for x in mc["bottom5"]], [k for k, _ in sorted_expected[:5]])
            top5_expected = sorted(expected_perf.items(), key=lambda kv: (-kv[1], kv[0]))[:5]
            self.assertEqual([x["character"] for x in mc["top5"]], [k for k, _ in top5_expected])

            # 3. v3 clamp_loss > 0.01 must trigger loud warning on stderr while keeping stdout valid JSON.
            metrics_warn = root / "v3_warn_metrics.csv"
            metrics_warn.write_text(
                FULL_CSV_HEADER
                + "1048576,1,12.0,610000,64,2.4,24,1.8,900,2.4,0.2,0.02,0.18,1.8,0.01,0.03,18.9,22.0,96,"
                + "2.4,,1.8,,0,1.0,0.0025,0.0008,15.0,0.025,0.3,0.45,-0.7,0.0,0.0,0.1,610000,1205000,455,900,"
                + "0.18,0.025000,0.012000\n",
                encoding="utf-8",
            )
            out_warn = root / "report_warn.json"
            res_warn = _run_meta(
                "smoke-report",
                "--csv", str(metrics_warn),
                "--out", str(out_warn),
                "--run-id", "v3_warn",
                "--gpu-name", "NVIDIA L4",
                "--cuda-arch", "sm_89",
                "--config-path", "config/brotato_d6_endless_v3.ini",
                "--character", "demon",
                "--starting-weapon", "weapon_ghost_scepter",
                "--difficulty", "6",
                "--endless", "1",
            )
            rep_warn = json.loads(res_warn.stdout)
            self.assertTrue(rep_warn["rw_clamp_warning"])
            self.assertIn("rw_clamp_loss", rep_warn["rw_clamp_warning_message"])
            self.assertIn("[WARN]", res_warn.stderr)

            # 4. v2 config with clamp_loss > 0.01 must NOT trigger v3 warning.
            out_v2 = root / "report_v2.json"
            res_v2 = _run_meta(
                "smoke-report",
                "--csv", str(metrics_warn),
                "--out", str(out_v2),
                "--run-id", "v2_no_warn",
                "--gpu-name", "NVIDIA L4",
                "--cuda-arch", "sm_89",
                "--config-path", "config/brotato_d6_endless_v2.ini",
                "--character", "demon",
                "--starting-weapon", "weapon_ghost_scepter",
                "--difficulty", "6",
                "--endless", "1",
            )
            rep_v2 = json.loads(res_v2.stdout)
            self.assertFalse(rep_v2["is_v3_config"])
            self.assertFalse(rep_v2["rw_clamp_warning"])
            self.assertEqual(res_v2.stderr.strip(), "")

    def test_sync_from_drive_pulls_chars_csv_and_eval_plan_ranking(self) -> None:
        with tempfile.TemporaryDirectory(prefix="bt_f22_sync_") as td:
            root = Path(td)
            local_ckpt = root / "local_ckpt"
            local_log = root / "local_log"
            drive_ckpt = root / "drive_ckpt"
            drive_log = root / "drive_log"
            drive_ckpt.mkdir()
            drive_log.mkdir()

            (drive_log / "all74_run_metrics.csv").write_text("agent_steps\n1\n", encoding="utf-8")
            (drive_log / "all74_run.ini").write_text("[env]\ncharacters = all\n", encoding="utf-8")
            (drive_log / "all74_run_chars.csv").write_text(
                "epoch,agent_steps,character,episodes,wave1_episodes,perf_wave1,episode_return,weight\n"
                "1,1048576,demon,4,4,3.5,2.0,0.5\n",
                encoding="utf-8",
            )
            syncer = brotato_train_sync.DriveSyncer(
                local_ckpt_dir=local_ckpt,
                drive_ckpt_dir=drive_ckpt,
                local_log_dir=local_log,
                drive_log_dir=drive_log,
                run_id="all74_run",
            )
            pulled = syncer.sync_from_drive(pull_latest_ckpt=False, timeout_sec=15.0)
            self.assertEqual(
                pulled["pulled_logs"],
                ["all74_run_metrics.csv", "all74_run.ini", "all74_run_chars.csv"],
            )
            self.assertTrue((local_log / "all74_run_chars.csv").is_file())

        all74_cfg = brotato_train_meta.resolve_effective_config(PUFFER_DIR, "config/brotato_d6_endless_all74_v3.ini")
        plan_all = brotato_train_meta.resolve_eval_plan(
            cfg=all74_cfg,
            eval_characters="auto",
            eval_seeds=None,
            eval_action_mode="argmax,sample",
            eval_danger=None,
            eval_endless=None,
            eval_zone=None,
        )
        self.assertEqual(plan_all["characters"], "all")
        self.assertTrue(plan_all["is_multi_eval"])
        self.assertEqual(plan_all["seeds"], 8)
        self.assertEqual(plan_all["action_modes"], ["argmax", "sample"])
        self.assertEqual(plan_all["danger"], 6)
        self.assertTrue(plan_all["endless"])

        v3_cfg = brotato_train_meta.resolve_effective_config(PUFFER_DIR, "config/brotato_d6_endless_v3.ini")
        plan_single = brotato_train_meta.resolve_eval_plan(
            cfg=v3_cfg,
            eval_characters="auto",
            eval_seeds=None,
            eval_action_mode="argmax",
            eval_danger=None,
            eval_endless=None,
            eval_zone=None,
        )
        self.assertEqual(plan_single["characters"], "demon")
        self.assertFalse(plan_single["is_multi_eval"])
        self.assertEqual(plan_single["seeds"], 16)
        self.assertEqual(plan_single["action_modes"], ["argmax"])

        sample_report = {
            "config": {
                "action_mode": "argmax",
                "action_repeat": 2,
                "shop_action_budget": 64,
                "shop_lock_toggle_cap": 2,
            },
            "overall": {
                "characters": 3,
                "macro_mean_wave": 5.0,
                "pooled_median_wave": 5.0,
                "pooled_p90_wave": 8.0,
                "max_wave": 9.0,
            },
            "summary": [
                {
                    "character_name": "bull",
                    "weapon_id": "none",
                    "episodes_usable": 8,
                    "episodes_total": 8,
                    "mean_wave": 3.5,
                    "median_wave": 3.0,
                    "p90_wave": 5.0,
                    "max_wave": 6.0,
                    "mean_survival_s": 120.0,
                    "win_rate": 0.0,
                },
                {
                    "character_name": "demon",
                    "weapon_id": "weapon_ghost_scepter",
                    "episodes_usable": 8,
                    "episodes_total": 8,
                    "mean_wave": 7.5,
                    "median_wave": 7.0,
                    "p90_wave": 9.0,
                    "max_wave": 9.0,
                    "mean_survival_s": 310.0,
                    "win_rate": 0.0,
                },
                {
                    "character_name": "knight",
                    "weapon_id": "weapon_sword",
                    "episodes_usable": 8,
                    "episodes_total": 8,
                    "mean_wave": 4.0,
                    "median_wave": 4.0,
                    "p90_wave": 6.0,
                    "max_wave": 6.0,
                    "mean_survival_s": 150.0,
                    "win_rate": 0.0,
                },
            ],
        }
        table = brotato_train_meta.format_eval_ranked_table(sample_report, sort_by="mean_wave")
        self.assertIn("action_repeat=2", table)
        self.assertIn("shop_budget=64", table)
        self.assertIn("lock_cap=2", table)
        self.assertLess(table.index("| 1 | demon |"), table.index("| 2 | knight |"))
        self.assertLess(table.index("| 2 | knight |"), table.index("| 3 | bull |"))


if __name__ == "__main__":
    unittest.main()
