#!/usr/bin/env python3
from __future__ import annotations

import gzip
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest

PUFFER_DIR = Path(__file__).resolve().parents[1]
TOOLS_DIR = PUFFER_DIR / "tools"
POLICY_DIR = PUFFER_DIR / "ocean" / "brotato" / "policy"

for _p in (str(TOOLS_DIR), str(POLICY_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import brotato_a100_cluster  # noqa: E402
import brotato_gpu_eval  # noqa: E402
import brotato_train_meta  # noqa: E402
import export_policy  # noqa: E402


class TestBrotatoA100Cluster(unittest.TestCase):
    def test_vram_planning_and_divisibility_40gb_and_80gb_a100(self) -> None:
        layout = brotato_train_meta.read_layout(PUFFER_DIR)
        state_bytes = brotato_train_meta.read_state_bytes(PUFFER_DIR)
        self.assertEqual(state_bytes, 1691488)
        self.assertEqual(layout["obs_size"], 875)
        self.assertEqual(layout["actions"], 56)
        self.assertEqual(layout["layout_hash"], brotato_train_meta.V8_STRUCTURAL_LAYOUT_HASH)

        plan_40 = brotato_a100_cluster.recommend_cluster_concurrency(
            gpu_count=8,
            gpu_mem_mib=40960,
            obs_size=layout["obs_size"],
            actions=layout["actions"],
            state_bytes=state_bytes,
            horizon=128,
            snapshot_pool_size=128,
            async_enabled=True,
            bf16=True,
            hidden_size=256,
            num_layers=2,
            throughput_profile="balanced",
            total_agents_override=None,
            minibatch_size_override=None,
            strict_vram=True,
        )
        self.assertEqual(plan_40["total_agents_per_gpu"], 16384)
        self.assertEqual(plan_40["cluster_total_agents"], 131072)
        self.assertEqual(plan_40["minibatch_size_per_gpu"], 131072)
        self.assertEqual(plan_40["num_minibatches"], 16)
        self.assertTrue(plan_40["vram_fits"])
        self.assertGreater(plan_40["vram_estimate"]["snapshot_pool_gib"], 0.15)
        self.assertLessEqual(plan_40["vram_estimate"]["estimated_total_gib"], 40.0)

        plan_80_bal = brotato_a100_cluster.recommend_cluster_concurrency(
            gpu_count=8,
            gpu_mem_mib=81920,
            obs_size=layout["obs_size"],
            actions=layout["actions"],
            state_bytes=state_bytes,
            horizon=128,
            snapshot_pool_size=128,
            async_enabled=True,
            bf16=True,
            hidden_size=256,
            num_layers=2,
            throughput_profile="balanced",
            total_agents_override=None,
            minibatch_size_override=None,
            strict_vram=True,
        )
        self.assertEqual(plan_80_bal["total_agents_per_gpu"], 16384)
        self.assertEqual(plan_80_bal["recommended_max_total_agents"], 32768)
        self.assertEqual(plan_80_bal["cluster_total_agents"], 131072)

        plan_80_max = brotato_a100_cluster.recommend_cluster_concurrency(
            gpu_count=8,
            gpu_mem_mib=81920,
            obs_size=layout["obs_size"],
            actions=layout["actions"],
            state_bytes=state_bytes,
            horizon=128,
            snapshot_pool_size=128,
            async_enabled=True,
            bf16=True,
            hidden_size=256,
            num_layers=2,
            throughput_profile="max",
            total_agents_override=None,
            minibatch_size_override=None,
            strict_vram=True,
        )
        self.assertEqual(plan_80_max["total_agents_per_gpu"], 32768)
        self.assertEqual(plan_80_max["cluster_total_agents"], 262144)
        self.assertEqual(plan_80_max["minibatch_size_per_gpu"], 262144)
        self.assertEqual(plan_80_max["num_minibatches"], 16)
        self.assertTrue(plan_80_max["vram_fits"])
        self.assertLessEqual(plan_80_max["vram_estimate"]["estimated_total_gib"], 80.0)

        with self.assertRaises(ValueError):
            brotato_a100_cluster.recommend_cluster_concurrency(
                gpu_count=8,
                gpu_mem_mib=40960,
                obs_size=layout["obs_size"],
                actions=layout["actions"],
                state_bytes=state_bytes,
                horizon=128,
                snapshot_pool_size=128,
                async_enabled=True,
                bf16=True,
                hidden_size=256,
                num_layers=2,
                throughput_profile="balanced",
                total_agents_override=32768,
                minibatch_size_override=None,
                strict_vram=True,
            )

        with self.assertRaises(ValueError):
            brotato_a100_cluster.validate_divisibility(16384, 128, 100000, True)

        with self.assertRaises(ValueError):
            brotato_a100_cluster.validate_divisibility(16384, 124, 124 * 1024, True)

    def test_seed_offset_in_train_meta_and_allzones_config(self) -> None:
        cfg = brotato_train_meta.resolve_effective_config(
            PUFFER_DIR, "config/brotato_d6_endless_all74_allzones_v3.ini"
        )
        self.assertEqual(cfg["seed_offset"], 0)
        self.assertEqual(cfg["zones"], [0, 1, 2])
        self.assertEqual(cfg["shop_lock_toggle_cap"], 1)
        self.assertAlmostEqual(cfg["menu_ent_mult"], 10.0, places=6)
        overrides = brotato_train_meta.build_train_overrides(
            cfg, {"seed_offset": 250000, "menu_ent_mult": 15.0}
        )
        self.assertIn("--env.seed_offset=250000", overrides)
        self.assertIn("--train.menu_ent_mult=15.0", overrides)

        script = str(TOOLS_DIR / "brotato_a100_cluster.py")
        res_lr = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "ablate",
                "--preset",
                "v32_lr_ent_sweep",
                "--sim-gpus",
                "8",
                "--sim-mem-mib",
                "40960",
                "--sim-arch",
                "sm_80",
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        lr_trials = json.loads(res_lr.stdout)["trials"]
        self.assertEqual(len(lr_trials), 8)
        lr_by_name = {t["name"]: t for t in lr_trials}
        self.assertIn("--train.menu_ent_mult=1.0", lr_by_name["lr25e4_ent5e4_ment1"]["cmd"])
        self.assertIn("--train.menu_ent_mult=10.0", lr_by_name["lr25e4_ent5e4_ment10"]["cmd"])
        self.assertIn("--train.menu_ent_mult=20.0", lr_by_name["lr25e4_ent5e4_ment20"]["cmd"])

    def test_cli_probe_build_ablate_train_dry_run(self) -> None:
        script = str(TOOLS_DIR / "brotato_a100_cluster.py")

        res_probe = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "probe",
                "--sim-gpus",
                "8",
                "--sim-mem-mib",
                "81920",
                "--sim-arch",
                "sm_80",
                "--throughput-profile",
                "max",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        probe_out = json.loads(res_probe.stdout)
        self.assertEqual(probe_out["gpu_count"], 8)
        self.assertEqual(probe_out["sm_arch"], "sm_80")
        self.assertEqual(probe_out["plan"]["total_agents_per_gpu"], 32768)
        self.assertEqual(probe_out["plan"]["cluster_total_agents"], 262144)

        res_build = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "build",
                "--arch",
                "sm_80",
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        build_out = json.loads(res_build.stdout)
        self.assertEqual(build_out["ptxas_fast_compile"], "mid")
        self.assertIn("--arch=sm_80", build_out["build_cmd"])
        self.assertEqual(build_out["expected_obs_size"], 875)
        self.assertEqual(build_out["expected_actions"], 56)

        res_build_full = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "build",
                "--arch",
                "sm_80",
                "--full-opt",
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        self.assertEqual(json.loads(res_build_full.stdout)["ptxas_fast_compile"], "0")

        res_abl = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "ablate",
                "--preset",
                "v32_seed_stability",
                "--sim-gpus",
                "8",
                "--sim-mem-mib",
                "40960",
                "--sim-arch",
                "sm_80",
                "--stop-at-steps",
                "500000000",
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        abl_out = json.loads(res_abl.stdout)
        self.assertEqual(len(abl_out["trials"]), 8)
        self.assertEqual([t["gpu_offset"] for t in abl_out["trials"]], [0] * 8)
        self.assertEqual([t["assigned_gpu_ids"] for t in abl_out["trials"]], [[i] for i in range(8)])
        self.assertEqual([t["cuda_visible_devices"] for t in abl_out["trials"]], [str(i) for i in range(8)])
        self.assertIn("--base.gpu_offset=0", abl_out["trials"][3]["cmd"])
        self.assertIn("--base.eval_episodes=0", abl_out["trials"][3]["cmd"])
        self.assertIn("--env.seed_offset=300000", abl_out["trials"][3]["cmd"])
        self.assertIn("--train.gpus=1", abl_out["trials"][3]["cmd"])

        res_abl_2g = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "ablate",
                "--preset",
                "v32_reward_sweep",
                "--gpus-per-trial",
                "2",
                "--sim-gpus",
                "8",
                "--sim-mem-mib",
                "40960",
                "--sim-arch",
                "sm_80",
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        abl_2g = json.loads(res_abl_2g.stdout)
        self.assertEqual(
            [t["assigned_gpu_ids"] for t in abl_2g["trials"][:4]],
            [[0, 1], [2, 3], [4, 5], [6, 7]],
        )
        self.assertEqual([t["wave"] for t in abl_2g["trials"]], [0, 0, 0, 0, 1, 1, 1, 1])
        self.assertIn("--base.gpu_offset=0", abl_2g["trials"][0]["cmd"])
        self.assertIn("--train.gpus=2", abl_2g["trials"][0]["cmd"])

        res_tr = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "train",
                "--run-id",
                "a100_main_test",
                "--sim-gpus",
                "8",
                "--sim-mem-mib",
                "81920",
                "--sim-arch",
                "sm_80",
                "--resume",
                "auto",
                "--stop-at-steps",
                "4000000000",
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        tr_out = json.loads(res_tr.stdout)
        self.assertEqual(tr_out["gpus"], 8)
        self.assertEqual(tr_out["assigned_gpu_ids"], [0, 1, 2, 3, 4, 5, 6, 7])
        self.assertEqual(tr_out["cuda_visible_devices"], "0,1,2,3,4,5,6,7")
        self.assertEqual(tr_out["cluster_total_agents"], 131072)
        cmd = tr_out["cmd"]
        self.assertIn("--train.gpus=8", cmd)
        self.assertIn("--base.gpu_offset=0", cmd)
        self.assertIn("--base.eval_episodes=0", cmd)
        self.assertIn("--config=config/brotato_d6_endless_all74_allzones_v3.ini", cmd)
        self.assertIn("--env.snapshot_pool_size=128", cmd)
        self.assertIn("--env.snapshot_start_prob=0.25", cmd)
        self.assertIn("--base.load_model_path=auto", cmd)

    def test_stop_at_steps_graceful_sigint_monitor_integration(self) -> None:
        if os.name == "nt":
            self.skipTest("POSIX process-group SIGINT monitor runs on Linux/WSL")
        with tempfile.TemporaryDirectory(prefix="bt_a100_stop_") as td:
            root = Path(td)
            metrics_csv = root / "logs" / "brotato" / "stop_trial_metrics.csv"
            ckpt_bin = root / "checkpoints" / "brotato" / "stop_trial" / "0000000000005000.bin"
            worker_py = root / "fake_trainer.py"
            worker_py.write_text(
                "\n".join(
                    [
                        "import pathlib, signal, sys, time",
                        "metrics = pathlib.Path(sys.argv[1])",
                        "ckpt = pathlib.Path(sys.argv[2])",
                        "metrics.parent.mkdir(parents=True, exist_ok=True)",
                        "ckpt.parent.mkdir(parents=True, exist_ok=True)",
                        "stop_flag = False",
                        "def on_sig(signum, frame):",
                        "    global stop_flag",
                        "    stop_flag = True",
                        "signal.signal(signal.SIGINT, on_sig)",
                        "metrics.write_text('agent_steps,epoch,sps,perf_wave1,episode_return_wave1,shop_actions,rw_clamp_loss\\n', encoding='utf-8')",
                        "step = 0",
                        "for ep in range(1, 50):",
                        "    step += 1000",
                        "    with metrics.open('a', encoding='utf-8') as f:",
                        "        f.write(f'{step},{ep},1200000.0,3.2,1.5,12.0,0.0\\n')",
                        "        f.flush()",
                        "    if stop_flag:",
                        "        ckpt.write_bytes(b'CKPT_FINAL_OK')",
                        "        sys.exit(0)",
                        "    time.sleep(0.05)",
                        "sys.exit(2)",
                    ]
                )
                + "\n",
                encoding="utf-8",
            )

            res = brotato_a100_cluster.run_process_with_step_stop(
                cmd=[sys.executable, str(worker_py), str(metrics_csv), str(ckpt_bin)],
                cwd=root,
                metrics_csv=metrics_csv,
                stop_at_steps=3000,
                poll_interval_s=0.05,
                grace_timeout_s=10.0,
                stdout_log=root / "worker.log",
                env=None,
            )
            self.assertEqual(res["returncode"], 0)
            self.assertTrue(res["stop_signal_sent"])
            self.assertIsNotNone(res["last_agent_steps"])
            self.assertGreaterEqual(int(res["last_agent_steps"]), 3000)
            self.assertTrue(ckpt_bin.is_file())
            self.assertEqual(ckpt_bin.read_bytes(), b"CKPT_FINAL_OK")

    def test_ablation_leaderboard_and_return_bundle_under_10mb(self) -> None:
        layout = brotato_train_meta.read_layout(PUFFER_DIR)
        chars = list(layout["characters"])
        self.assertEqual(len(chars), 74)

        with tempfile.TemporaryDirectory(prefix="bt_a100_bundle_") as td:
            root = Path(td)
            metrics_a = root / "trial_a_metrics.csv"
            metrics_b = root / "trial_b_metrics.csv"
            chars_csv = root / "trial_a_chars.csv"
            eff_ini = root / "trial_a.ini"

            header = (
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
            metrics_a.write_text(
                header
                + "500000000,100,120.0,4200000.0,1000,8.5,120,4.2,900,8.5,0.1,0.01,0.05,1.2,0.01,0.05,36.2,40.0,99.0,"
                + "8.5,12.0,4.2,6.0,100,2.0,0.002,0.0005,18.5,0.01,0.5,2.0,-0.7,0,0,1.2,4200000,8400000,450,900,0.4,0.0002,0.0001\n",
                encoding="utf-8",
            )
            metrics_b.write_text(
                header
                + "500000000,100,125.0,4000000.0,1000,6.2,95,2.8,700,6.2,0.1,0.01,0.05,1.1,0.01,0.05,36.2,40.0,99.0,"
                + "6.2,9.0,2.8,4.0,100,2.0,0.002,0.0005,11.0,0.02,0.4,1.2,-0.7,0,0,0.8,4000000,8000000,350,700,0.2,0.0030,0.0010\n",
                encoding="utf-8",
            )
            chars_csv.write_text(
                "epoch,agent_steps,character,episodes,wave1_episodes,perf_wave1,episode_return,weight\n"
                + "\n".join(f"100,500000000,{c},50,40,{4.0 + (i % 10)},2.5,{1.0 / 74.0:.8f}" for i, c in enumerate(chars))
                + "\n",
                encoding="utf-8",
            )
            eff_ini.write_text("# effective ini\n[env]\nzones = all\n", encoding="utf-8")

            def _make_eval_reports(base_wave: float) -> list[dict]:
                reps = []
                for z in (0, 1, 2):
                    summary = []
                    episodes = {}
                    for idx, cname in enumerate(chars):
                        w = round(base_wave + (idx % 12) * 0.5 + z * 0.25, 2)
                        summary.append(
                            {
                                "character_id": f"character_{cname}",
                                "character_name": cname,
                                "character_index": idx,
                                "mean_wave": w,
                            }
                        )
                        episodes[f"character_{cname}"] = [
                            {"seed": 1, "waves_reached": w, "status": "ok"},
                            {"seed": 2, "waves_reached": w + 1.0, "status": "ok"},
                        ]
                    reps.append(
                        {
                            "config": {"zone": z, "action_mode": "argmax"},
                            "overall": {
                                "characters": len(chars),
                                "macro_mean_wave": round(sum(r["mean_wave"] for r in summary) / len(summary), 2),
                                "pooled_median_wave": round(base_wave + 3.0, 2),
                                "pooled_p90_wave": round(base_wave + 5.5, 2),
                                "max_wave": round(base_wave + 7.0, 2),
                            },
                            "summary": summary,
                            "episodes": episodes,
                        }
                    )
                return reps

            ev_a = brotato_a100_cluster.aggregate_eval_reports(_make_eval_reports(7.0))
            ev_b = brotato_a100_cluster.aggregate_eval_reports(_make_eval_reports(5.0))
            self.assertEqual(ev_a["characters"], 74)
            self.assertEqual(ev_a["zones"], [0, 1, 2])
            self.assertGreater(ev_a["macro_mean_wave"], ev_b["macro_mean_wave"])
            self.assertEqual(len(ev_a["bottom10"]), 10)
            self.assertIsNotNone(ev_a["p10_wave"])
            self.assertIsNotNone(ev_a["p50_wave"])
            self.assertIsNotNone(ev_a["p90_wave"])

            md_text, ranked = brotato_a100_cluster.render_ablation_leaderboard(
                title="test leaderboard",
                entries=[
                    {
                        "name": "trial_b",
                        "status": "ok",
                        "train_metrics": brotato_a100_cluster.summarize_metrics_csv_tail(metrics_b),
                        "eval": ev_b,
                    },
                    {
                        "name": "trial_a",
                        "status": "ok",
                        "train_metrics": brotato_a100_cluster.summarize_metrics_csv_tail(metrics_a),
                        "eval": ev_a,
                    },
                ],
            )
            self.assertEqual(ranked[0]["name"], "trial_a")
            self.assertIn("Bottom-10", md_text)
            self.assertIn("rw_clamp_loss", md_text)
            self.assertIn("trial_a", md_text)

            # Build a real checkpoint matching live schema and export policy.json.gz + return bundle (<10 MB).
            core_schema = export_policy.read_core_schema(core_dir=PUFFER_DIR / "ocean" / "brotato")
            weight_layout = export_policy.build_layout(
                int(layout["obs_size"]),
                256,
                2,
                int(layout["actions"]),
                False,
                encoder_cfg=core_schema.constants.get("brotato_encoder"),
            )
            n_floats = export_policy.trainer_checkpoint_floats(weight_layout)
            ckpt_path = root / "0000000500000000.bin"
            # Deterministic compressible weights resembling trained float32 checkpoints.
            vals = [((i % 251) - 125) * 0.001 for i in range(n_floats)]
            ckpt_path.write_bytes(struct.pack(f"<{n_floats}f", *vals))
            Path(str(ckpt_path) + ".meta.json").write_text(
                json.dumps(
                    {
                        "env_name": "brotato",
                        "run_id": "bundle_test",
                        "base_commit": layout["base_commit"],
                        "layout_hash": layout["layout_hash"],
                        "obs_size": layout["obs_size"],
                        "actions": layout["actions"],
                        "num_atns": layout["num_atns"],
                        "hidden_size": 256,
                        "num_layers": 2,
                        "global_step": 500000000,
                        "action_repeat": 2,
                        "shop_lock_toggle_cap": 2,
                    },
                    indent=2,
                )
                + "\n",
                encoding="utf-8",
            )
            # Large .state sidecar must NEVER be packed into the <10 MB return bundle.
            Path(str(ckpt_path) + ".state").write_bytes(b"\x55" * (12 * 1024 * 1024))

            policy_gz = root / "policy.json.gz"
            cfg_abs = PUFFER_DIR / "config" / "brotato_d6_endless_all74_allzones_v3.ini"
            exp = brotato_a100_cluster.export_policy_gz(PUFFER_DIR, ckpt_path, cfg_abs, policy_gz)
            self.assertTrue(policy_gz.is_file())
            with gzip.open(policy_gz, "rb") as gz:
                pol_obj = json.loads(gz.read().decode("utf-8"))
            self.assertEqual(pol_obj["layout"]["obs_size"], 875)
            self.assertEqual(pol_obj["layout"]["actions"], 56)
            self.assertGreater(exp["compressed_bytes"], 0)

            eval_md = root / "eval_summary.md"
            eval_js = root / "eval_summary.json"
            eval_md.write_text(md_text, encoding="utf-8")
            eval_js.write_text(json.dumps(ev_a, indent=2) + "\n", encoding="utf-8")

            bundle_path = root / "bundle_test_return.tar.gz"
            binfo = brotato_a100_cluster.create_return_bundle(
                bundle_path=bundle_path,
                checkpoint=ckpt_path,
                policy_gz=policy_gz,
                metrics_csv=metrics_a,
                chars_csv=chars_csv,
                effective_ini=eff_ini,
                eval_summary_md=eval_md,
                eval_summary_json=eval_js,
                extra_files=[Path(str(ckpt_path) + ".state")],
                max_bytes=brotato_a100_cluster.DEFAULT_BUNDLE_MAX_BYTES,
            )
            self.assertTrue(bundle_path.is_file())
            self.assertLess(binfo["size_bytes"], 10 * 1024 * 1024)
            with tarfile.open(bundle_path, "r:gz") as tf:
                names = set(tf.getnames())
            self.assertIn(f"checkpoint/{ckpt_path.name}", names)
            self.assertIn(f"checkpoint/{ckpt_path.name}.meta.json", names)
            self.assertIn("policy/policy.json.gz", names)
            self.assertIn(f"logs/{metrics_a.name}", names)
            self.assertIn(f"logs/{chars_csv.name}", names)
            self.assertIn("eval/eval_summary.md", names)
            self.assertFalse(any(name.endswith(".state") for name in names))

    def test_v32_arch_horizon_8gpu_40gb_and_80gb_replanning(self) -> None:
        script = str(TOOLS_DIR / "brotato_a100_cluster.py")
        expected_names = [
            "arch_h256_l2_T128",
            "arch_h512_l2_T128",
            "arch_h512_l3_T128",
            "arch_h768_l2_T128",
            "arch_h256_l2_T256",
            "arch_h512_l2_T256",
            "arch_h512_l2_snap40",
            "arch_h512_l2_temp35_ent8e4",
        ]

        for mem_mib in (40960, 81920):
            mem_gib = mem_mib / 1024.0
            res = subprocess.run(
                [
                    sys.executable,
                    script,
                    "--puffer-dir",
                    str(PUFFER_DIR),
                    "ablate",
                    "--preset",
                    "v32_arch_horizon_8gpu",
                    "--sim-gpus",
                    "8",
                    "--sim-mem-mib",
                    str(mem_mib),
                    "--sim-arch",
                    "sm_80",
                    "--dry-run",
                ],
                capture_output=True,
                text=True,
                check=True,
            )
            out = json.loads(res.stdout)
            trials = out["trials"]
            self.assertEqual([t["name"] for t in trials], expected_names)
            by_name = {t["name"]: t for t in trials}

            for t in trials:
                p = t["plan"]
                vram = p["vram_estimate"]["estimated_total_gib"]
                self.assertLessEqual(
                    vram,
                    mem_gib * 0.98,
                    f"{t['name']} at {mem_mib} MiB exceeded 98% VRAM: {vram} GiB",
                )
                brotato_a100_cluster.validate_divisibility(
                    p["total_agents_per_gpu"],
                    p["horizon"],
                    p["minibatch_size_per_gpu"],
                    p["bf16"],
                )
                self.assertIn("--base.gpu_offset=0", t["cmd"])
                self.assertIn("--base.eval_episodes=0", t["cmd"])
                self.assertIn("--env.snapshot_pool_size=128", t["cmd"])

            self.assertIn("--env.snapshot_start_prob=0.25", by_name["arch_h256_l2_T128"]["cmd"])
            self.assertIn("--env.snapshot_start_prob=0.40", by_name["arch_h512_l2_snap40"]["cmd"])
            self.assertIn("--env.roster_temperature=3.5", by_name["arch_h512_l2_temp35_ent8e4"]["cmd"])
            self.assertIn("--train.ent_coef=0.0008", by_name["arch_h512_l2_temp35_ent8e4"]["cmd"])

            if mem_mib == 40960:
                self.assertEqual(by_name["arch_h256_l2_T128"]["plan"]["total_agents_per_gpu"], 16384)
                for heavier in (
                    "arch_h512_l2_T128",
                    "arch_h512_l3_T128",
                    "arch_h768_l2_T128",
                    "arch_h256_l2_T256",
                    "arch_h512_l2_T256",
                ):
                    self.assertLess(
                        by_name[heavier]["plan"]["total_agents_per_gpu"],
                        16384,
                        f"expected {heavier} to scale down total_agents on 40GB A100",
                    )
                self.assertEqual(by_name["arch_h256_l2_T256"]["plan"]["horizon"], 256)
                self.assertEqual(by_name["arch_h512_l2_T256"]["plan"]["horizon"], 256)

        # Verify train --override also triggers per-run VRAM/divisibility replanning on 40GB A100.
        res_tr_ov = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "train",
                "--run-id",
                "ov_replan_40gb",
                "--sim-gpus",
                "8",
                "--sim-mem-mib",
                "40960",
                "--sim-arch",
                "sm_80",
                "--override",
                "policy.hidden_size=512",
                "--override",
                "policy.num_layers=3",
                "--override",
                "train.horizon=256",
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        tr_ov = json.loads(res_tr_ov.stdout)
        self.assertEqual(tr_ov["plan"]["horizon"], 256)
        self.assertEqual(tr_ov["plan"]["hidden_size"], 512)
        self.assertEqual(tr_ov["plan"]["num_layers"], 3)
        self.assertLess(tr_ov["plan"]["total_agents_per_gpu"], 16384)
        self.assertLessEqual(tr_ov["plan"]["vram_estimate"]["estimated_total_gib"], 40.0 * 0.98)
        brotato_a100_cluster.validate_divisibility(
            tr_ov["plan"]["total_agents_per_gpu"],
            tr_ov["plan"]["horizon"],
            tr_ov["plan"]["minibatch_size_per_gpu"],
            True,
        )

    def test_noncontiguous_gpu_ids_and_heterogeneous_wave_packing(self) -> None:
        script = str(TOOLS_DIR / "brotato_a100_cluster.py")
        manifest = {
            "experiments": [
                {"name": "h_2g_a", "gpus": 2, "overrides": {"policy.hidden_size": "512"}},
                {"name": "h_1g_a", "gpus": 1, "overrides": {}},
                {"name": "h_2g_b", "gpus": 2, "overrides": {"train.horizon": "256"}},
                {"name": "h_1g_b", "gpus": 1, "overrides": {"base.eval_episodes": "8"}},
                {"name": "h_2g_c", "gpus": 2, "overrides": {"policy.hidden_size": "768"}},
            ]
        }
        with tempfile.TemporaryDirectory(prefix="bt_a100_hetero_") as td:
            mpath = Path(td) / "manifest.json"
            mpath.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
            res = subprocess.run(
                [
                    sys.executable,
                    script,
                    "--puffer-dir",
                    str(PUFFER_DIR),
                    "ablate",
                    "--manifest",
                    str(mpath),
                    "--gpu-ids",
                    "0,2,4,6",
                    "--sim-gpus",
                    "8",
                    "--sim-mem-mib",
                    "40960",
                    "--sim-arch",
                    "sm_80",
                    "--dry-run",
                ],
                capture_output=True,
                text=True,
                check=True,
            )
            out = json.loads(res.stdout)
            trials = out["trials"]
            allowed = {0, 2, 4, 6}
            wave_used: dict[int, set[int]] = {}
            by_name = {t["name"]: t for t in trials}

            for t in trials:
                assigned = t["assigned_gpu_ids"]
                self.assertEqual(len(assigned), t["gpus"])
                self.assertTrue(set(assigned).issubset(allowed))
                self.assertEqual(t["cuda_visible_devices"], ",".join(str(g) for g in assigned))
                self.assertEqual(t["gpu_offset"], 0)
                self.assertIn("--base.gpu_offset=0", t["cmd"])
                w = int(t["wave"])
                used = wave_used.setdefault(w, set())
                self.assertTrue(
                    used.isdisjoint(assigned),
                    f"wave {w} GPU overlap: existing={used}, trial={t['name']} assigned={assigned}",
                )
                used.update(assigned)

            # First-Fit wave packing packs h_2g_a ([0,2]) + h_1g_a ([4]) + h_1g_b ([6]) into wave 0,
            # and h_2g_b ([0,2]) + h_2g_c ([4,6]) into wave 1.
            self.assertEqual(by_name["h_2g_a"]["wave"], 0)
            self.assertEqual(by_name["h_1g_a"]["wave"], 0)
            self.assertEqual(by_name["h_1g_b"]["wave"], 0)
            self.assertEqual(by_name["h_2g_b"]["wave"], 1)
            self.assertEqual(by_name["h_2g_c"]["wave"], 1)
            self.assertIn("--base.eval_episodes=8", by_name["h_1g_b"]["cmd"])
            self.assertNotIn("--base.eval_episodes=0", by_name["h_1g_b"]["cmd"])

        # Non-contiguous --gpu-ids on train subcommand.
        res_tr = subprocess.run(
            [
                sys.executable,
                script,
                "--puffer-dir",
                str(PUFFER_DIR),
                "train",
                "--run-id",
                "noncontig_train",
                "--gpu-ids",
                "0,2,4,6",
                "--gpus",
                "2",
                "--eval-characters",
                "demon,bull,soldier",
                "--override",
                "base.eval_episodes=4",
                "--sim-gpus",
                "8",
                "--sim-mem-mib",
                "40960",
                "--sim-arch",
                "sm_80",
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        tr_out = json.loads(res_tr.stdout)
        self.assertEqual(tr_out["assigned_gpu_ids"], [0, 2])
        self.assertEqual(tr_out["cuda_visible_devices"], "0,2")
        self.assertIn("--base.gpu_offset=0", tr_out["cmd"])
        self.assertIn("--base.eval_episodes=4", tr_out["cmd"])
        self.assertNotIn("--base.eval_episodes=0", tr_out["cmd"])

    def test_large_model_64mb_bundle_tiered_slimming_and_agent_steps_compat(self) -> None:
        self.assertEqual(brotato_a100_cluster.DEFAULT_BUNDLE_MAX_BYTES, 64 * 1024 * 1024)
        layout = brotato_train_meta.read_layout(PUFFER_DIR)
        core_schema = export_policy.read_core_schema(core_dir=PUFFER_DIR / "ocean" / "brotato")
        weight_layout = export_policy.build_layout(
            int(layout["obs_size"]),
            512,
            3,
            int(layout["actions"]),
            False,
            encoder_cfg=core_schema.constants.get("brotato_encoder"),
        )
        n_floats = export_policy.trainer_checkpoint_floats(weight_layout)
        self.assertGreater(n_floats * 4, 10 * 1024 * 1024)

        with tempfile.TemporaryDirectory(prefix="bt_a100_bundle_512x3_") as td:
            root = Path(td)
            ckpt_path = root / "0000000050000000.bin"
            # Pseudo-random floats produce incompressible weight bytes resembling a real >11 MB 512x3 checkpoint.
            state = 0x12345678
            raw = bytearray(n_floats * 4)
            pack_into = struct.Struct("<f").pack_into
            for i in range(n_floats):
                state = (1664525 * state + 1013904223) & 0xFFFFFFFF
                val = ((state >> 8) / float(1 << 24) - 0.5) * 0.2
                pack_into(raw, i * 4, val)
            ckpt_path.write_bytes(raw)
            Path(str(ckpt_path) + ".meta.json").write_text(
                json.dumps(
                    {
                        "env_name": "brotato",
                        "run_id": "bundle_512x3",
                        "base_commit": layout["base_commit"],
                        "layout_hash": layout["layout_hash"],
                        "obs_size": layout["obs_size"],
                        "actions": layout["actions"],
                        "num_atns": layout["num_atns"],
                        "hidden_size": 512,
                        "num_layers": 3,
                        "world_size": 8,
                        "global_step": 50000000,
                        "agent_steps": 400000000,
                        "action_repeat": 2,
                        "shop_lock_toggle_cap": 2,
                    },
                    indent=2,
                )
                + "\n",
                encoding="utf-8",
            )

            # Verify agent_steps preference in both tools.
            self.assertEqual(brotato_a100_cluster.read_checkpoint_agent_steps(ckpt_path), 400000000)
            cfg_abs = PUFFER_DIR / "config" / "brotato_d6_endless_all74_allzones_v3.ini"
            cinfo = brotato_gpu_eval.resolve_checkpoint_info(
                puffer_dir=PUFFER_DIR,
                ckpt_path=ckpt_path,
                config_path=cfg_abs,
                hidden_override=None,
                layers_override=None,
                run_id_override="",
                step_override="",
                verify_layout=True,
                bin_path=None,
            )
            self.assertEqual(cinfo["step"], "400000000")
            self.assertEqual(cinfo["world_size"], 8)
            self.assertEqual(cinfo["agent_steps"], 400000000)

            policy_gz = root / "policy.json.gz"
            brotato_a100_cluster.export_policy_gz(PUFFER_DIR, ckpt_path, cfg_abs, policy_gz)
            metrics_csv = root / "bundle_512x3_metrics.csv"
            metrics_csv.write_text("agent_steps,epoch\n400000000,200\n", encoding="utf-8")
            eval_md = root / "eval_summary.md"
            eval_md.write_text("# eval summary\n", encoding="utf-8")
            eval_js = root / "eval_summary.json"
            eval_js.write_text("{}\n", encoding="utf-8")
            raw_z0 = root / "eval_z0_argmax.json"
            raw_z0.write_bytes(os.urandom(2 * 1024 * 1024))

            # Full bundle fits comfortably under 64 MB with slim_level=0.
            full_bundle = root / "full.tar.gz"
            b_full = brotato_a100_cluster.create_return_bundle(
                bundle_path=full_bundle,
                checkpoint=ckpt_path,
                policy_gz=policy_gz,
                metrics_csv=metrics_csv,
                chars_csv=None,
                effective_ini=None,
                eval_summary_md=eval_md,
                eval_summary_json=eval_js,
                extra_files=[raw_z0],
                max_bytes=brotato_a100_cluster.DEFAULT_BUNDLE_MAX_BYTES,
            )
            self.assertEqual(b_full["slim_level"], 0)
            self.assertLess(b_full["size_bytes"], 64 * 1024 * 1024)
            self.assertIn("eval/eval_z0_argmax.json", b_full["members"])
            self.assertIn("policy/policy.json.gz", b_full["members"])

            # Tier 1 slimming: cap below full size (dropping 2 MB eval_z0_argmax.json while keeping policy.json.gz).
            tier1_cap = b_full["size_bytes"] - 512 * 1024
            t1_bundle = root / "tier1.tar.gz"
            b_t1 = brotato_a100_cluster.create_return_bundle(
                bundle_path=t1_bundle,
                checkpoint=ckpt_path,
                policy_gz=policy_gz,
                metrics_csv=metrics_csv,
                chars_csv=None,
                effective_ini=None,
                eval_summary_md=eval_md,
                eval_summary_json=eval_js,
                extra_files=[raw_z0],
                max_bytes=tier1_cap,
            )
            self.assertEqual(b_t1["slim_level"], 1)
            self.assertLessEqual(b_t1["size_bytes"], tier1_cap)
            self.assertNotIn("eval/eval_z0_argmax.json", b_t1["members"])
            self.assertIn("policy/policy.json.gz", b_t1["members"])

            # Tier 2 slimming: cap below tier1 size (dropping policy.json.gz while keeping .bin, .meta.json, logs, summary).
            tier2_cap = b_t1["size_bytes"] - 512 * 1024
            t2_bundle = root / "tier2.tar.gz"
            b_t2 = brotato_a100_cluster.create_return_bundle(
                bundle_path=t2_bundle,
                checkpoint=ckpt_path,
                policy_gz=policy_gz,
                metrics_csv=metrics_csv,
                chars_csv=None,
                effective_ini=None,
                eval_summary_md=eval_md,
                eval_summary_json=eval_js,
                extra_files=[raw_z0],
                max_bytes=tier2_cap,
            )
            self.assertEqual(b_t2["slim_level"], 2)
            self.assertLessEqual(b_t2["size_bytes"], tier2_cap)
            self.assertNotIn("eval/eval_z0_argmax.json", b_t2["members"])
            self.assertNotIn("policy/policy.json.gz", b_t2["members"])
            self.assertIn(f"checkpoint/{ckpt_path.name}", b_t2["members"])
            self.assertIn(f"checkpoint/{ckpt_path.name}.meta.json", b_t2["members"])
            self.assertIn("eval/eval_summary.md", b_t2["members"])
            self.assertIn("logs/bundle_512x3_metrics.csv", b_t2["members"])

    def test_multi_arch_build_cache_dir_and_embedded_probe(self) -> None:
        import stat

        script = str(TOOLS_DIR / "brotato_a100_cluster.py")
        layout = brotato_train_meta.read_layout(PUFFER_DIR)
        bih = str(layout["build_inputs_hash"])
        self.assertEqual(len(bih), 64)

        with tempfile.TemporaryDirectory() as td:
            cache_dir = Path(td) / "bin_cache"
            res = subprocess.run(
                [
                    sys.executable,
                    script,
                    "--puffer-dir",
                    str(PUFFER_DIR),
                    "build",
                    "--arch",
                    "sm_80,sm_90",
                    "--cache-dir",
                    str(cache_dir),
                    "--dry-run",
                ],
                capture_output=True,
                text=True,
                check=True,
            )
            out = json.loads(res.stdout)
            self.assertIn("--arch=sm_80,sm_90", out["build_cmd"])
            self.assertEqual(out["expected_build_inputs_hash"], bih)
            self.assertIn(f"puffer_brotato_{bih[:16]}_sm_80_sm_90_cuda", out["cache_path"])
            self.assertTrue(out["cache_path"].endswith("_fastmid"))

            # Populate a matching executable in cache_dir and confirm cache hit skips build.sh.
            cache_path = Path(out["cache_path"])
            cache_path.parent.mkdir(parents=True, exist_ok=True)
            payload = json.dumps(
                {
                    "env": "brotato",
                    "obs_size": layout["obs_size"],
                    "num_atns": 1,
                    "act_n": layout["actions"],
                    "layout_hash": layout["layout_hash"],
                    "git_commit": "0123456789abcdef0123456789abcdef01234567",
                    "build_inputs_hash": bih,
                    "cuda_arch": "sm_80,sm_90",
                    "nvcc_version": "13.3.73",
                }
            )
            cache_path.write_text(f"#!/usr/bin/env bash\necho '{payload}'\n", encoding="utf-8")
            cache_path.chmod(cache_path.stat().st_mode | stat.S_IXUSR)

            out_bin = Path(td) / "out_puffer_brotato"
            built = brotato_a100_cluster.build_puffer_binary(
                puffer_dir=PUFFER_DIR,
                out_name=str(out_bin),
                sm_arch="sm_80,sm_90",
                full_opt=False,
                ptxas_fast_compile="mid",
                dry_run=False,
                cache_dir=cache_dir,
            )
            self.assertTrue(built["cache_hit"])
            self.assertEqual(built["build_wall_s"], 0.0)
            self.assertEqual(built["verified_layout"]["build_inputs_hash"], bih)
            self.assertEqual(built["verified_layout"]["cuda_arch"], "sm_80,sm_90")

            probe = brotato_a100_cluster.probe_cluster(
                puffer_dir=PUFFER_DIR,
                config_path=brotato_a100_cluster.DEFAULT_CLUSTER_CONFIG,
                snapshot_pool_size=128,
                throughput_profile="balanced",
                total_agents_override=None,
                minibatch_size_override=None,
                horizon_override=None,
                simulated_gpu_count=8,
                simulated_gpu_mem_mib=40960,
                simulated_sm_arch="sm_80",
                bin_path=out_bin,
            )
            self.assertEqual(probe["layout"]["build_inputs_hash"], bih)
            self.assertEqual(probe["layout"]["binary_build_info"]["cuda_arch"], "sm_80,sm_90")


if __name__ == "__main__":
    unittest.main()
