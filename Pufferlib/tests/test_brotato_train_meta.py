#!/usr/bin/env python3
from __future__ import annotations

import ast
import json
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

PUFFER_DIR = Path(__file__).resolve().parents[1]
TOOLS_DIR = PUFFER_DIR / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))
import brotato_train_sync  # noqa: E402

META_TOOL = TOOLS_DIR / "brotato_train_meta.py"
NOTEBOOK_PATH = PUFFER_DIR / "colab" / "brotato_train.ipynb"
D6_CONFIG_PATH = PUFFER_DIR / "config" / "brotato_d6_endless.ini"


def run_meta(*args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(META_TOOL), "--puffer-dir", str(PUFFER_DIR), *args],
        capture_output=True,
        text=True,
        check=check,
    )


class TestBrotatoTrainInfra(unittest.TestCase):
    def test_layout_matches_export_policy_and_contract(self) -> None:
        res = run_meta("layout")
        layout = json.loads(res.stdout)
        contract = json.loads(
            (PUFFER_DIR / "ocean" / "brotato" / "bridge" / "state_contract.json").read_text(encoding="utf-8")
        )
        self.assertEqual(layout["obs_size"], contract["observation"]["size"])
        self.assertGreater(layout["actions"], 0)
        self.assertEqual(len(layout["layout_hash"]), 64)
        self.assertEqual(layout["state_contract_version"], contract["contract_version"])
        self.assertIn("demon", layout["characters"])
        self.assertIn("bull", layout["characters"])
        self.assertIn("knight", layout["characters"])

    def test_character_selection_modes(self) -> None:
        layout = json.loads(run_meta("layout").stdout)
        supported = layout["characters"]

        rotated = []
        for idx in range(len(supported)):
            out = json.loads(
                run_meta(
                    "select-character",
                    "--mode", "rotate",
                    "--character", "demon",
                    "--rotation-index", str(idx),
                    "--seed", "73",
                    "--weapon", "auto",
                ).stdout
            )
            rotated.append(out["character"])
            self.assertTrue(out["starting_weapon"])
        self.assertEqual(rotated, supported)

        r1 = json.loads(
            run_meta(
                "select-character",
                "--mode", "random",
                "--character", "demon",
                "--rotation-index", "0",
                "--seed", "1234",
                "--weapon", "auto",
            ).stdout
        )
        r2 = json.loads(
            run_meta(
                "select-character",
                "--mode", "random",
                "--character", "demon",
                "--rotation-index", "0",
                "--seed", "1234",
                "--weapon", "auto",
            ).stdout
        )
        self.assertEqual(r1["character"], r2["character"])
        self.assertIn(r1["character"], supported)

        bad = run_meta(
            "select-character",
            "--mode", "fixed",
            "--character", "nonexistent_character",
            "--rotation-index", "0",
            "--seed", "73",
            "--weapon", "auto",
            check=False,
        )
        self.assertNotEqual(bad.returncode, 0)

    def test_checkpoint_layout_verification(self) -> None:
        layout = json.loads(run_meta("layout").stdout)
        with tempfile.TemporaryDirectory() as td:
            ckpt = Path(td) / "0000000001048576.bin"
            ckpt.write_bytes(b"\x00" * 16)
            meta = Path(str(ckpt) + ".meta.json")

            # Missing metadata must be rejected.
            miss = run_meta("verify-checkpoint", "--checkpoint", str(ckpt), check=False)
            self.assertNotEqual(miss.returncode, 0)

            # Matching metadata must pass.
            meta.write_text(
                json.dumps(
                    {
                        "base_commit": layout["base_commit"],
                        "obs_size": layout["obs_size"],
                        "actions": layout["actions"],
                        "layout_hash": layout["layout_hash"],
                    }
                ),
                encoding="utf-8",
            )
            ok = run_meta("verify-checkpoint", "--checkpoint", str(ckpt))
            self.assertTrue(json.loads(ok.stdout)["ok"])

            # Mismatched layout hash must be rejected.
            meta.write_text(
                json.dumps(
                    {
                        "base_commit": "0000000",
                        "obs_size": layout["obs_size"],
                        "actions": layout["actions"],
                        "layout_hash": "0" * 64,
                    }
                ),
                encoding="utf-8",
            )
            bad = run_meta("verify-checkpoint", "--checkpoint", str(ckpt), check=False)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("layout_hash", bad.stderr)

            # Binary obs_size mismatch and missing .state sidecar must be rejected when requested.
            meta.write_text(
                json.dumps(
                    {
                        "base_commit": layout["base_commit"],
                        "obs_size": layout["obs_size"],
                        "actions": layout["actions"],
                        "num_atns": layout["num_atns"],
                        "layout_hash": layout["layout_hash"],
                    }
                ),
                encoding="utf-8",
            )
            miss_state = run_meta(
                "verify-checkpoint",
                "--checkpoint", str(ckpt),
                "--bin-obs-size", str(layout["obs_size"]),
                "--bin-actions", str(layout["actions"]),
                "--bin-num-atns", str(layout["num_atns"]),
                "--expected-layout-hash", layout["layout_hash"],
                "--require-state",
                check=False,
            )
            self.assertNotEqual(miss_state.returncode, 0)
            self.assertIn(".state", miss_state.stderr)

            Path(str(ckpt) + ".state").write_bytes(b"state-bytes")
            ok_bin = run_meta(
                "verify-checkpoint",
                "--checkpoint", str(ckpt),
                "--bin-obs-size", str(layout["obs_size"]),
                "--bin-actions", str(layout["actions"]),
                "--bin-num-atns", str(layout["num_atns"]),
                "--expected-layout-hash", layout["layout_hash"],
                "--require-state",
            )
            self.assertTrue(json.loads(ok_bin.stdout)["ok"])

            bad_bin_obs = run_meta(
                "verify-checkpoint",
                "--checkpoint", str(ckpt),
                "--bin-obs-size", str(layout["obs_size"] + 84),
                "--bin-actions", str(layout["actions"]),
                "--bin-num-atns", str(layout["num_atns"]),
                "--expected-layout-hash", layout["layout_hash"],
                "--require-state",
                check=False,
            )
            self.assertNotEqual(bad_bin_obs.returncode, 0)
            self.assertIn("obs_size", bad_bin_obs.stderr)

    def test_run_schedule_smoke_and_train_modes(self) -> None:
        smoke = brotato_train_sync.resolve_run_schedule("smoke", None, 20, 360)
        self.assertEqual(smoke["total_timesteps"], 1_000_000_000)
        self.assertEqual(smoke["max_minutes"], 20.0)

        train = brotato_train_sync.resolve_run_schedule("train", None, 20, 360)
        self.assertEqual(train["total_timesteps"], 1_000_000_000_000)
        self.assertEqual(train["max_minutes"], 360.0)

        explicit_train = brotato_train_sync.resolve_run_schedule("train", 5_000_000_000, 20, 0)
        self.assertEqual(explicit_train["total_timesteps"], 5_000_000_000)
        self.assertEqual(explicit_train["max_minutes"], 0.0)

        with self.assertRaises(ValueError):
            brotato_train_sync.resolve_run_schedule("invalid", None, 20, 360)
        with self.assertRaises(ValueError):
            brotato_train_sync.resolve_run_schedule("train", 0, 20, 360)
        with self.assertRaises(ValueError):
            brotato_train_sync.resolve_run_schedule("train", None, 20, -5)

    def test_incremental_sync_priority_atomic_and_full_finally(self) -> None:
        csv_header = (
            "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,"
            "episode_length,endless_wave,loss_total,loss_policy,loss_value,"
            "loss_entropy,kl,clipfrac,vram_used_gb,vram_total_gb,gpu_percent\n"
        )
        row1 = "1048576,1,10.0,500000,10,1.5,12,10.0,900,1.5,0.2,0.02,0.18,2.1,0.001,0.01,10.5,24.0,95\n"
        row2 = "2097152,2,20.0,510000,12,2.0,18,16.0,1100,2.0,0.15,0.01,0.14,2.0,0.001,0.01,10.8,24.0,97\n"

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            local_ckpt = root / "local" / "checkpoints" / "brotato" / "run_x"
            local_log = root / "local" / "logs" / "brotato"
            drive_ckpt = root / "drive" / "checkpoints" / "brotato" / "run_x"
            drive_log = root / "drive" / "logs" / "brotato"
            local_ckpt.mkdir(parents=True)
            local_log.mkdir(parents=True)
            drive_ckpt.mkdir(parents=True)
            drive_log.mkdir(parents=True)

            (local_log / "run_x_metrics.csv").write_text(csv_header + row1, encoding="utf-8")
            (local_log / "run_x_chars.csv").write_text("character,episodes\ndemon,2\n", encoding="utf-8")
            (local_log / "run_x.ini").write_text("[env]\ndifficulty = 6\nendless = 1\n", encoding="utf-8")
            (local_ckpt / "0000000001048576.bin").write_bytes(b"ckpt1-weights")
            (local_ckpt / "0000000001048576.bin.state").write_bytes(b"ckpt1-state")
            (local_ckpt / "0000000001048576.bin.meta.json").write_text('{"obs_size": 1}', encoding="utf-8")
            (local_ckpt / "0000000002097152.bin.tmp.12345").write_bytes(b"partial")

            syncer = brotato_train_sync.DriveSyncer(
                local_ckpt_dir=local_ckpt,
                drive_ckpt_dir=drive_ckpt,
                local_log_dir=local_log,
                drive_log_dir=drive_log,
                run_id="run_x",
            )

            res1 = syncer.sync_to_drive(timeout_sec=15.0, full=False)
            self.assertFalse(res1.timed_out)
            self.assertEqual(res1.warnings, [])
            self.assertEqual(res1.copied_priority, ["run_x_metrics.csv", "run_x.ini", "run_x_chars.csv"])
            self.assertEqual(
                res1.copied_checkpoints,
                ["0000000001048576.bin", "0000000001048576.bin.meta.json", "0000000001048576.bin.state"],
            )
            self.assertFalse((drive_ckpt / "0000000002097152.bin.tmp.12345").exists())
            self.assertEqual([p.name for p in drive_log.iterdir() if ".tmp." in p.name], [])

            # Remove ckpt1 on simulated Drive to prove periodic sync uses tracked filenames without scanning Drive.
            (drive_ckpt / "0000000001048576.bin").unlink()
            (local_log / "run_x_metrics.csv").write_text(csv_header + row1 + row2, encoding="utf-8")
            (local_ckpt / "0000000002097152.bin").write_bytes(b"ckpt2-weights")
            (local_ckpt / "0000000002097152.bin.state").write_bytes(b"ckpt2-state")
            (local_ckpt / "0000000002097152.bin.meta.json").write_text('{"obs_size": 1}', encoding="utf-8")

            res2 = syncer.sync_to_drive(timeout_sec=15.0, full=False)
            self.assertFalse(res2.timed_out)
            self.assertEqual(res2.copied_priority, ["run_x_metrics.csv", "run_x.ini", "run_x_chars.csv"])
            self.assertEqual(
                res2.copied_checkpoints,
                ["0000000002097152.bin", "0000000002097152.bin.meta.json", "0000000002097152.bin.state"],
            )
            self.assertIn("0000000001048576.bin", res2.skipped_checkpoints)
            self.assertFalse((drive_ckpt / "0000000001048576.bin").exists())
            self.assertIn("2097152", (drive_log / "run_x_metrics.csv").read_text(encoding="utf-8"))

            # Final full sync restores any missing Drive checkpoint before smoke-report runs.
            res_full = syncer.sync_to_drive(timeout_sec=15.0, full=True)
            self.assertFalse(res_full.timed_out)
            self.assertEqual(res_full.copied_checkpoints, ["0000000001048576.bin"])
            self.assertTrue((drive_ckpt / "0000000001048576.bin").is_file())

            report_out = root / "drive" / "smoke_reports" / "train_run_x.json"
            run_meta(
                "smoke-report",
                "--csv", str(drive_log / "run_x_metrics.csv"),
                "--out", str(report_out),
                "--run-id", "run_x",
                "--gpu-name", "NVIDIA L4",
                "--cuda-arch", "sm_89",
                "--config-path", "config/brotato_d6_endless.ini",
                "--character", "demon",
                "--starting-weapon", "weapon_ghost_scepter",
                "--difficulty", "6",
                "--endless", "1",
            )
            rep = json.loads(report_out.read_text(encoding="utf-8"))
            self.assertEqual(rep["rows"], 2)
            self.assertEqual(rep["end_step"], 2097152)

    def test_sync_timeout_preserves_priority_and_does_not_block(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            local_ckpt = root / "local_ckpt"
            local_log = root / "local_log"
            drive_ckpt = root / "drive_ckpt"
            drive_log = root / "drive_log"
            local_ckpt.mkdir()
            local_log.mkdir()
            drive_ckpt.mkdir()
            drive_log.mkdir()

            (local_log / "run_t_metrics.csv").write_text("agent_steps\n1\n", encoding="utf-8")
            (local_log / "run_t.ini").write_text("[env]\ndifficulty = 6\n", encoding="utf-8")
            (local_ckpt / "0000000001048576.bin").write_bytes(b"slow-weights")

            # Real subprocess helper that stalls on .bin to simulate a hung Drive FUSE mount.
            helper = root / "slow_copy_helper.py"
            helper.write_text(
                "import argparse, os, shutil, time\n"
                "from pathlib import Path\n"
                "p = argparse.ArgumentParser()\n"
                "p.add_argument('--src', required=True)\n"
                "p.add_argument('--dst', required=True)\n"
                "a = p.parse_args()\n"
                "src, dst = Path(a.src), Path(a.dst)\n"
                "if src.name.endswith('.bin'):\n"
                "    time.sleep(5.0)\n"
                "dst.parent.mkdir(parents=True, exist_ok=True)\n"
                "tmp = dst.parent / f'.{dst.name}.tmp.{os.getpid()}'\n"
                "shutil.copy2(src, tmp)\n"
                "os.replace(tmp, dst)\n",
                encoding="utf-8",
            )

            syncer = brotato_train_sync.DriveSyncer(
                local_ckpt_dir=local_ckpt,
                drive_ckpt_dir=drive_ckpt,
                local_log_dir=local_log,
                drive_log_dir=drive_log,
                run_id="run_t",
                copy_helper_cmd=[sys.executable, str(helper)],
            )
            res = syncer.sync_to_drive(timeout_sec=1.0, full=False)
            self.assertTrue(res.timed_out)
            self.assertLess(res.elapsed_sec, 3.0)
            self.assertEqual(res.copied_priority, ["run_t_metrics.csv", "run_t.ini"])
            self.assertTrue((drive_log / "run_t_metrics.csv").is_file())
            self.assertTrue((drive_log / "run_t.ini").is_file())
            self.assertFalse((drive_ckpt / "0000000001048576.bin").exists())
            self.assertNotIn("0000000001048576.bin", syncer.synced_ckpt_files)
            self.assertTrue(any("超时" in w for w in res.warnings))

    def test_sync_from_drive_pulls_logs_and_only_latest_ckpt(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            local_ckpt = root / "local_ckpt"
            local_log = root / "local_log"
            drive_ckpt = root / "drive_ckpt"
            drive_log = root / "drive_log"
            drive_ckpt.mkdir()
            drive_log.mkdir()

            (drive_log / "run_r_metrics.csv").write_text("agent_steps\n100\n", encoding="utf-8")
            (drive_log / "run_r.ini").write_text("[env]\ndifficulty = 6\n", encoding="utf-8")
            for step in ("0000000001048576", "0000000002097152"):
                (drive_ckpt / f"{step}.bin").write_bytes(step.encode())
                (drive_ckpt / f"{step}.bin.state").write_bytes(b"st-" + step.encode())
                (drive_ckpt / f"{step}.bin.meta.json").write_text("{}", encoding="utf-8")

            syncer = brotato_train_sync.DriveSyncer(
                local_ckpt_dir=local_ckpt,
                drive_ckpt_dir=drive_ckpt,
                local_log_dir=local_log,
                drive_log_dir=drive_log,
                run_id="run_r",
            )
            info = syncer.sync_from_drive(pull_latest_ckpt=True, timeout_sec=15.0)
            self.assertEqual(info["pulled_logs"], ["run_r_metrics.csv", "run_r.ini"])
            self.assertEqual(
                info["pulled_checkpoints"],
                ["0000000002097152.bin", "0000000002097152.bin.state", "0000000002097152.bin.meta.json"],
            )
            self.assertFalse((local_ckpt / "0000000001048576.bin").exists())
            self.assertEqual(info["known_drive_ckpt_files"], 6)

            # Subsequent periodic sync skips the pulled latest checkpoint because it is already on Drive.
            res = syncer.sync_to_drive(timeout_sec=15.0, full=False)
            self.assertEqual(res.copied_checkpoints, [])
            self.assertIn("0000000002097152.bin", res.skipped_checkpoints)

    def test_prepare_resume_from_drive_and_layout_mismatch_rejection(self) -> None:
        layout = json.loads(run_meta("layout").stdout)
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            drive_root = root / "drive"
            local_ckpt = root / "local" / "ckpts"
            local_resume = root / "local" / "resume"
            old_run_dir = drive_root / "checkpoints" / "brotato" / "d6_endless_z0_b80549a"
            old_run_dir.mkdir(parents=True)

            # Fresh mode when no RESUME_FROM and no local checkpoints.
            fresh = brotato_train_sync.prepare_resume(
                puffer_dir=PUFFER_DIR,
                drive_root=drive_root,
                local_ckpt_dir=local_ckpt,
                local_resume_dir=local_resume,
                resume_from="",
                bin_obs_size=layout["obs_size"],
                bin_actions=layout["actions"],
                bin_num_atns=layout["num_atns"],
                expected_layout_hash=layout["layout_hash"],
            )
            self.assertEqual(fresh["mode"], "fresh")
            self.assertEqual(fresh["load_model_path"], "None")

            ckpt = old_run_dir / "0000004344250368.bin"
            state = Path(str(ckpt) + ".state")
            meta = Path(str(ckpt) + ".meta.json")
            ckpt.write_bytes(b"weights-payload")
            state.write_bytes(b"state-payload")
            valid_meta = {
                "base_commit": layout["base_commit"],
                "obs_size": layout["obs_size"],
                "actions": layout["actions"],
                "num_atns": layout["num_atns"],
                "layout_hash": layout["layout_hash"],
            }
            meta.write_text(json.dumps(valid_meta), encoding="utf-8")

            # Valid explicit resume (relative to drive_root) stages all 3 sidecar files.
            rel_path = "checkpoints/brotato/d6_endless_z0_b80549a/0000004344250368.bin"
            explicit = brotato_train_sync.prepare_resume(
                puffer_dir=PUFFER_DIR,
                drive_root=drive_root,
                local_ckpt_dir=local_ckpt,
                local_resume_dir=local_resume,
                resume_from=rel_path,
                bin_obs_size=layout["obs_size"],
                bin_actions=layout["actions"],
                bin_num_atns=layout["num_atns"],
                expected_layout_hash=layout["layout_hash"],
            )
            self.assertEqual(explicit["mode"], "explicit")
            staged = Path(explicit["load_model_path"])
            self.assertEqual(staged, local_resume / "0000004344250368.bin")
            self.assertTrue(staged.is_file())
            self.assertTrue(Path(str(staged) + ".state").is_file())
            self.assertTrue(Path(str(staged) + ".meta.json").is_file())

            # Mismatched obs_size (e.g., old checkpoint under new v6 obs_size=484) must fail before staging.
            bad_resume_dir = root / "local" / "resume_bad_obs"
            bad_meta_obs = dict(valid_meta, obs_size=484 if layout["obs_size"] != 484 else 400)
            meta.write_text(json.dumps(bad_meta_obs), encoding="utf-8")
            with self.assertRaises(RuntimeError) as ctx_obs:
                brotato_train_sync.prepare_resume(
                    puffer_dir=PUFFER_DIR,
                    drive_root=drive_root,
                    local_ckpt_dir=local_ckpt,
                    local_resume_dir=bad_resume_dir,
                    resume_from=str(ckpt),
                    bin_obs_size=layout["obs_size"],
                    bin_actions=layout["actions"],
                    bin_num_atns=layout["num_atns"],
                    expected_layout_hash=layout["layout_hash"],
                )
            self.assertIn("obs_size", str(ctx_obs.exception))
            self.assertFalse(bad_resume_dir.exists())

            # Mismatched layout_hash with same obs_size must also fail.
            bad_meta_hash = dict(valid_meta, layout_hash="f" * 64)
            meta.write_text(json.dumps(bad_meta_hash), encoding="utf-8")
            with self.assertRaises(RuntimeError) as ctx_hash:
                brotato_train_sync.prepare_resume(
                    puffer_dir=PUFFER_DIR,
                    drive_root=drive_root,
                    local_ckpt_dir=local_ckpt,
                    local_resume_dir=bad_resume_dir,
                    resume_from=str(ckpt),
                    bin_obs_size=layout["obs_size"],
                    bin_actions=layout["actions"],
                    bin_num_atns=layout["num_atns"],
                    expected_layout_hash=layout["layout_hash"],
                )
            self.assertIn("layout_hash", str(ctx_hash.exception))

            # Missing .state sidecar must fail.
            meta.write_text(json.dumps(valid_meta), encoding="utf-8")
            state.unlink()
            with self.assertRaises(RuntimeError) as ctx_state:
                brotato_train_sync.prepare_resume(
                    puffer_dir=PUFFER_DIR,
                    drive_root=drive_root,
                    local_ckpt_dir=local_ckpt,
                    local_resume_dir=bad_resume_dir,
                    resume_from=str(ckpt),
                    bin_obs_size=layout["obs_size"],
                    bin_actions=layout["actions"],
                    bin_num_atns=layout["num_atns"],
                    expected_layout_hash=layout["layout_hash"],
                )
            self.assertIn(".state", str(ctx_state.exception))

    def test_smoke_report_and_comparison(self) -> None:
        header = (
            "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,"
            "episode_length,endless_wave,loss_total,loss_policy,loss_value,"
            "loss_entropy,kl,clipfrac,vram_used_gb,vram_total_gb,gpu_percent\n"
        )
        with tempfile.TemporaryDirectory() as td:
            csv1 = Path(td) / "run1_metrics.csv"
            csv1.write_text(
                header
                + "1048576,1,1.0,500000,10,1.2,12,10.0,900,1.2,0.2,0.02,0.18,2.1,0.001,0.01,10.5,40.0,95\n"
                + "2097152,2,2.0,520000,12,1.6,18,16.0,1100,1.6,0.15,0.01,0.14,2.0,0.001,0.01,10.8,40.0,97\n",
                encoding="utf-8",
            )
            rep1 = Path(td) / "smoke1.json"
            run_meta(
                "smoke-report",
                "--csv", str(csv1),
                "--out", str(rep1),
                "--run-id", "run1",
                "--gpu-name", "NVIDIA A100-SXM4-40GB",
                "--cuda-arch", "sm_80",
                "--config-path", "config/brotato_d6_endless.ini",
                "--character", "demon",
                "--starting-weapon", "weapon_ghost_scepter",
                "--difficulty", "6",
                "--endless", "1",
            )
            d1 = json.loads(rep1.read_text(encoding="utf-8"))
            self.assertFalse(d1["has_nan_or_inf"])
            self.assertFalse(d1["has_reward_anomaly"])
            self.assertTrue(d1["step_monotonic"])
            self.assertEqual(d1["perf_first"], 1.2)
            self.assertEqual(d1["perf_last"], 1.6)

            csv2 = Path(td) / "run2_metrics.csv"
            csv2.write_text(
                header
                + "1048576,1,1.0,550000,10,1.4,15,nan,900,1.4,0.2,0.02,0.18,2.1,0.001,0.01,11.0,40.0,96\n",
                encoding="utf-8",
            )
            rep2 = Path(td) / "smoke2.json"
            run_meta(
                "smoke-report",
                "--csv", str(csv2),
                "--out", str(rep2),
                "--run-id", "run2",
                "--gpu-name", "NVIDIA A100-SXM4-40GB",
                "--cuda-arch", "sm_80",
                "--config-path", "config/brotato_d6_endless.ini",
                "--character", "demon",
                "--starting-weapon", "weapon_ghost_scepter",
                "--difficulty", "6",
                "--endless", "1",
                "--prev", str(rep1),
                "--resumed-from", "0000000001048576.bin",
            )
            d2 = json.loads(rep2.read_text(encoding="utf-8"))
            self.assertTrue(d2["has_nan_or_inf"])
            self.assertEqual(d2["resumed_from_checkpoint"], "0000000001048576.bin")
            self.assertIn("comparison_vs_prev", d2)
            self.assertFalse(d2["comparison_vs_prev"]["layout_hash_changed"])

    def test_notebook_and_d6_config_contract(self) -> None:
        nb = json.loads(NOTEBOOK_PATH.read_text(encoding="utf-8"))
        all_code = []
        for cell in nb["cells"]:
            if cell["cell_type"] == "code":
                src = "".join(cell["source"])
                ast.parse(src)
                all_code.append(src)
        joined = "\n".join(all_code)
        self.assertIn('GIT_REF = "feat/v1.2-core"', joined)
        self.assertIn('RUN_MODE = "smoke"', joined)
        self.assertIn('PTXAS_FAST_COMPILE = "mid"', joined)
        self.assertIn("TOTAL_TIMESTEPS = None", joined)
        self.assertIn("TRAIN_MINUTES = 360", joined)
        self.assertIn("STOP_MARGIN_MINUTES = None", joined)
        self.assertIn('RESUME = "auto"', joined)
        self.assertIn('RESUME_FROM = ""', joined)
        self.assertIn("SYNC_TIMEOUT_SEC = 45", joined)
        self.assertIn("FINAL_SYNC_TIMEOUT_SEC = 180", joined)
        self.assertIn("DriveSyncer", joined)
        self.assertIn("GracefulTrainController", joined)
        self.assertIn("compute_stop_budget", joined)
        self.assertIn("max_train_seconds", joined)
        self.assertIn("stop_margin_seconds", joined)
        self.assertIn("read_metrics_csv", joined)
        self.assertIn("prepare_resume", joined)
        self.assertIn("resolve_run_schedule", joined)
        self.assertIn("full=True", joined)
        self.assertIn("EXPORT_POLICY = True", joined)
        self.assertNotIn("rsync", joined)
        self.assertIn('"sm_80"', joined)
        self.assertIn('"sm_89"', joined)
        self.assertIn('"sm_90"', joined)
        self.assertIn('"T4"', joined)
        self.assertIn("runtime.unassign()", joined)
        self.assertNotIn("ghp_", joined)
        self.assertNotIn("AIza", joined)

        default_ini = (PUFFER_DIR / "config" / "default.ini").read_text(encoding="utf-8")
        self.assertIn("max_train_seconds = 0", default_ini)
        self.assertIn("stop_margin_seconds = 0", default_ini)

        build_sh = (PUFFER_DIR / "build.sh").read_text(encoding="utf-8")
        self.assertIn('if [ -n "${PTXAS_FAST_COMPILE:-}" ]', build_sh)
        self.assertNotIn("PTXAS_FAST_COMPILE:-mid", build_sh)

        d6_text = D6_CONFIG_PATH.read_text(encoding="utf-8")
        self.assertIn("difficulty = 6", d6_text)
        self.assertIn("endless = 1", d6_text)

    def test_resume_auto_skips_incomplete_and_validates_layout(self) -> None:
        layout = json.loads(run_meta("layout").stdout)
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            drive_root = root / "drive"
            run_id = "demon_v7_run1"
            drive_ckpt_dir = drive_root / "checkpoints" / "brotato" / run_id
            local_ckpt = root / "local" / "ckpt"
            local_resume = root / "local" / "resume"
            drive_ckpt_dir.mkdir(parents=True)
            local_ckpt.mkdir(parents=True)

            def _write_triplet(
                directory: Path,
                name: str,
                step: int,
                epoch: int,
                layout_hash: str,
                include_state: bool = True,
                corrupt_meta: bool = False,
            ) -> Path:
                ckpt = directory / name
                ckpt.write_bytes(f"weights-{step}".encode("utf-8"))
                if include_state:
                    Path(str(ckpt) + ".state").write_bytes(f"state-{step}".encode("utf-8"))
                meta_path = Path(str(ckpt) + ".meta.json")
                if corrupt_meta:
                    meta_path.write_text("{truncated-json", encoding="utf-8")
                else:
                    meta_path.write_text(
                        json.dumps(
                            {
                                "base_commit": layout["base_commit"],
                                "obs_size": layout["obs_size"],
                                "actions": layout["actions"],
                                "num_atns": layout["num_atns"],
                                "layout_hash": layout_hash,
                                "global_step": step,
                                "epoch": epoch,
                            }
                        ),
                        encoding="utf-8",
                    )
                return ckpt

            _write_triplet(drive_ckpt_dir, "0000000000001000.bin", 1000, 1, layout["layout_hash"])
            ckpt_2000 = _write_triplet(drive_ckpt_dir, "0000000000002000.bin", 2000, 2, layout["layout_hash"])
            _write_triplet(drive_ckpt_dir, "0000000000003000.bin", 3000, 3, layout["layout_hash"], include_state=False)
            _write_triplet(drive_ckpt_dir, "0000000000004000.bin", 4000, 4, layout["layout_hash"], corrupt_meta=True)

            res = brotato_train_sync.prepare_resume(
                puffer_dir=PUFFER_DIR,
                drive_root=drive_root,
                local_ckpt_dir=local_ckpt,
                local_resume_dir=local_resume,
                resume_from="",
                resume_mode="auto",
                drive_ckpt_dir=drive_ckpt_dir,
                run_id=run_id,
                bin_obs_size=layout["obs_size"],
                bin_actions=layout["actions"],
                bin_num_atns=layout["num_atns"],
                expected_layout_hash=layout["layout_hash"],
            )
            self.assertEqual(res["mode"], "auto")
            self.assertEqual(Path(res["source_checkpoint"]), ckpt_2000)
            staged = Path(res["load_model_path"])
            self.assertEqual(staged, local_resume / "0000000000002000.bin")
            self.assertEqual(staged.read_bytes(), b"weights-2000")
            self.assertEqual(Path(str(staged) + ".state").read_bytes(), b"state-2000")
            self.assertEqual(len(res["skipped_incomplete"]), 2)

            # RESUME=off must start fresh even when valid checkpoints exist.
            fresh = brotato_train_sync.prepare_resume(
                puffer_dir=PUFFER_DIR,
                drive_root=drive_root,
                local_ckpt_dir=local_ckpt,
                local_resume_dir=local_resume,
                resume_from="",
                resume_mode="off",
                drive_ckpt_dir=drive_ckpt_dir,
                run_id=run_id,
                bin_obs_size=layout["obs_size"],
                bin_actions=layout["actions"],
                bin_num_atns=layout["num_atns"],
                expected_layout_hash=layout["layout_hash"],
            )
            self.assertEqual(fresh["mode"], "fresh")
            self.assertEqual(fresh["load_model_path"], "None")

            # Direct checkpoints/<run_id>/ layout fallback must also work.
            compat_run = "compat_run"
            compat_dir = drive_root / "checkpoints" / compat_run
            compat_dir.mkdir(parents=True)
            compat_ckpt = _write_triplet(compat_dir, "0000000000005000.bin", 5000, 5, layout["layout_hash"])
            compat_res = brotato_train_sync.prepare_resume(
                puffer_dir=PUFFER_DIR,
                drive_root=drive_root,
                local_ckpt_dir=root / "local" / "empty_ckpt",
                local_resume_dir=root / "local" / "compat_resume",
                resume_from="",
                resume_mode="auto",
                drive_ckpt_dir=drive_root / "checkpoints" / "brotato" / compat_run,
                run_id=compat_run,
                bin_obs_size=layout["obs_size"],
                bin_actions=layout["actions"],
                bin_num_atns=layout["num_atns"],
                expected_layout_hash=layout["layout_hash"],
            )
            self.assertEqual(compat_res["mode"], "auto")
            self.assertEqual(Path(compat_res["source_checkpoint"]), compat_ckpt)

            # If only mismatched-layout checkpoints exist, auto resume must fail closed.
            bad_run = "mismatch_run"
            bad_dir = drive_root / "checkpoints" / "brotato" / bad_run
            bad_dir.mkdir(parents=True)
            _write_triplet(bad_dir, "0000000000006000.bin", 6000, 6, "e" * 64)
            with self.assertRaises(RuntimeError) as ctx_bad:
                brotato_train_sync.prepare_resume(
                    puffer_dir=PUFFER_DIR,
                    drive_root=drive_root,
                    local_ckpt_dir=root / "local" / "empty_ckpt2",
                    local_resume_dir=root / "local" / "bad_resume",
                    resume_from="",
                    resume_mode="auto",
                    drive_ckpt_dir=bad_dir,
                    run_id=bad_run,
                    bin_obs_size=layout["obs_size"],
                    bin_actions=layout["actions"],
                    bin_num_atns=layout["num_atns"],
                    expected_layout_hash=layout["layout_hash"],
                )
            self.assertIn("layout_hash", str(ctx_bad.exception))

    def test_stop_budget_and_graceful_signal_sync_e2e(self) -> None:
        b360 = brotato_train_sync.compute_stop_budget(360.0)
        self.assertEqual(b360["limit_sec"], 21600.0)
        self.assertEqual(b360["margin_sec"], 600.0)
        self.assertEqual(b360["save_at_sec"], 21000.0)
        self.assertGreater(b360["watchdog_sec"], b360["save_at_sec"])
        self.assertLessEqual(b360["watchdog_sec"], b360["limit_sec"])

        b120 = brotato_train_sync.compute_stop_budget(120.0)
        self.assertEqual(b120["margin_sec"], 360.0)

        b20 = brotato_train_sync.compute_stop_budget(20.0)
        self.assertEqual(b20["margin_sec"], 60.0)

        b2 = brotato_train_sync.compute_stop_budget(2.0)
        self.assertEqual(b2["margin_sec"], 30.0)

        b0 = brotato_train_sync.compute_stop_budget(0.0)
        self.assertEqual(b0["limit_sec"], 0.0)
        self.assertEqual(b0["margin_sec"], 0.0)

        with self.assertRaises(ValueError):
            brotato_train_sync.compute_stop_budget(10.0, margin_minutes=10.0)

        # End-to-end real subprocess test: watchdog sends SIGTERM -> child saves triplet & CSV -> DriveSyncer syncs.
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            local_ckpt = root / "local" / "ckpt"
            drive_ckpt = root / "drive" / "ckpt"
            local_log = root / "local" / "log"
            drive_log = root / "drive" / "log"
            for d in (local_ckpt, drive_ckpt, local_log, drive_log):
                d.mkdir(parents=True)

            run_id = "sig_test_run"
            child_script = root / "dummy_trainer.py"
            child_script.write_text(
                "import json, signal, sys, time\n"
                "from pathlib import Path\n"
                "ckpt_dir = Path(sys.argv[1])\n"
                "csv_path = Path(sys.argv[2])\n"
                "stop = False\n"
                "def _h(sig, _f):\n"
                "    global stop\n"
                "    stop = True\n"
                "signal.signal(signal.SIGTERM, _h)\n"
                "signal.signal(signal.SIGINT, _h)\n"
                "print('started', flush=True)\n"
                "deadline = time.time() + 10.0\n"
                "while not stop and time.time() < deadline:\n"
                "    time.sleep(0.05)\n"
                "ckpt = ckpt_dir / '0000000000009999.bin'\n"
                "ckpt.write_bytes(b'final-weights')\n"
                "Path(str(ckpt) + '.state').write_bytes(b'final-state')\n"
                "Path(str(ckpt) + '.meta.json').write_text(json.dumps({'global_step': 9999}), encoding='utf-8')\n"
                "csv_path.write_text('agent_steps,epoch\\n# resume,agent_steps=9999,epoch=9,checkpoint=0000000000009999.bin\\n', encoding='utf-8')\n"
                "sys.exit(0 if stop else 2)\n",
                encoding="utf-8",
            )

            syncer = brotato_train_sync.DriveSyncer(
                local_ckpt_dir=local_ckpt,
                drive_ckpt_dir=drive_ckpt,
                local_log_dir=local_log,
                drive_log_dir=drive_log,
                run_id=run_id,
            )
            csv_local = local_log / f"{run_id}_metrics.csv"
            proc = subprocess.Popen(
                [sys.executable, str(child_script), str(local_ckpt), str(csv_local)],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
            )
            logs: list[str] = []
            controller = brotato_train_sync.GracefulTrainController(
                proc=proc,
                budget={"limit_sec": 0.4, "margin_sec": 0.2, "save_at_sec": 0.2, "watchdog_sec": 0.25},
                log_fn=logs.append,
            )
            controller.install()
            try:
                rc = proc.wait(timeout=10)
            finally:
                controller.cleanup()
            self.assertEqual(rc, 0)
            self.assertIsNotNone(controller.stop_reason)

            final_sync = syncer.sync_to_drive(timeout_sec=15.0, full=True)
            self.assertFalse(final_sync.timed_out)
            self.assertEqual((drive_ckpt / "0000000000009999.bin").read_bytes(), b"final-weights")
            self.assertEqual((drive_ckpt / "0000000000009999.bin.state").read_bytes(), b"final-state")
            self.assertTrue((drive_ckpt / "0000000000009999.bin.meta.json").is_file())
            self.assertIn("# resume,agent_steps=9999", (drive_log / f"{run_id}_metrics.csv").read_text(encoding="utf-8"))

    def test_metrics_csv_resume_marker_in_smoke_report(self) -> None:
        header = (
            "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,"
            "episode_length,endless_wave,loss_total,loss_policy,loss_value,"
            "loss_entropy,kl,clipfrac,vram_used_gb,vram_total_gb,gpu_percent\n"
        )
        with tempfile.TemporaryDirectory() as td:
            csv_path = Path(td) / "resumed_metrics.csv"
            csv_path.write_text(
                header
                + "1048576,1,10.0,500000,10,1.2,12,10.0,900,1.2,0.2,0.02,0.18,2.1,0.001,0.01,10.5,40.0,95\n"
                + "# resume,agent_steps=1048576,epoch=1,checkpoint=0000000001048576.bin,layout_hash=abc123\n"
                + "2097152,2,20.0,510000,12,1.8,18,16.0,1100,1.8,0.15,0.01,0.14,2.0,0.001,0.01,10.8,40.0,97\n",
                encoding="utf-8",
            )
            rep = Path(td) / "resumed_report.json"
            run_meta(
                "smoke-report",
                "--csv", str(csv_path),
                "--out", str(rep),
                "--run-id", "resumed_run",
                "--gpu-name", "NVIDIA A100-SXM4-40GB",
                "--cuda-arch", "sm_80",
                "--config-path", "config/brotato_d6_endless.ini",
                "--character", "demon",
                "--starting-weapon", "weapon_ghost_scepter",
                "--difficulty", "6",
                "--endless", "1",
                "--resumed-from", "0000000001048576.bin",
            )
            data = json.loads(rep.read_text(encoding="utf-8"))
            self.assertFalse(data["has_nan_or_inf"])
            self.assertTrue(data["step_monotonic"])
            self.assertEqual(data["rows"], 2)
            self.assertEqual(data["resume_count"], 1)
            self.assertEqual(data["resume_points"][0]["agent_steps"], 1048576)
            self.assertEqual(data["resume_points"][0]["epoch"], 1)
            self.assertEqual(data["resume_points"][0]["checkpoint"], "0000000001048576.bin")

    def test_startup_ini_sync_and_optional_empty_csv_cells(self) -> None:
        nb = json.loads(NOTEBOOK_PATH.read_text(encoding="utf-8"))
        joined = "\n".join("".join(c.get("source", [])) for c in nb.get("cells", []))
        self.assertIn("sync_startup_ini", joined)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            local_ckpt = root / "local_ckpt"
            drive_ckpt = root / "drive_ckpt"
            local_log = root / "local_log"
            drive_log = root / "drive_log"
            for d in (local_ckpt, drive_ckpt, local_log, drive_log):
                d.mkdir(parents=True, exist_ok=True)

            run_id = "run_f14_startup"
            syncer = brotato_train_sync.DriveSyncer(
                local_ckpt_dir=local_ckpt,
                drive_ckpt_dir=drive_ckpt,
                local_log_dir=local_log,
                drive_log_dir=drive_log,
                run_id=run_id,
            )

            def _delayed_write() -> None:
                time.sleep(0.15)
                (local_log / f"{run_id}.ini").write_text(
                    "# PufferLib log v1\n[env]\nsnapshot_pool_size = 128\nsnapshot_max_wave = 10\n",
                    encoding="utf-8",
                )

            writer = threading.Thread(target=_delayed_write, daemon=True)
            writer.start()
            res = syncer.sync_startup_ini(timeout_sec=10.0, wait_sec=5.0, poll_sec=0.05)
            writer.join(timeout=2.0)

            self.assertFalse(res.timed_out)
            self.assertEqual(res.warnings, [])
            self.assertEqual(res.copied_priority, [f"{run_id}.ini"])
            self.assertIn("snapshot_max_wave = 10", (drive_log / f"{run_id}.ini").read_text(encoding="utf-8"))

            csv_path = local_log / f"{run_id}_metrics.csv"
            csv_path.write_text(
                "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,"
                "episode_length,endless_wave,loss_total,loss_policy,loss_value,"
                "loss_entropy,kl,clipfrac,vram_used_gb,vram_total_gb,gpu_percent,"
                "perf_wave1,perf_snapshot,episode_return_wave1,episode_return_snapshot,"
                "snapshot_starts,start_wave_mean,lr,ent_coef\n"
                "1048576,1,10.0,500000,10,1.5,12,10.0,900,1.5,0.2,0.02,0.18,2.1,0.001,0.01,10.5,24.0,95,"
                "1.500000,,10.000000,,0,1.000000,0.001,0.02\n",
                encoding="utf-8",
            )
            report_out = root / "smoke_f14.json"
            run_meta(
                "smoke-report",
                "--csv", str(csv_path),
                "--out", str(report_out),
                "--run-id", run_id,
                "--gpu-name", "NVIDIA L4",
                "--cuda-arch", "sm_89",
                "--config-path", "config/brotato_d6_endless.ini",
                "--character", "demon",
                "--starting-weapon", "weapon_ghost_scepter",
                "--difficulty", "6",
                "--endless", "1",
            )
            rep = json.loads(report_out.read_text(encoding="utf-8"))
            self.assertFalse(rep["has_nan_or_inf"])
            self.assertEqual(rep["rows"], 1)

    def test_structural_hash_refactor_invariance_and_norm_sensitivity(self) -> None:
        import re
        import shutil
        policy_dir = str(PUFFER_DIR / "ocean" / "brotato" / "policy")
        if policy_dir not in sys.path:
            sys.path.insert(0, policy_dir)
        import brotato_train_meta  # type: ignore
        import export_policy  # type: ignore

        base_layout = brotato_train_meta.read_layout(PUFFER_DIR)
        self.assertEqual(base_layout["hash_scheme"], "structural_v1")
        self.assertEqual(base_layout["field_specs_count"], base_layout["obs_size"])
        self.assertEqual(base_layout["layout_hash"], brotato_train_meta.V8_STRUCTURAL_LAYOUT_HASH)

        with tempfile.TemporaryDirectory(prefix="bt_struct_hash_") as td:
            fake_puffer = Path(td) / "Pufferlib"
            fake_core = fake_puffer / "ocean" / "brotato"
            fake_bridge = fake_core / "bridge"
            fake_policy = fake_core / "policy"
            fake_bridge.mkdir(parents=True, exist_ok=True)
            fake_policy.mkdir(parents=True, exist_ok=True)

            for hdr in export_policy.CORE_HEADERS:
                shutil.copy2(PUFFER_DIR / "ocean" / "brotato" / hdr, fake_core / hdr)
            shutil.copy2(
                PUFFER_DIR / "ocean" / "brotato" / "bridge" / "state_contract.json",
                fake_bridge / "state_contract.json",
            )
            shutil.copy2(
                PUFFER_DIR / "ocean" / "brotato" / "policy" / "export_policy.py",
                fake_policy / "export_policy.py",
            )

            # 1. Pure refactor of bt_core_observe (rename local variable, extract helper, resize BT_MAX): hash unchanged.
            core_h = fake_core / "brotato_core.h"
            orig_core = core_h.read_text(encoding="utf-8")
            refactored_core = orig_core.replace(
                "    int b = 0;\n",
                "    int obs_cursor = 0;\n",
                1,
            ).replace("o[b++]", "o[obs_cursor++]").replace(
                "o[obs_cursor++] = s->regen / 30.0f;",
                "float regen_val = s->regen; o[obs_cursor++] = regen_val / 30.0f;",
                1,
            )
            self.assertNotEqual(refactored_core, orig_core)
            core_h.write_text(refactored_core, encoding="utf-8")

            state_h = fake_core / "brotato_state.h"
            orig_state = state_h.read_text(encoding="utf-8")
            state_h.write_text(orig_state.replace("#define BT_MAX 352", "#define BT_MAX 512"), encoding="utf-8")

            refactored_layout = brotato_train_meta.read_layout(fake_puffer)
            self.assertEqual(refactored_layout["layout_hash"], base_layout["layout_hash"])
            self.assertEqual(refactored_layout["obs_layout_sha256"], base_layout["obs_layout_sha256"])
            self.assertEqual(refactored_layout["encoder_layout_sha256"], base_layout["encoder_layout_sha256"])
            self.assertNotEqual(refactored_layout["core_revision"]["brotato_core.h"], base_layout["core_revision"]["brotato_core.h"])

            # 2. Changing a single field's normalization constant must change the structural hash.
            state_h.write_text(
                orig_state.replace("#define BT_BAN_MAX_TOKEN 8", "#define BT_BAN_MAX_TOKEN 16"),
                encoding="utf-8",
            )
            norm_changed = brotato_train_meta.read_layout(fake_puffer)
            self.assertNotEqual(norm_changed["layout_hash"], base_layout["layout_hash"])
            self.assertNotEqual(norm_changed["obs_layout_sha256"], base_layout["obs_layout_sha256"])

            # 3. Changing BT_ARENA_W normalization must also change the structural hash.
            state_h.write_text(
                orig_state.replace("#define BT_ARENA_W 2048.0f", "#define BT_ARENA_W 1024.0f"),
                encoding="utf-8",
            )
            arena_changed = brotato_train_meta.read_layout(fake_puffer)
            self.assertNotEqual(arena_changed["layout_hash"], base_layout["layout_hash"])
            state_h.write_text(orig_state, encoding="utf-8")

            # 4. Changing an encoder dimension (BT_ENC_EMB_D) must change encoder_layout_sha256 and layout_hash.
            enc_hdr = fake_core / "brotato_enc_layout.h"
            orig_enc = enc_hdr.read_text(encoding="utf-8")
            enc_hdr.write_text(
                orig_enc.replace("#define BT_ENC_EMB_D       16", "#define BT_ENC_EMB_D       8"),
                encoding="utf-8",
            )
            enc_changed = brotato_train_meta.read_layout(fake_puffer)
            self.assertEqual(enc_changed["obs_layout_sha256"], base_layout["obs_layout_sha256"])
            self.assertNotEqual(enc_changed["encoder_layout_sha256"], base_layout["encoder_layout_sha256"])
            self.assertNotEqual(enc_changed["layout_hash"], base_layout["layout_hash"])
            enc_hdr.write_text(orig_enc, encoding="utf-8")

        # 5. Direct structural field mutations (norm, dim, order, source) must all alter layout_hash.
        schema = export_policy.read_core_schema(core_dir=PUFFER_DIR / "ocean" / "brotato")
        actions = int(schema.constants["actions"])
        slots = int(schema.constants["slots"])
        action_bounds = schema.constants["action_bounds"]
        action_map = export_policy.build_action_map(actions, slots, action_bounds)
        enc = schema.constants["brotato_encoder"]
        h0 = export_policy.compute_structural_layout_hash(
            schema.obs_size, actions, schema.field_specs, action_bounds, action_map, enc, 8
        )["layout_hash"]
        self.assertEqual(h0, base_layout["layout_hash"])

        specs_norm = [dict(x) for x in schema.field_specs]
        specs_norm[2]["norm"] = "div:60"
        self.assertNotEqual(
            export_policy.compute_structural_layout_hash(
                schema.obs_size, actions, specs_norm, action_bounds, action_map, enc, 8
            )["layout_hash"],
            h0,
        )

        specs_order = [dict(x) for x in schema.field_specs]
        specs_order[1], specs_order[2] = specs_order[2], specs_order[1]
        self.assertNotEqual(
            export_policy.compute_structural_layout_hash(
                schema.obs_size, actions, specs_order, action_bounds, action_map, enc, 8
            )["layout_hash"],
            h0,
        )

        specs_dim = [dict(x) for x in schema.field_specs]
        specs_dim[1]["dim"] = 2
        self.assertNotEqual(
            export_policy.compute_structural_layout_hash(
                schema.obs_size, actions, specs_dim, action_bounds, action_map, enc, 8
            )["layout_hash"],
            h0,
        )

        # Verify v7 structural hash constant matches v7 field_specs + v7 encoder + contract v7.
        enc_v7 = dict(enc, obs_size=737, cont_dim=708, packed_raw=996, packed_dim=1000)
        h_v7 = export_policy.compute_structural_layout_hash(
            737, actions, schema.field_specs[:737], action_bounds, action_map, enc_v7, 7
        )["layout_hash"]
        self.assertEqual(h_v7, brotato_train_meta.V7_STRUCTURAL_LAYOUT_HASH)

        # Verify C/CUDA PUF_LEGACY_LAYOUT_HASH_MAP in src/pufferl.cu matches Python LEGACY_LAYOUT_HASH_MAP.
        pufferl_src = (PUFFER_DIR / "src" / "pufferl.cu").read_text(encoding="utf-8")
        m_tbl = re.search(
            r"PUF_LEGACY_LAYOUT_HASH_MAP\[\]\s*=\s*\{(.*?)\n\};",
            pufferl_src,
            re.DOTALL,
        )
        self.assertIsNotNone(m_tbl)
        c_rows = re.findall(
            r'\{\s*"([0-9a-f]{64})"\s*,\s*"([0-9a-f]{64})"\s*,\s*(\d+)\s*,\s*(\d+)\s*,?\s*\}',
            m_tbl.group(1),
        )
        c_map = {leg: (st, int(obs), int(act)) for leg, st, obs, act in c_rows}
        py_map = {
            leg: (info["structural_hash"], int(info["obs_size"]), int(info["actions"]))
            for leg, info in brotato_train_meta.LEGACY_LAYOUT_HASH_MAP.items()
        }
        self.assertEqual(c_map, py_map)

    def test_legacy_hash_compat_and_resume_path(self) -> None:
        import brotato_train_meta  # type: ignore

        layout = brotato_train_meta.read_layout(PUFFER_DIR)
        v7_legacy_a = "36e3ef764e26fb65e3daec660d6513ed9aba2d6e6bad2c76413e63a86f1616b7"
        v7_legacy_b = "a818a64207e6ae585b920b6ef74fd07fed9f80b02503313d66b5e6d553a62e61"
        v8_legacy = "88b4a430b9a2a6b23a5562134653e12476ad301f760036b2ea86ac5b264ef77f"
        unknown_legacy = "deadbeef" * 8

        # v7 legacy hashes match v7 structural hash and each other at (737, 56), rejected at (875, 56).
        for lh in (v7_legacy_a, v7_legacy_b):
            ok_v7, _ = brotato_train_meta.check_layout_hash_compatible(
                lh, 737, 56, brotato_train_meta.V7_STRUCTURAL_LAYOUT_HASH, 737, 56
            )
            self.assertTrue(ok_v7)
            ok_v8, _ = brotato_train_meta.check_layout_hash_compatible(
                lh, 875, 56, layout["layout_hash"], 875, 56
            )
            self.assertFalse(ok_v8)
        ok_cross_v7, _ = brotato_train_meta.check_layout_hash_compatible(
            v7_legacy_a, 737, 56, v7_legacy_b, 737, 56
        )
        self.assertTrue(ok_cross_v7)

        # v8 legacy hash matches v8 structural hash at (875, 56), rejected at (737, 56).
        ok_v8_leg, mode_v8 = brotato_train_meta.check_layout_hash_compatible(
            v8_legacy, 875, 56, layout["layout_hash"], 875, 56
        )
        self.assertTrue(ok_v8_leg)
        self.assertIn("legacy_map", mode_v8)
        self.assertFalse(
            brotato_train_meta.check_layout_hash_compatible(
                v8_legacy, 737, 56, brotato_train_meta.V7_STRUCTURAL_LAYOUT_HASH, 737, 56
            )[0]
        )
        self.assertFalse(
            brotato_train_meta.check_layout_hash_compatible(
                unknown_legacy, 875, 56, layout["layout_hash"], 875, 56
            )[0]
        )

        # Resume path (prepare_resume auto & explicit): accepts legacy v8, rejects v7 & unknown.
        with tempfile.TemporaryDirectory(prefix="bt_legacy_resume_") as td:
            root = Path(td)
            drive_root = root / "drive"
            drive_ckpt = drive_root / "checkpoints" / "brotato" / "run_v8_leg"
            local_ckpt = root / "local_ckpt"
            local_resume = root / "local_resume"
            drive_ckpt.mkdir(parents=True, exist_ok=True)
            local_ckpt.mkdir(parents=True, exist_ok=True)

            def _write_ckpt(name: str, obs: int, lhash: str) -> Path:
                p = drive_ckpt / name
                p.write_bytes(b"\x00" * 32)
                Path(str(p) + ".state").write_bytes(b"state")
                Path(str(p) + ".meta.json").write_text(
                    json.dumps(
                        {
                            "base_commit": "3b48b8b",
                            "obs_size": obs,
                            "actions": 56,
                            "num_atns": 1,
                            "layout_hash": lhash,
                        }
                    ),
                    encoding="utf-8",
                )
                return p

            v8_leg_ckpt = _write_ckpt("0000000001048576.bin", 875, v8_legacy)
            res_auto = brotato_train_sync.prepare_resume(
                puffer_dir=PUFFER_DIR,
                drive_root=drive_root,
                local_ckpt_dir=local_ckpt,
                local_resume_dir=local_resume,
                resume_from="",
                bin_obs_size=875,
                bin_actions=56,
                bin_num_atns=1,
                expected_layout_hash=layout["layout_hash"],
                resume_mode="auto",
                drive_ckpt_dir=drive_ckpt,
                run_id="run_v8_leg",
            )
            self.assertEqual(res_auto["mode"], "auto")
            self.assertEqual(Path(res_auto["source_checkpoint"]), v8_leg_ckpt)
            self.assertEqual(res_auto["verification"]["layout_hash_match_mode"], "legacy_map:v8_legacy_3b48b8b")

            # Explicit resume with v7 legacy or unknown legacy hash must fail loudly.
            for bad_name, bad_obs, bad_hash in (
                ("0000000002000000.bin", 737, v7_legacy_a),
                ("0000000002000001.bin", 737, v7_legacy_b),
                ("0000000002000002.bin", 875, v7_legacy_a),
                ("0000000002000003.bin", 875, unknown_legacy),
            ):
                bad_p = _write_ckpt(bad_name, bad_obs, bad_hash)
                with self.assertRaises(RuntimeError) as ctx:
                    brotato_train_sync.prepare_resume(
                        puffer_dir=PUFFER_DIR,
                        drive_root=drive_root,
                        local_ckpt_dir=local_ckpt,
                        local_resume_dir=local_resume,
                        resume_from=str(bad_p),
                        bin_obs_size=875,
                        bin_actions=56,
                        bin_num_atns=1,
                        expected_layout_hash=layout["layout_hash"],
                        resume_mode="auto",
                        drive_ckpt_dir=drive_ckpt,
                        run_id="run_v8_leg",
                    )
                self.assertIn("layout_hash", str(ctx.exception))

    def test_build_inputs_hash_without_git_and_embedded_fallback(self) -> None:
        import os
        import shutil
        import stat
        import brotato_train_meta

        src_hash = brotato_train_meta.compute_build_inputs_hash(PUFFER_DIR)
        self.assertEqual(len(src_hash), 64)
        src_layout = brotato_train_meta.read_layout(PUFFER_DIR)

        with tempfile.TemporaryDirectory() as td:
            pkg = Path(td) / "no_git_pkg"
            pkg.mkdir()
            shutil.copy2(PUFFER_DIR / "build.sh", pkg / "build.sh")
            shutil.copytree(PUFFER_DIR / "src", pkg / "src")
            shutil.copytree(PUFFER_DIR / "vendor", pkg / "vendor")
            shutil.copytree(
                PUFFER_DIR / "ocean" / "brotato",
                pkg / "ocean" / "brotato",
                ignore=shutil.ignore_patterns("__pycache__", "bridge"),
            )
            (pkg / "ocean" / "brotato" / "bridge").mkdir(parents=True)
            shutil.copy2(
                PUFFER_DIR / "ocean" / "brotato" / "bridge" / "state_contract.json",
                pkg / "ocean" / "brotato" / "bridge" / "state_contract.json",
            )

            # CRLF normalization must preserve the exact build_inputs_hash across checkouts.
            hdr = pkg / "src" / "puffer_build_info.h"
            hdr.write_bytes(hdr.read_bytes().replace(b"\n", b"\r\n"))
            pkg_hash = brotato_train_meta.compute_build_inputs_hash(pkg)
            self.assertEqual(pkg_hash, src_hash)

            # Without .git and without a binary, base_commit is "unknown" unless overridden.
            old_override = os.environ.pop("PUFFER_GIT_COMMIT_OVERRIDE", None)
            try:
                no_git_layout = brotato_train_meta.read_layout(pkg)
                self.assertEqual(no_git_layout["base_commit"], "unknown")

                fake_bin = pkg / "puffer_brotato_probe"
                payload = json.dumps(
                    {
                        "env": "brotato",
                        "obs_size": src_layout["obs_size"],
                        "num_atns": 1,
                        "act_n": src_layout["actions"],
                        "layout_hash": src_layout["layout_hash"],
                        "git_commit": "deadbeef1234567890abcdef1234567890abcdef",
                        "build_inputs_hash": pkg_hash,
                        "cuda_arch": "sm_80,sm_90",
                        "nvcc_version": "13.3.73",
                    }
                )
                fake_bin.write_text(f"#!/usr/bin/env bash\necho '{payload}'\n", encoding="utf-8")
                fake_bin.chmod(fake_bin.stat().st_mode | stat.S_IXUSR)

                with_bin_layout = brotato_train_meta.read_layout(pkg, bin_path=fake_bin)
                self.assertEqual(with_bin_layout["base_commit"], "deadbeef1234567890abcdef1234567890abcdef")

                ver_ok = brotato_train_meta.verify_binary_matches_source(pkg, fake_bin)
                self.assertTrue(ver_ok["matches"])

                hdr.write_text(hdr.read_text(encoding="utf-8") + "\n/* change */\n", encoding="utf-8")
                ver_drift = brotato_train_meta.verify_binary_matches_source(pkg, fake_bin)
                self.assertFalse(ver_drift["matches"])
                self.assertFalse(ver_drift["inputs_match"])
            finally:
                if old_override is not None:
                    os.environ["PUFFER_GIT_COMMIT_OVERRIDE"] = old_override

    def test_build_sh_multi_arch_and_dep_freshness(self) -> None:
        import os

        build_sh = (PUFFER_DIR / "build.sh").read_text(encoding="utf-8")
        self.assertIn("PUFFER_BROTATO_SPLIT_TU", build_sh)
        self.assertIn("brotato_gpu_eval.cu", build_sh)
        self.assertIn("build_info.o", build_sh)
        self.assertIn("MemAvailable", build_sh)

        # Extract resolve_cuda_arch_flags and test real bash parsing directly.
        m_arch = build_sh.index("resolve_cuda_arch_flags()")
        m_arch_end = build_sh.index('resolve_cuda_arch_flags "$ARCH"', m_arch)
        arch_fn = build_sh[m_arch:m_arch_end]

        def _eval_arch(spec: str) -> subprocess.CompletedProcess[str]:
            script = (
                "set -e\n"
                + arch_fn
                + f'\nresolve_cuda_arch_flags "{spec}"\n'
                + 'printf "LABEL=%s\\nSLUG=%s\\nFLAGS=%s\\n" "$CUDA_ARCH_LABEL" "$CUDA_ARCH_SLUG" "${CUDA_ARCH_FLAGS[*]}"\n'
            )
            return subprocess.run(["bash", "-c", script], capture_output=True, text=True, check=False)

        r1 = _eval_arch("native")
        self.assertEqual(r1.returncode, 0, r1.stderr)
        self.assertIn("FLAGS=-arch=native", r1.stdout)

        r2 = _eval_arch("sm_80,sm_90")
        self.assertEqual(r2.returncode, 0, r2.stderr)
        self.assertIn("LABEL=sm_80,sm_90", r2.stdout)
        self.assertIn("SLUG=sm_80_sm_90", r2.stdout)
        self.assertIn("FLAGS=-gencode arch=compute_80,code=sm_80 -gencode arch=compute_90,code=sm_90", r2.stdout)

        r3 = _eval_arch("sm_80;sm_90+ptx")
        self.assertEqual(r3.returncode, 0, r3.stderr)
        self.assertIn("code=[sm_90,compute_90]", r3.stdout)

        r_bad = _eval_arch("bogus_arch")
        self.assertNotEqual(r_bad.returncode, 0)

        # Extract dep_is_fresh and test Makefile .d parsing (line continuations & escaped spaces).
        m_dep = build_sh.index("dep_is_fresh()")
        m_dep_end = build_sh.index("COMMON_CU_FLAGS=", m_dep)
        dep_fn = build_sh[m_dep:m_dep_end]

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            h1 = root / "a.h"
            h2 = root / "dir with space" / "b.h"
            h2.parent.mkdir(parents=True)
            h1.write_text("int a;\n", encoding="utf-8")
            h2.write_text("int b;\n", encoding="utf-8")
            obj = root / "unit.o"
            dep = root / "unit.d"
            obj.write_bytes(b"obj")
            os.utime(h1, (1000, 1000))
            os.utime(h2, (1000, 1000))
            os.utime(obj, (2000, 2000))
            escaped_h2 = str(h2).replace(" ", "\\ ")
            dep.write_text(
                f"{obj}: {h1} \\\n  {escaped_h2}\n",
                encoding="utf-8",
            )

            def _check_fresh(force: int = 0) -> int:
                script = f"FORCE_REBUILD={force}\n" + dep_fn + f'\ndep_is_fresh "{obj}" "{dep}"\n'
                return subprocess.run(["bash", "-c", script], capture_output=True, text=True).returncode

            self.assertEqual(_check_fresh(0), 0)
            self.assertNotEqual(_check_fresh(1), 0)
            os.utime(h2, (3000, 3000))
            self.assertNotEqual(_check_fresh(0), 0)
            os.utime(obj, (4000, 4000))
            self.assertEqual(_check_fresh(0), 0)
            h1.unlink()
            self.assertNotEqual(_check_fresh(0), 0)


if __name__ == "__main__":
    unittest.main()
