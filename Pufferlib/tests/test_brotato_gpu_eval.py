#!/usr/bin/env python3
from __future__ import annotations

import ast
import importlib.util
import json
import os
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tempfile

import pytest

PUFFER_DIR = Path(__file__).resolve().parents[1]
TOOLS_DIR = PUFFER_DIR / "tools"
POLICY_DIR = PUFFER_DIR / "ocean" / "brotato" / "policy"
BRIDGE_DIR = PUFFER_DIR / "ocean" / "brotato" / "bridge"
GPU_EVAL_TOOL = TOOLS_DIR / "brotato_gpu_eval.py"
POLICY_IO = TOOLS_DIR / "brotato_policy_io.py"
REPORT_TOOL = TOOLS_DIR / "brotato_run_report.py"
EVAL_TABLE = BRIDGE_DIR / "eval_policy_table.py"
NOTEBOOK_PATH = PUFFER_DIR / "colab" / "brotato_train.ipynb"

for _p in (str(TOOLS_DIR), str(POLICY_DIR), str(BRIDGE_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import brotato_gpu_eval  # noqa: E402
import brotato_train_meta  # noqa: E402
import export_policy  # noqa: E402
import policy_reference  # noqa: E402


def _create_synthetic_ckpt(ckpt_dir: Path, run_id: str, step: int, hidden: int, layers: int) -> Path:
    layout_info = brotato_train_meta.read_layout(PUFFER_DIR)
    core_schema = export_policy.read_core_schema(core_dir=PUFFER_DIR / "ocean" / "brotato")
    obs_size = int(layout_info["obs_size"])
    actions = int(layout_info["actions"])
    weight_layout = export_policy.build_layout(
        obs_size, hidden, layers, actions, False,
        encoder_cfg=core_schema.constants.get("brotato_encoder"),
    )

    ckpt_dir.mkdir(parents=True, exist_ok=True)
    ckpt_path = ckpt_dir / f"{step:016d}.bin"
    rng = random.Random(20261222 + step)
    export_policy.write_trainer_checkpoint(
        str(ckpt_path),
        weight_layout,
        lambda _name, _idx: policy_reference.f32(rng.uniform(-0.2, 0.2)),
    )

    meta = {
        "env_name": "brotato",
        "run_id": run_id,
        "base_commit": layout_info["base_commit"],
        "layout_hash": layout_info["layout_hash"],
        "obs_size": obs_size,
        "actions": actions,
        "num_atns": 1,
        "hidden_size": hidden,
        "num_layers": layers,
        "total_elems": export_policy.trainer_checkpoint_floats(weight_layout),
        "global_step": step,
        "epoch": 2,
        "elapsed_sec": 30.0,
        "character": "demon",
        "starting_weapon": "weapon_ghost_scepter",
        "difficulty": 6,
        "endless": 1,
    }
    Path(str(ckpt_path) + ".meta.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    return ckpt_path


def _run_py(script: Path, *args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(script), *args],
        cwd=str(PUFFER_DIR),
        capture_output=True,
        text=True,
        check=check,
    )


def _run_report(*args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    if importlib.util.find_spec("matplotlib") is not None:
        cmd = [sys.executable, str(REPORT_TOOL), *args]
    else:
        uv_bin = shutil.which("uv") or str(Path.home() / ".local" / "bin" / "uv")
        if Path(uv_bin).is_file():
            cmd = [uv_bin, "run", "--no-project", "--with", "matplotlib", "python", str(REPORT_TOOL), *args]
        else:
            cmd = [sys.executable, str(REPORT_TOOL), *args]
    return subprocess.run(cmd, cwd=str(PUFFER_DIR), capture_output=True, text=True, check=check)


def test_cpu_eval_pipeline_parity_and_report_integration() -> None:
    run_id = "f12_eval_smoke"
    step = 2097152
    with tempfile.TemporaryDirectory(prefix="bt_f12_eval_") as td:
        root = Path(td)
        fake_drive = root / "drive"
        ckpt_dir = fake_drive / "checkpoints" / "brotato" / run_id
        evals_root = fake_drive / "evals"
        policies_root = fake_drive / "policies"
        cpu_run_root = root / "cpu_ref"
        reports_dir = root / "reports"

        ckpt_path = _create_synthetic_ckpt(ckpt_dir, run_id=run_id, step=step, hidden=16, layers=2)

        # Create minimal training log so `brotato_run_report.py show` renders both curves and eval table.
        logs_dir = fake_drive / "logs" / "brotato"
        logs_dir.mkdir(parents=True, exist_ok=True)
        (logs_dir / f"{run_id}_metrics.csv").write_text(
            "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,vram_used_gb,vram_total_gb\n"
            "1048576,1,15.0,70000.0,64,2.0,40.0,15.0,10.0,24.0\n"
            "2097152,2,30.0,72000.0,64,2.5,55.0,22.0,10.2,24.0\n",
            encoding="utf-8",
        )

        # 1. Run brotato_gpu_eval.py on real CPU simulator backend (both sample and argmax).
        for mode in ("sample", "argmax"):
            out_dir = root / f"eval_{mode}"
            res = _run_py(
                GPU_EVAL_TOOL,
                "--puffer-dir", str(PUFFER_DIR),
                "--checkpoint", str(ckpt_path),
                "--backend", "cpu",
                "--characters", "demon,bull",
                "--seeds", "3",
                "--seed-start", "1",
                "--action-mode", mode,
                "--danger", "6",
                "--endless",
                "--max-seconds", "45",
                "--sim-workers", "2",
                "--cpu-run-root", str(cpu_run_root),
                "--out-dir", str(out_dir),
                "--quiet",
            )
            assert res.returncode == 0, res.stderr
            eval_json = json.loads((out_dir / "eval_table.json").read_text(encoding="utf-8"))
            eval_md = (out_dir / "eval_table.md").read_text(encoding="utf-8")

            assert eval_json["backend"] == "cpu"
            assert eval_json["config"]["start_wave"] == 1
            assert eval_json["config"]["snapshot_pool_disabled"] is True
            assert eval_json["config"]["curriculum_disabled"] is True
            assert eval_json["config"]["danger"] == 6
            assert eval_json["config"]["endless"] is True
            assert eval_json["config"]["action_mode"] == mode
            assert eval_json["overall"]["characters"] == 2
            assert eval_json["overall"]["episodes_usable"] == 6
            assert eval_json["overall"]["pooled_p90_wave"] is not None
            assert eval_json["overall"]["max_wave"] is not None
            assert eval_json["overall"]["macro_mean_survival_s"] is not None
            assert "p90 波次" in eval_md
            assert "平均存活(s)" in eval_md

            for row in eval_json["summary"]:
                assert row["episodes_usable"] == 3
                assert row["mean_wave"] is not None and row["mean_wave"] >= 1.0
                assert row["median_wave"] is not None
                assert row["p90_wave"] is not None
                assert row["max_wave"] is not None
                assert row["mean_survival_s"] is not None and row["mean_survival_s"] > 0.0
                ep_rows = eval_json["episodes"][row["character_id"]]
                expected_surv = round(sum(e["ticks"] / 60.0 for e in ep_rows) / len(ep_rows), 2)
                assert abs(row["mean_survival_s"] - expected_surv) <= 0.01

        # 2. Cross-check against eval_policy_table.py on the exact same checkpoint & seeds.
        exp_res = _run_py(
            POLICY_IO,
            "--puffer-dir", str(PUFFER_DIR),
            "export",
            "--checkpoint", str(ckpt_path),
            "--policies-root", str(policies_root),
            "--run-id", run_id,
            "--step", str(step),
            "--no-compress",
        )
        exported_dir = Path(json.loads(exp_res.stdout)["out_dir"])
        ref_json = root / "ref_policy_table.json"
        ref_res = _run_py(
            EVAL_TABLE,
            "--policy", str(exported_dir),
            "--characters", "demon,bull",
            "--seeds", "3",
            "--seed-start", "1",
            "--action-mode", "sample",
            "--danger", "6",
            "--endless",
            "--start-wave", "1",
            "--max-seconds", "45",
            "--sim-workers", "2",
            "--run-root", str(cpu_run_root),
            "--json", str(ref_json),
            "--quiet",
        )
        assert ref_res.returncode == 0, ref_res.stderr
        ref_data = json.loads(ref_json.read_text(encoding="utf-8"))
        sample_eval = json.loads((root / "eval_sample" / "eval_table.json").read_text(encoding="utf-8"))
        parity = brotato_gpu_eval.compare_episode_tables(sample_eval["episodes"], ref_data["sim_episodes"])
        assert parity["exact_match"] is True, parity
        assert parity["episodes_compared"] == 6

        # 3. Write to Drive layout evals/<run_id>/<step>/ and verify brotato_run_report.py integration.
        res_drive = _run_py(
            GPU_EVAL_TOOL,
            "--puffer-dir", str(PUFFER_DIR),
            "--checkpoint", str(ckpt_dir),
            "--backend", "cpu",
            "--characters", "demon,bull",
            "--seeds", "2",
            "--seed-start", "1",
            "--action-mode", "argmax",
            "--danger", "6",
            "--endless",
            "--max-seconds", "30",
            "--sim-workers", "2",
            "--cpu-run-root", str(cpu_run_root),
            "--evals-root", str(evals_root),
            "--action-repeat", "3",
            "--quiet",
        )
        assert res_drive.returncode == 0, res_drive.stderr
        step_dir = evals_root / run_id / str(step)
        data = json.loads((step_dir / "eval_table.json").read_text(encoding="utf-8"))
        assert data["config"]["action_repeat"] == 3
        assert data["timing"]["total_frames"] > data["timing"]["total_steps"]
        assert (step_dir / "eval_table.md").is_file()
        assert (evals_root / run_id / "latest.json").is_file()

        # 3a. list shows eval(1)
        list_json = json.loads(
            _run_report("list", "--source", "local", "--drive-root", str(fake_drive), "--format", "json").stdout
        )
        by_id = {r["run_id"]: r for r in list_json}
        assert by_id[run_id]["has_evals"] is True
        assert by_id[run_id]["eval_count"] == 1
        assert by_id[run_id]["latest_eval_step"] == str(step)
        list_md = _run_report("list", "--source", "local", "--drive-root", str(fake_drive)).stdout
        assert "eval(1)" in list_md

        # 3b. eval subcommand (--list-steps, json, markdown with sort/top)
        steps_out = json.loads(
            _run_report(
                "eval", run_id, "--source", "local", "--drive-root", str(fake_drive),
                "--list-steps", "--format", "json",
            ).stdout
        )
        assert steps_out["steps"] == [str(step)]

        eval_cmd_json = json.loads(
            _run_report(
                "eval", run_id, "--source", "local", "--drive-root", str(fake_drive),
                "--step", "latest", "--format", "json",
            ).stdout
        )
        assert eval_cmd_json["step"] == str(step)
        assert eval_cmd_json["data"]["overall"]["characters"] == 2

        eval_cmd_md = _run_report(
            "eval", run_id, "--source", "local", "--drive-root", str(fake_drive),
            "--sort-by", "mean_wave", "--top", "1",
        ).stdout
        assert "GPU 批量评估表" in eval_cmd_md
        assert "前 1/2 个" in eval_cmd_md

        # 3c. show subcommand embeds GPU evaluation table in summary.md and report.json
        show_res = _run_report(
            "show", run_id, "--source", "local", "--drive-root", str(fake_drive),
            "--reports-dir", str(reports_dir), "--json",
        )
        show_payload = json.loads(show_res.stdout)
        assert show_payload["eval_table"] is not None
        assert show_payload["eval_table"]["step"] == str(step)
        assert show_payload["eval_table"]["overall"]["characters"] == 2
        summary_md = Path(show_payload["summary_path"]).read_text(encoding="utf-8")
        assert "GPU 批量评估表" in summary_md
        assert "| demon |" in summary_md
        assert "| bull |" in summary_md


def test_checkpoint_validation_rejects_bad_hash_and_truncated_weights() -> None:
    run_id = "f12_bad_ckpt"
    step = 1024
    with tempfile.TemporaryDirectory(prefix="bt_f12_bad_") as td:
        root = Path(td)
        ckpt_path = _create_synthetic_ckpt(root / "ckpts", run_id=run_id, step=step, hidden=16, layers=2)
        meta_path = Path(str(ckpt_path) + ".meta.json")
        orig_meta = meta_path.read_text(encoding="utf-8")

        bad_meta = json.loads(orig_meta)
        bad_meta["layout_hash"] = "0" * 64
        meta_path.write_text(json.dumps(bad_meta), encoding="utf-8")
        res_hash = _run_py(
            GPU_EVAL_TOOL,
            "--puffer-dir", str(PUFFER_DIR),
            "--checkpoint", str(ckpt_path),
            "--backend", "cpu",
            "--characters", "demon",
            "--seeds", "1",
            check=False,
        )
        assert res_hash.returncode != 0
        assert "layout_hash" in res_hash.stderr

        meta_path.write_text(orig_meta, encoding="utf-8")
        ckpt_path.write_bytes(ckpt_path.read_bytes()[:-16])
        res_size = _run_py(
            GPU_EVAL_TOOL,
            "--puffer-dir", str(PUFFER_DIR),
            "--checkpoint", str(ckpt_path),
            "--backend", "cpu",
            "--characters", "demon",
            "--seeds", "1",
            check=False,
        )
        assert res_size.returncode != 0
        assert "size mismatch" in res_size.stderr


def test_gpu_eval_legacy_v8_compatible_and_v7_unknown_rejected() -> None:
    v8_legacy = "88b4a430b9a2a6b23a5562134653e12476ad301f760036b2ea86ac5b264ef77f"
    v7_legacy_a = "36e3ef764e26fb65e3daec660d6513ed9aba2d6e6bad2c76413e63a86f1616b7"
    v7_legacy_b = "a818a64207e6ae585b920b6ef74fd07fed9f80b02503313d66b5e6d553a62e61"
    unknown_legacy = "a" * 64

    with tempfile.TemporaryDirectory(prefix="bt_eval_leg_") as td:
        root = Path(td)
        ckpt_path = _create_synthetic_ckpt(root / "ckpts", run_id="eval_leg_v8", step=2048, hidden=16, layers=2)
        meta_path = Path(str(ckpt_path) + ".meta.json")
        orig_meta = json.loads(meta_path.read_text(encoding="utf-8"))

        # Legacy v8 hash must pass eval checkpoint validation and run end-to-end.
        meta_path.write_text(json.dumps(dict(orig_meta, layout_hash=v8_legacy)) + "\n", encoding="utf-8")
        out_dir = root / "eval_v8_leg"
        res_ok = _run_py(
            GPU_EVAL_TOOL,
            "--puffer-dir", str(PUFFER_DIR),
            "--checkpoint", str(ckpt_path),
            "--backend", "cpu",
            "--characters", "demon",
            "--seeds", "1",
            "--max-seconds", "15",
            "--cpu-run-root", str(root / "cpu_ref"),
            "--out-dir", str(out_dir),
            "--quiet",
        )
        assert res_ok.returncode == 0, res_ok.stderr
        report = json.loads((out_dir / "eval_table.json").read_text(encoding="utf-8"))
        assert report["checkpoint"]["layout_hash"] == brotato_train_meta.V8_STRUCTURAL_LAYOUT_HASH

        # v7 hashes (737 or spoofed 875) and unknown legacy hashes must be rejected.
        for bad_obs, bad_hash in (
            (737, v7_legacy_a),
            (737, v7_legacy_b),
            (875, v7_legacy_a),
            (875, v7_legacy_b),
            (875, unknown_legacy),
        ):
            meta_path.write_text(
                json.dumps(dict(orig_meta, obs_size=bad_obs, layout_hash=bad_hash)) + "\n",
                encoding="utf-8",
            )
            res_bad = _run_py(
                GPU_EVAL_TOOL,
                "--puffer-dir", str(PUFFER_DIR),
                "--checkpoint", str(ckpt_path),
                "--backend", "cpu",
                "--characters", "demon",
                "--seeds", "1",
                check=False,
            )
            assert res_bad.returncode != 0
            assert "layout_hash" in res_bad.stderr


def test_notebook_has_eval_after_train_and_drive_evals_sync() -> None:
    nb = json.loads(NOTEBOOK_PATH.read_text(encoding="utf-8"))
    code_cells = ["".join(c["source"]) for c in nb["cells"] if c["cell_type"] == "code"]
    for src in code_cells:
        ast.parse(src)
    joined = "\n".join(code_cells)
    assert "EVAL_AFTER_TRAIN" in joined
    assert "EVAL_CHARACTERS" in joined
    assert "EVAL_SEEDS" in joined
    assert "EVAL_ACTION_MODE" in joined
    assert "brotato_gpu_eval.py" in joined
    assert '"evals"' in joined
    assert "eval_table.json" in joined
    assert "eval_table.md" in joined


def _create_lock_ckpt(tmp_path, priorities):
    checkpoint = _create_synthetic_ckpt(tmp_path, "lock", 1, 16, 2)
    core = export_policy.read_core_schema()
    layout = export_policy.build_layout(core.obs_size, 16, 2, 56, False,
                                        encoder_cfg=core.constants["brotato_encoder"])
    export_policy.write_trainer_checkpoint(
        str(checkpoint), layout,
        lambda name, i: priorities.get(i // 16, 0.0) if name == "decoder.weight" else 0.0)
    return checkpoint


def test_shop_lock_toggle_cap(tmp_path):
    checkpoint = _create_lock_ckpt(tmp_path, {21: 2.0, 8: 1.0})
    gpu = os.environ.get("BROTATO_GPU_EVAL_BIN")
    backend = ["--backend", "gpu", "--bin-path", gpu, "--compare-cpu"] if gpu else ["--backend", "cpu"]
    results = {}
    for cap in (0, 2):
        output = tmp_path / str(cap)
        override = ["--shop-lock-toggle-cap", "0"] if cap == 0 else []
        _run_py(GPU_EVAL_TOOL, "--checkpoint", str(checkpoint), *backend, *override,
                "--config", "config/brotato_d6_endless_v2.ini", "--action-repeat", "2",
                "--characters", "bull", "--danger", "0", "--seeds", "1", "--max-seconds", "25",
                "--action-mode", "argmax", "--cpu-run-root", str(tmp_path), "--out-dir", str(output))
        report = json.loads((output / "eval_table.json").read_text())
        assert report["config"]["shop_lock_toggle_cap"] == cap
        if gpu:
            assert report["cpu_parity"]["exact_match"], report["cpu_parity"]
        row, = report["episodes"]["character_bull"]
        assert row["waves_reached"] == 2
        results[cap] = row
    # 首次进店后，62 个单帧锁定动作被 31 次双帧战斗决策替代。
    assert results[0]["steps"] - results[2]["steps"] == (64 - 2) // 2

    policy = tmp_path / "lock.json"
    export_policy.export(str(checkpoint), str(policy), None, 16, 2, 56, shop_lock_toggle_cap=2)
    output = tmp_path / "reference.json"
    _run_py(BRIDGE_DIR / "eval_game.py", "--sim-only", "--policy", str(policy),
            "--sim-forward", "python", "--character", "character_bull", "--danger", "0",
            "--max-seconds", "25", "--seeds", "1", "--action-mode", "argmax",
            "--run-root", str(tmp_path), "--json", str(output), "--quiet")
    reference, = json.loads(output.read_text())["sim"]
    assert reference["status"] == "ok"
    assert reference["ticks"] == results[2]["ticks"]
    assert reference["mask_report"]["harness_mask_differs_outside_combine"] == 0


def test_gpu_vs_cpu_exact_parity_when_gpu_bin_provided() -> None:
    gpu_bin_env = os.environ.get("BROTATO_GPU_EVAL_BIN", "").strip()
    if not gpu_bin_env:
        pytest.skip("disabled by BROTATO_TEST_NO_CUDA (set BROTATO_GPU_EVAL_BIN to run live GPU parity)")
    gpu_bin = Path(gpu_bin_env).resolve()
    assert gpu_bin.is_file(), f"BROTATO_GPU_EVAL_BIN not found: {gpu_bin}"

    with tempfile.TemporaryDirectory(prefix="bt_f12_gpu_parity_") as td:
        root = Path(td)
        ckpt_path = _create_synthetic_ckpt(root / "ckpts", run_id="f12_gpu_parity", step=4096, hidden=16, layers=2)
        cpu_run_root = root / "cpu_ref"
        meta_path = Path(str(ckpt_path) + ".meta.json")
        meta = json.loads(meta_path.read_text())
        meta["action_repeat"] = 2
        meta_path.write_text(json.dumps(meta))
        for mode in ("argmax", "sample"):
            out_dir = root / f"gpu_{mode}"
            res = _run_py(
                GPU_EVAL_TOOL,
                "--puffer-dir", str(PUFFER_DIR),
                "--checkpoint", str(ckpt_path),
                "--backend", "gpu",
                "--bin-path", str(gpu_bin),
                "--characters", "demon,bull",
                "--seeds", "2",
                "--seed-start", "1",
                "--action-mode", mode,
                "--danger", "6",
                "--endless",
                "--max-seconds", "45",
                "--batch-size", "3",
                "--sim-workers", "2",
                "--cpu-run-root", str(cpu_run_root),
                "--compare-cpu",
                "--out-dir", str(out_dir),
                "--quiet",
            )
            assert res.returncode == 0, res.stderr
            data = json.loads((out_dir / "eval_table.json").read_text(encoding="utf-8"))
            assert data["config"]["action_repeat"] == 2
            assert data["timing"]["total_frames"] > data["timing"]["total_steps"]
            assert data["cpu_parity"]["exact_match"] is True, data["cpu_parity"]
            assert data["cpu_parity"]["episodes_compared"] == 4
