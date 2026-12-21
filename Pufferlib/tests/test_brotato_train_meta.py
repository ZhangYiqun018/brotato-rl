#!/usr/bin/env python3
from __future__ import annotations

import ast
import json
import subprocess
import sys
import tempfile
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
            self.assertEqual(res1.copied_priority, ["run_x_metrics.csv", "run_x.ini"])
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
            self.assertEqual(res2.copied_priority, ["run_x_metrics.csv", "run_x.ini"])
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
        self.assertIn('RESUME_FROM = ""', joined)
        self.assertIn("SYNC_TIMEOUT_SEC = 45", joined)
        self.assertIn("FINAL_SYNC_TIMEOUT_SEC = 180", joined)
        self.assertIn("DriveSyncer", joined)
        self.assertIn("prepare_resume", joined)
        self.assertIn("resolve_run_schedule", joined)
        self.assertIn("full=True", joined)
        self.assertNotIn("rsync", joined)
        self.assertIn('"sm_80"', joined)
        self.assertIn('"sm_89"', joined)
        self.assertIn('"sm_90"', joined)
        self.assertIn('"T4"', joined)
        self.assertIn("runtime.unassign()", joined)
        self.assertNotIn("ghp_", joined)
        self.assertNotIn("AIza", joined)

        build_sh = (PUFFER_DIR / "build.sh").read_text(encoding="utf-8")
        self.assertIn('if [ -n "${PTXAS_FAST_COMPILE:-}" ]', build_sh)
        self.assertNotIn("PTXAS_FAST_COMPILE:-mid", build_sh)

        d6_text = D6_CONFIG_PATH.read_text(encoding="utf-8")
        self.assertIn("difficulty = 6", d6_text)
        self.assertIn("endless = 1", d6_text)


if __name__ == "__main__":
    unittest.main()
