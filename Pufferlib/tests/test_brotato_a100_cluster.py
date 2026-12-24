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
        overrides = brotato_train_meta.build_train_overrides(cfg, {"seed_offset": 250000})
        self.assertIn("--env.seed_offset=250000", overrides)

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
        offsets = [t["gpu_offset"] for t in abl_out["trials"]]
        self.assertEqual(offsets, [0, 1, 2, 3, 4, 5, 6, 7])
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
        self.assertEqual([t["gpu_offset"] for t in abl_2g["trials"][:4]], [0, 2, 4, 6])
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
        self.assertEqual(tr_out["cluster_total_agents"], 131072)
        cmd = tr_out["cmd"]
        self.assertIn("--train.gpus=8", cmd)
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


if __name__ == "__main__":
    unittest.main()
