#!/usr/bin/env python3
from __future__ import annotations

import ast
import json
from pathlib import Path
import random
import subprocess
import sys
import tempfile

import pytest

PUFFER_DIR = Path(__file__).resolve().parents[1]
TOOLS_DIR = PUFFER_DIR / "tools"
POLICY_DIR = PUFFER_DIR / "ocean" / "brotato" / "policy"
BRIDGE_DIR = PUFFER_DIR / "ocean" / "brotato" / "bridge"
POLICY_IO = TOOLS_DIR / "brotato_policy_io.py"
EVAL_TABLE = BRIDGE_DIR / "eval_policy_table.py"
NOTEBOOK_PATH = PUFFER_DIR / "colab" / "brotato_train.ipynb"

for _p in (str(TOOLS_DIR), str(POLICY_DIR), str(BRIDGE_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import brotato_train_meta  # noqa: E402
import eval_game  # noqa: E402
import eval_policy_table  # noqa: E402
import export_policy  # noqa: E402
import policy_reference  # noqa: E402


def _create_synthetic_trainer_ckpt(ckpt_dir: Path, run_id: str, step: int, hidden: int, layers: int) -> Path:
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
    rng = random.Random(20261221 + step)
    export_policy.write_trainer_checkpoint(
        str(ckpt_path),
        weight_layout,
        lambda _name, _idx: policy_reference.f32(rng.uniform(-0.25, 0.25)),
    )

    # Mirror src/pufferl.cu:3186-3219 sidecar metadata fields.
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
        "epoch": 1,
        "elapsed_sec": 12.5,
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


def test_end_to_end_export_fetch_verify_and_eval_table() -> None:
    run_id = "f7_pipeline_smoke"
    step = 1048576
    with tempfile.TemporaryDirectory(prefix="bt_f7_e2e_") as td:
        root = Path(td)
        fake_drive = root / "drive"
        ckpt_dir = fake_drive / "checkpoints" / "brotato" / run_id
        policies_root = fake_drive / "policies"
        local_policies = root / "local_policies"
        eval_root = root / "eval_root"

        _create_synthetic_trainer_ckpt(ckpt_dir, run_id=run_id, step=step, hidden=16, layers=2)
        sim_bin = eval_game.build_sim_driver(eval_root, quiet=True)

        exp_res = _run_py(
            POLICY_IO,
            "--puffer-dir", str(PUFFER_DIR),
            "export-dir",
            "--ckpt-dir", str(ckpt_dir),
            "--policies-root", str(policies_root),
            "--run-id", run_id,
            "--mode", "latest",
            "--bin-path", str(sim_bin),
            "--compress",
        )
        exp_data = json.loads(exp_res.stdout)
        assert exp_data["ok"] is True
        assert len(exp_data["exported"]) == 1
        exported = exp_data["exported"][0]
        assert exported["step"] == str(step)
        assert (policies_root / run_id / str(step) / "policy.json").is_file()
        assert (policies_root / run_id / str(step) / "policy.json.gz").is_file()
        assert (policies_root / run_id / str(step) / "policy.meta.json").is_file()
        assert (policies_root / run_id / "latest.json").is_file()

        # Re-running incremental export skips already exported steps.
        exp_again = json.loads(
            _run_py(
                POLICY_IO,
                "--puffer-dir", str(PUFFER_DIR),
                "export-dir",
                "--ckpt-dir", str(ckpt_dir),
                "--policies-root", str(policies_root),
                "--run-id", run_id,
                "--mode", "all",
                "--bin-path", str(sim_bin),
            ).stdout
        )
        assert exp_again["exported"] == []
        assert exp_again["skipped"] == [str(step)]

        listed_runs = json.loads(
            _run_py(
                POLICY_IO,
                "--puffer-dir", str(PUFFER_DIR),
                "list",
                "--source", "local",
                "--drive-root", str(fake_drive),
            ).stdout
        )
        assert listed_runs["exists"] is True
        assert run_id in listed_runs["entries"]

        # Local fetch pathway (same contract as rclone) downloads .gz, decompresses, and verifies layout_hash + binary.
        fetch_res = _run_py(
            POLICY_IO,
            "--puffer-dir", str(PUFFER_DIR),
            "fetch",
            "--source", "local",
            "--drive-root", str(fake_drive),
            "--run-id", run_id,
            "--step", "latest",
            "--dest-dir", str(local_policies),
            "--bin-path", str(sim_bin),
        )
        fetched = json.loads(fetch_res.stdout)
        assert fetched["ok"] is True
        assert fetched["binary_verified"] is True
        assert fetched["step"] == str(step)
        fetched_dir = Path(fetched["step_dir"])
        fetched_policy = Path(fetched["policy_path"])
        fetched_meta = Path(fetched["meta_path"])
        assert fetched_policy.is_file()
        assert fetched_meta.is_file()

        # Run real multi-process CPU sim evaluation across two characters in D6 endless from wave 1.
        report_json = root / "table.json"
        report_md = root / "table.md"
        eval_res = _run_py(
            EVAL_TABLE,
            "--policy", str(fetched_dir),
            "--characters", "demon,bull",
            "--seeds", "2",
            "--seed-start", "1",
            "--sim-workers", "2",
            "--danger", "6",
            "--endless",
            "--start-wave", "1",
            "--max-seconds", "45",
            "--run-root", str(eval_root),
            "--json", str(report_json),
            "--markdown", str(report_md),
        )
        assert eval_res.returncode == 0
        report = json.loads(report_json.read_text(encoding="utf-8"))
        assert report["policy"]["binary_verified"] is True
        assert report["config"]["danger"] == 6
        assert report["config"]["endless"] is True
        assert report["config"]["start_wave"] == 1
        assert report["config"]["real_parallel_cap"] == 6
        assert report["sim_overall"]["characters"] == 2
        assert report["sim_overall"]["episodes_usable"] == 4

        summary_by_name = {row["character_name"]: row for row in report["sim_summary"]}
        assert summary_by_name["demon"]["weapon_id"] == "weapon_ghost_scepter_1"
        assert summary_by_name["bull"]["weapon_id"] == ""
        for name in ("demon", "bull"):
            row = summary_by_name[name]
            assert row["episodes_usable"] == 2
            assert row["mean_wave"] is not None and row["mean_wave"] >= 1.0

        for cid, rows in report["sim_episodes"].items():
            assert len(rows) == 2, cid
            for ep in rows:
                assert ep["status"] == "ok"
                assert ep["danger"] == 6
                assert ep["endless"] is True

        md_text = report_md.read_text(encoding="utf-8")
        assert "平均到达波次" in md_text
        assert "| demon |" in md_text
        assert "| bull |" in md_text

        # Exercise R-line distribution_stats.Comparison directly on real sim episodes.
        demon_rows = report["sim_episodes"]["character_demon"]
        bull_rows = report["sim_episodes"]["character_bull"]
        paired_bull = [dict(r, seed=demon_rows[i]["seed"]) for i, r in enumerate(bull_rows)]
        cmp_out = eval_policy_table.compare_real_vs_sim_with_r_stats(
            "character_demon",
            demon_rows,
            paired_bull,
            permutations=200,
        )
        assert cmp_out["paired_episodes"] == 2
        metric_names = {m["name"] for m in cmp_out["metrics"]}
        assert {"到达波次", "存活时间（秒）", "结算材料", "击杀数"} <= metric_names
        assert any(r["name"] == "通过第20波" for r in cmp_out["rates"])
        assert len(cmp_out["power"]) >= 4

        # Tampering with layout_hash in policy.meta.json must fail verification.
        orig_meta = fetched_meta.read_text(encoding="utf-8")
        bad_meta = json.loads(orig_meta)
        bad_meta["layout_hash"] = "0" * 64
        fetched_meta.write_text(json.dumps(bad_meta), encoding="utf-8")
        bad_hash = _run_py(
            POLICY_IO,
            "--puffer-dir", str(PUFFER_DIR),
            "verify",
            "--policy", str(fetched_policy),
            "--bin-path", str(sim_bin),
            check=False,
        )
        assert bad_hash.returncode != 0
        assert "layout_hash" in bad_hash.stderr

        # Restore meta, tamper policy bytes -> sha256 check must fail.
        fetched_meta.write_text(orig_meta, encoding="utf-8")
        fetched_policy.write_text(fetched_policy.read_text(encoding="utf-8") + " ", encoding="utf-8")
        bad_sha = _run_py(
            POLICY_IO,
            "--puffer-dir", str(PUFFER_DIR),
            "verify",
            "--policy", str(fetched_policy),
            "--bin-path", str(sim_bin),
            check=False,
        )
        assert bad_sha.returncode != 0
        assert "sha256" in bad_sha.stderr

        # Old v7 checkpoint (obs_size=737, stale layout_hash) must fail loudly.
        v7_ckpt = ckpt_dir / "0000000000000737.bin"
        v7_ckpt.write_bytes(b"\x00" * (16 * 1000 * 4))
        v7_meta = {
            "env_name": "brotato",
            "run_id": "v7_legacy",
            "base_commit": "4662928",
            "layout_hash": "36e3ef764e26" + "0" * 52,
            "obs_size": 737,
            "actions": 56,
            "num_atns": 1,
            "hidden_size": 16,
            "num_layers": 2,
            "global_step": 737,
        }
        Path(str(v7_ckpt) + ".meta.json").write_text(json.dumps(v7_meta) + "\n", encoding="utf-8")
        v7_exp = _run_py(
            POLICY_IO,
            "--puffer-dir", str(PUFFER_DIR),
            "export",
            "--checkpoint", str(v7_ckpt),
            "--policies-root", str(policies_root),
            "--run-id", "v7_legacy",
            "--bin-path", str(sim_bin),
            check=False,
        )
        assert v7_exp.returncode != 0
        assert "layout_hash" in (v7_exp.stderr + v7_exp.stdout)
        assert "obs_size" in (v7_exp.stderr + v7_exp.stdout)


def test_real_eval_repeat_metadata_and_seed_validation(tmp_path) -> None:
    ckpt = _create_synthetic_trainer_ckpt(tmp_path, "repeat", 1, 16, 2)
    sidecar = Path(str(ckpt) + ".meta.json")
    meta = json.loads(sidecar.read_text())
    for repeat in (None, 3, 0, -1, 1.5, True):
        if repeat is not None:
            sidecar.write_text(json.dumps(dict(meta, action_repeat=repeat)))
        result = _run_py(POLICY_IO, "export", "--checkpoint", str(ckpt),
                         "--policies-root", str(tmp_path), "--no-compress", check=False)
        if repeat is None or repeat == 3:
            assert result.returncode == 0, result.stderr
            artifact = json.loads(Path(json.loads(result.stdout)["policy_path"]).read_text())
            assert artifact["layout"]["combat_frame_skip"] == (repeat or 1)
        else:
            assert result.returncode != 0 and "action_repeat" in result.stderr
    result = _run_py(TOOLS_DIR / "brotato_real_eval.py", "--checkpoint", str(ckpt),
                     "--characters", "demon", "--seed-list", "2,1,2", "--out-dir", str(tmp_path), check=False)
    assert result.returncode == 2 and "无重复" in result.stderr
    result = _run_py(TOOLS_DIR / "brotato_real_eval.py", "--checkpoint", str(ckpt),
                     "--characters", "demon", "--action-repeat", "0", "--out-dir", str(tmp_path), check=False)
    assert result.returncode == 2 and "action_repeat" in result.stderr


def test_shop_action_budget_sources(tmp_path):
    config = tmp_path / "train.ini"
    assert export_policy.resolve_shop_action_budget({}, config) == 64
    assert export_policy.resolve_shop_lock_toggle_cap({}, config) == 0
    config.write_text("[env]\nshop_action_budget = 7 ; per visit\nshop_lock_toggle_cap = 2 ; per offer\n")
    assert export_policy.resolve_shop_action_budget({}, config) == 7
    checkpoint = _create_synthetic_trainer_ckpt(tmp_path, "budget", 1, 16, 2)
    exported = _run_py(POLICY_IO, "export", "--checkpoint", str(checkpoint),
                       "--policies-root", str(tmp_path), "--config", str(config))
    bundle = json.loads(exported.stdout)
    assert json.loads(Path(bundle["policy_path"]).read_text())["layout"]["shop_action_budget"] == 7
    assert json.loads(Path(bundle["meta_path"]).read_text())["shop_action_budget"] == 7
    assert json.loads(Path(bundle["policy_path"]).read_text())["layout"]["shop_lock_toggle_cap"] == 2
    meta = json.loads(Path(bundle["meta_path"]).read_text())
    assert meta["shop_lock_toggle_cap"] == 2
    assert meta["layout_hash"] == json.loads(Path(str(checkpoint) + ".meta.json").read_text())["layout_hash"]
    for value, expected in ((0, 0), (1, 1), (-1, 0), (256, 3)):
        assert export_policy.resolve_shop_lock_toggle_cap({"shop_lock_toggle_cap": value}, config) == expected
    for value in (0, 2):
        assert export_policy.resolve_shop_action_budget({"shop_action_budget": value}, config) == value
    for value in (True, 1.5, -1, 2**31):
        with pytest.raises(ValueError):
            export_policy.resolve_shop_action_budget({"shop_action_budget": value}, config)


def test_legacy_v8_export_and_verify_compatible_while_v7_and_unknown_rejected() -> None:
    v8_legacy = "88b4a430b9a2a6b23a5562134653e12476ad301f760036b2ea86ac5b264ef77f"
    v7_legacy_a = "36e3ef764e26fb65e3daec660d6513ed9aba2d6e6bad2c76413e63a86f1616b7"
    v7_legacy_b = "a818a64207e6ae585b920b6ef74fd07fed9f80b02503313d66b5e6d553a62e61"
    unknown_legacy = "1" * 64

    with tempfile.TemporaryDirectory(prefix="bt_legacy_exp_") as td:
        root = Path(td)
        ckpt_dir = root / "ckpts"
        policies_root = root / "policies"
        ckpt_path = _create_synthetic_trainer_ckpt(ckpt_dir, run_id="v8_legacy_run", step=2048, hidden=16, layers=2)
        meta_path = Path(str(ckpt_path) + ".meta.json")
        meta = json.loads(meta_path.read_text(encoding="utf-8"))

        # Legacy v8 hash in checkpoint meta must export cleanly and stamp new structural hash.
        meta["layout_hash"] = v8_legacy
        meta_path.write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
        exp_ok = _run_py(
            POLICY_IO,
            "--puffer-dir", str(PUFFER_DIR),
            "export",
            "--checkpoint", str(ckpt_path),
            "--policies-root", str(policies_root),
            "--run-id", "v8_legacy_run",
            "--no-compress",
        )
        out = json.loads(exp_ok.stdout)
        assert out["ok"] is True
        assert out["layout_hash"] == brotato_train_meta.V8_STRUCTURAL_LAYOUT_HASH

        # Verify must also accept a policy.meta.json stamped with legacy v8 hash.
        pol_meta_path = Path(out["meta_path"])
        pol_meta = json.loads(pol_meta_path.read_text(encoding="utf-8"))
        pol_meta["layout_hash"] = v8_legacy
        pol_meta_path.write_text(json.dumps(pol_meta, indent=2) + "\n", encoding="utf-8")
        ver_ok = _run_py(
            POLICY_IO,
            "--puffer-dir", str(PUFFER_DIR),
            "verify",
            "--policy", out["policy_path"],
        )
        assert json.loads(ver_ok.stdout)["ok"] is True

        # v7 hashes (at obs=737 or spoofed obs=875) and unknown hashes must be rejected.
        for bad_obs, bad_hash in (
            (737, v7_legacy_a),
            (737, v7_legacy_b),
            (875, v7_legacy_a),
            (875, v7_legacy_b),
            (875, unknown_legacy),
        ):
            bad_meta = dict(meta, obs_size=bad_obs, layout_hash=bad_hash)
            meta_path.write_text(json.dumps(bad_meta, indent=2) + "\n", encoding="utf-8")
            bad_res = _run_py(
                POLICY_IO,
                "--puffer-dir", str(PUFFER_DIR),
                "export",
                "--checkpoint", str(ckpt_path),
                "--policies-root", str(policies_root),
                "--run-id", "v8_bad_run",
                "--no-compress",
                check=False,
            )
            assert bad_res.returncode != 0
            assert "layout_hash" in (bad_res.stderr + bad_res.stdout)


def test_real_eval_concurrency_and_memory_guards() -> None:
    assert eval_game.MAX_GAME_JOBS == 6
    assert eval_game.game_parallel(12) == 6
    assert eval_game.game_parallel(4) == 4
    with pytest.raises(ValueError):
        eval_game.game_parallel(0)
    if sys.platform.startswith("linux"):
        assert eval_game.available_kib(Path("/proc/meminfo")) > 0


def test_notebook_policy_export_step_present() -> None:
    nb = json.loads(NOTEBOOK_PATH.read_text(encoding="utf-8"))
    code_cells = ["".join(c["source"]) for c in nb["cells"] if c["cell_type"] == "code"]
    for src in code_cells:
        ast.parse(src)
    joined = "\n".join(code_cells)
    assert "brotato_policy_io.py" in joined
    assert "EXPORT_POLICY = True" in joined
    assert "EXPORT_COMPRESS = True" in joined
    assert '"policies"' in joined
    assert '"--bin-path"' in joined
