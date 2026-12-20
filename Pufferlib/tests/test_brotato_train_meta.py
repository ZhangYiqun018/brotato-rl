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
META_TOOL = PUFFER_DIR / "tools" / "brotato_train_meta.py"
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
