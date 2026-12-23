#!/usr/bin/env python3
from __future__ import annotations

import importlib.util
import json
import math
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

PUFFER_DIR = Path(__file__).resolve().parents[1]
REPORT_TOOL = PUFFER_DIR / "tools" / "brotato_run_report.py"
PNG_MAGIC = b"\x89PNG\r\n\x1a\n"


def _report_cmd(*args: str) -> list[str]:
    if importlib.util.find_spec("matplotlib") is not None:
        return [sys.executable, str(REPORT_TOOL), *args]
    uv_bin = shutil.which("uv") or str(Path.home() / ".local" / "bin" / "uv")
    if Path(uv_bin).is_file():
        return [uv_bin, "run", "--no-project", "--with", "matplotlib", "python", str(REPORT_TOOL), *args]
    return [sys.executable, str(REPORT_TOOL), *args]


def _run_report(*args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        _report_cmd(*args),
        cwd=str(PUFFER_DIR),
        capture_output=True,
        text=True,
        check=check,
    )


def _write_ckpt_pair(
    ckpt_dir: Path,
    run_id: str,
    step: int,
    epoch: int,
    elapsed_sec: float,
    base_commit: str,
    layout_hash: str,
    obs_size: int,
    actions: int,
    extra_meta: dict | None = None,
) -> None:
    ckpt_dir.mkdir(parents=True, exist_ok=True)
    bin_path = ckpt_dir / f"{step:016d}.bin"
    bin_path.write_bytes(b"\x00" * 32)
    meta = {
        "env_name": "brotato",
        "run_id": run_id,
        "base_commit": base_commit,
        "layout_hash": layout_hash,
        "obs_size": obs_size,
        "actions": actions,
        "num_atns": 1,
        "hidden_size": 256,
        "num_layers": 2,
        "global_step": step,
        "epoch": epoch,
        "elapsed_sec": elapsed_sec,
        "character": "demon",
        "starting_weapon": "weapon_ghost_scepter",
        "difficulty": 6,
        "endless": 1,
    }
    if extra_meta:
        meta.update(extra_meta)
    Path(str(bin_path) + ".meta.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")


def _build_fixture_drive(root: Path) -> None:
    logs_dir = root / "logs" / "brotato"
    logs_dir.mkdir(parents=True, exist_ok=True)

    # Run 1: full schema, 3.0B steps, resume marker at 1.5B, clear plateau from 1.5B to 3.0B.
    run_a = "run_full_resume"
    hash_a = "a" * 64
    commit_a = "1111111aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    csv_a_lines = [
        "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,lr,ent_coef,"
        "env/perf_wave1,env/perf_snapshot,env/perf_d0,env/perf_d6,env/perf_demon,env/perf_bull,"
        "vram_used_gb,vram_total_gb"
    ]
    n_rows_a = 60
    step_inc = 50_000_000
    for i in range(1, n_rows_a + 1):
        step = i * step_inc
        if i == 31:
            csv_a_lines.append(
                f"# resume,agent_steps={30 * step_inc},epoch=1500,"
                f"checkpoint={30 * step_inc:016d}.bin,layout_hash={hash_a}"
            )
        if step <= 1_500_000_000:
            # Steady rise from 1.0 to 4.0 over 0..1.5B.
            perf = 1.0 + 3.0 * (step / 1_500_000_000.0)
        else:
            # Flat plateau around 4.0 over 1.5B..3.0B.
            perf = 4.0 + 0.03 * math.sin(i * 0.7)
        ep_ret = 25.0 * perf - 10.0
        sps = 850_000.0 + 10_000.0 * math.cos(i * 0.3)
        lr = 0.001 * (1.0 - 0.8 * (i / n_rows_a))
        ent = 0.02 * (1.0 - 0.5 * (i / n_rows_a))
        csv_a_lines.append(
            f"{step},{i * 50},{i * 60.0:.2f},{sps:.2f},128,{perf:.4f},{perf * 20:.3f},{ep_ret:.4f},"
            f"{lr:.6f},{ent:.6f},{perf:.4f},{perf + 0.6:.4f},{perf + 1.2:.4f},{perf - 0.2:.4f},"
            f"{perf + 0.1:.4f},{perf - 0.3:.4f},19.120,22.034"
        )
    (logs_dir / f"{run_a}_chars.csv").write_text(
        "epoch,agent_steps,character,episodes,wave1_episodes,perf_wave1,episode_return,weight\n"
        "1,500000000,demon,0,0,,,0.5\n1,500000000,bull,2,1,9,2.25,0.5\n"
        "2,1000000000,demon,2,2,4,1.5,0.8\n2,1000000000,bull,1,0,,1.75,0.2\n",
        encoding="utf-8",
    )
    (logs_dir / f"{run_a}_metrics.csv").write_text("\n".join(csv_a_lines) + "\n", encoding="utf-8")
    (logs_dir / f"{run_a}.ini").write_text(
        "\n".join(
            [
                "# PufferLib log v1",
                "[base]",
                "env_name = brotato",
                f"run_id = {run_a}",
                f"git_commit = {commit_a}",
                f"layout_hash = {hash_a}",
                "[vec]",
                "total_agents = 8192",
                "[env]",
                "character = demon",
                "characters = demon,bull",
                "starting_weapon = weapon_ghost_scepter",
                "difficulty = 6",
                "difficulties = 0,6",
                "endless = 1",
                "rw_scale = 0.1",
                "rw_decay_steps = 1000000000",
                "snapshot_pool_size = 256",
                "snapshot_min_wave = 3",
                "snapshot_start_prob = 0.3",
                "curriculum = auto",
                "curriculum_start = 0",
                "curriculum_promote_wave = 8.0",
                "[policy]",
                "hidden_size = 256",
                "num_layers = 2",
                "[train]",
                "gpus = 1",
                "total_timesteps = 3000000000",
                "learning_rate = 0.001",
                "anneal_lr = 1",
                "min_lr_ratio = 0.0",
                "ent_coef = 0.02",
                "anneal_ent_coef = 1",
                "min_ent_coef_ratio = 0.1",
                "horizon = 128",
                "minibatch_size = 65536",
            ]
        )
        + "\n",
        encoding="utf-8",
    )
    _write_ckpt_pair(
        root / "checkpoints" / "brotato" / run_a,
        run_id=run_a,
        step=3_000_000_000,
        epoch=3000,
        elapsed_sec=3600.0,
        base_commit=commit_a,
        layout_hash=hash_a,
        obs_size=875,
        actions=56,
    )

    # Run 2: missing sps/lr/ent_coef/breakdown columns, contains env_n=0 warmup row and a NaN value,
    # 2.0B steps with lower perf than Run 1; lr/ent_coef reconstructed from ini, perf_demon from [metrics].
    run_b = "run_sparse_missing_cols"
    hash_b = "b" * 64
    commit_b = "2222222bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
    csv_b_lines = [
        "agent_steps,epoch,env_n,perf,episode_return",
        "10000000,10,0,0.0,0.0",
    ]
    n_rows_b = 40
    for i in range(1, n_rows_b + 1):
        step = i * step_inc
        perf = 1.0 + 1.5 * (step / 2_000_000_000.0)
        ep_ret_str = "nan" if i == 5 else f"{18.0 * perf - 8.0:.4f}"
        csv_b_lines.append(f"{step},{i * 64},96,{perf:.4f},{ep_ret_str}")
    (logs_dir / f"{run_b}_metrics.csv").write_text("\n".join(csv_b_lines) + "\n", encoding="utf-8")
    (logs_dir / f"{run_b}.ini").write_text(
        "\n".join(
            [
                "# PufferLib log v1",
                "[base]",
                "env_name = brotato",
                f"run_id = {run_b}",
                f"git_commit = {commit_b}",
                f"layout_hash = {hash_b}",
                "[vec]",
                "total_agents = 6144",
                "[env]",
                "character = demon",
                "difficulty = 6",
                "endless = 1",
                "rw_scale = 1.0",
                "snapshot_pool_size = 0",
                "curriculum = off",
                "[train]",
                "gpus = 1",
                "total_timesteps = 4000000000",
                "learning_rate = 0.001",
                "anneal_lr = 1",
                "min_lr_ratio = 0.0",
                "ent_coef = 0.02",
                "anneal_ent_coef = 0",
                "min_ent_coef_ratio = 0.1",
                "horizon = 128",
                "minibatch_size = 49152",
                "[metrics]",
                "agent_steps = 500000000,1000000000,1500000000,2000000000",
                "env/perf_demon = 1.35,1.75,2.10,2.50",
            ]
        )
        + "\n",
        encoding="utf-8",
    )
    _write_ckpt_pair(
        root / "checkpoints" / "brotato" / run_b,
        run_id=run_b,
        step=2_000_000_000,
        epoch=2560,
        elapsed_sec=3200.0,
        base_commit=commit_b,
        layout_hash=hash_b,
        obs_size=484,
        actions=52,
    )

    # Run 3: checkpoints only (no metrics.csv, no .ini), mirrors legacy layout run.
    run_c = "run_ckpt_only"
    hash_c = "c" * 64
    commit_c = "3333333ccccccccccccccccccccccccccccccccc"
    for step, ep, el in ((500_000_000, 600, 900.0), (1_000_000_000, 1200, 1800.0)):
        _write_ckpt_pair(
            root / "checkpoints" / "brotato" / run_c,
            run_id=run_c,
            step=step,
            epoch=ep,
            elapsed_sec=el,
            base_commit=commit_c,
            layout_hash=hash_c,
            obs_size=203,
            actions=52,
        )

    # Run 4: minimal CSV only (no .ini, no checkpoints, missing lr/ent_coef/sps/episode_return).
    run_d = "run_csv_only_minimal"
    (logs_dir / f"{run_d}_metrics.csv").write_text(
        "agent_steps,perf\n100000000,1.0\n200000000,1.2\n300000000,1.4\n",
        encoding="utf-8",
    )


def _assert_valid_png(path: Path) -> None:
    assert path.is_file(), f"missing PNG: {path}"
    data = path.read_bytes()
    assert len(data) > 4096, f"PNG suspiciously small ({len(data)} bytes): {path}"
    assert data.startswith(PNG_MAGIC), f"invalid PNG magic header: {path}"


def test_list_show_compare_local_end_to_end() -> None:
    with tempfile.TemporaryDirectory(prefix="bt_f11_report_") as td:
        root = Path(td)
        drive_root = root / "fake_drive"
        reports_dir = root / "reports"
        _build_fixture_drive(drive_root)

        # 1. list (JSON and Markdown)
        res_list_json = _run_report(
            "list", "--source", "local", "--drive-root", str(drive_root), "--format", "json"
        )
        rows = json.loads(res_list_json.stdout)
        by_id = {r["run_id"]: r for r in rows}
        assert set(by_id.keys()) == {
            "run_full_resume",
            "run_sparse_missing_cols",
            "run_ckpt_only",
            "run_csv_only_minimal",
        }
        assert by_id["run_full_resume"]["steps"] == 3_000_000_000
        assert by_id["run_full_resume"]["latest_checkpoint"] == "0000003000000000.bin"
        assert by_id["run_full_resume"]["character"] == "demon,bull"
        assert by_id["run_full_resume"]["difficulty"] == "0,6"
        assert by_id["run_full_resume"]["total_agents"] == 8192
        assert "0.1" in by_id["run_full_resume"]["rw_scale"]
        assert "sz=256" in by_id["run_full_resume"]["snapshot_pool"]
        assert "auto" in by_id["run_full_resume"]["curriculum"]

        assert by_id["run_ckpt_only"]["steps"] == 1_000_000_000
        assert by_id["run_ckpt_only"]["has_metrics"] is False
        assert by_id["run_ckpt_only"]["obs_size"] == 203

        assert by_id["run_csv_only_minimal"]["steps"] == 300_000_000
        assert by_id["run_csv_only_minimal"]["latest_checkpoint"] == "-"

        res_list_md = _run_report("list", "--source", "local", "--drive-root", str(drive_root))
        assert "run_full_resume" in res_list_md.stdout
        assert "run_sparse_missing_cols" in res_list_md.stdout
        assert "run_ckpt_only" in res_list_md.stdout

        # 2. show run_full_resume (resume marker, plateau, 500M sampling, all breakdown curves)
        res_show_a = _run_report(
            "show",
            "run_full_resume",
            "--source",
            "local",
            "--drive-root",
            str(drive_root),
            "--reports-dir",
            str(reports_dir),
            "--chars",
            "--json",
        )
        rep_a = json.loads(res_show_a.stdout)
        out_a = reports_dir / "run_full_resume"
        _assert_valid_png(out_a / "curves.png")
        _assert_valid_png(out_a / "characters_01.png")
        assert str(out_a / "characters_01.png") in rep_a["plots"]
        _assert_valid_png(out_a / "perf_breakdown.png")
        assert (out_a / "summary.md").is_file()
        assert len(rep_a["samples"]) == 6
        assert [int(s["step"]) for s in rep_a["samples"]] == [
            500_000_000,
            1_000_000_000,
            1_500_000_000,
            2_000_000_000,
            2_500_000_000,
            3_000_000_000,
        ]
        assert len(rep_a["resume_points"]) == 1
        assert rep_a["resume_points"][0]["agent_steps"] == 1_500_000_000
        assert rep_a["resume_points"][0]["checkpoint"] == "0000001500000000.bin"
        assert rep_a["plateau"]["detected"] is True
        seg = rep_a["plateau"]["segments"][0]
        assert seg["start_step"] <= 1_500_000_000
        assert seg["end_step"] == 3_000_000_000
        assert abs(seg["perf_p50_mean"] - 4.0) < 0.1
        for k in (
            "env/perf_wave1",
            "env/perf_snapshot",
            "env/perf_d0",
            "env/perf_d6",
            "env/perf_demon",
            "env/perf_bull",
        ):
            assert k in rep_a["stats"]["breakdown_keys"]

        md_a = (out_a / "summary.md").read_text(encoding="utf-8")
        assert "0000001500000000.bin" in md_a
        assert "env/perf_wave1" in md_a
        assert "env/perf_d6" in md_a
        assert "env/perf_bull" in md_a

        # 3. show run_sparse_missing_cols (missing columns, NaN tolerance, ini schedule reconstruction)
        res_show_b = _run_report(
            "show",
            "run_sparse_missing_cols",
            "--source",
            "local",
            "--drive-root",
            str(drive_root),
            "--reports-dir",
            str(reports_dir),
            "--json",
        )
        rep_b = json.loads(res_show_b.stdout)
        out_b = reports_dir / "run_sparse_missing_cols"
        _assert_valid_png(out_b / "curves.png")
        _assert_valid_png(out_b / "perf_breakdown.png")
        assert rep_b["stats"]["nan_or_inf_count"] == 1
        assert rep_b["stats"]["sps_mean"] is None
        assert rep_b["stats"]["lr_source"] == "ini_schedule"
        assert rep_b["stats"]["ent_coef_source"] == "ini_schedule"
        assert "env/perf_demon" in rep_b["stats"]["breakdown_keys"]
        # env_n=0 warmup row with perf=0.0 must be excluded from perf stats.
        assert rep_b["stats"]["perf_first"] >= 1.0

        # 4. show run_ckpt_only (missing metrics.csv graceful fallback)
        res_show_c = _run_report(
            "show",
            "run_ckpt_only",
            "--source",
            "local",
            "--drive-root",
            str(drive_root),
            "--reports-dir",
            str(reports_dir),
            "--json",
        )
        rep_c = json.loads(res_show_c.stdout)
        assert rep_c["has_metrics"] is False
        assert rep_c["stats"]["end_step"] == 1_000_000_000
        _assert_valid_png(reports_dir / "run_ckpt_only" / "curves.png")
        md_c = (reports_dir / "run_ckpt_only" / "summary.md").read_text(encoding="utf-8")
        assert "未找到 `metrics.csv`" in md_c

        # 5. show run_csv_only_minimal (no ini, no checkpoints, missing lr/ent_coef/sps/return)
        res_show_d = _run_report(
            "show",
            "run_csv_only_minimal",
            "--source",
            "local",
            "--drive-root",
            str(drive_root),
            "--reports-dir",
            str(reports_dir),
            "--json",
        )
        rep_d = json.loads(res_show_d.stdout)
        assert rep_d["stats"]["lr_source"] == "missing"
        assert rep_d["stats"]["ent_coef_source"] == "missing"
        assert rep_d["plateau"]["status"] == "insufficient_steps"
        _assert_valid_png(reports_dir / "run_csv_only_minimal" / "curves.png")

        # 6. compare run_full_resume run_sparse_missing_cols run_ckpt_only
        res_cmp = _run_report(
            "compare",
            "run_full_resume",
            "run_sparse_missing_cols",
            "run_ckpt_only",
            "--source",
            "local",
            "--drive-root",
            str(drive_root),
            "--reports-dir",
            str(reports_dir),
            "--json",
        )
        cmp_data = json.loads(res_cmp.stdout)
        _assert_valid_png(Path(cmp_data["plot_path"]))
        assert cmp_data["baseline"] == "run_full_resume"
        assert cmp_data["common_step_range"] == [50_000_000.0, 2_000_000_000.0]

        aligned_by_step = {int(r["step"]): r["runs"] for r in cmp_data["aligned"]}
        assert 500_000_000 in aligned_by_step
        assert 2_000_000_000 in aligned_by_step
        assert 3_000_000_000 in aligned_by_step
        # At 2.0B, run_full_resume is ~4.0 and run_sparse_missing_cols is ~2.5 -> negative delta ~ -1.5.
        d2b = aligned_by_step[2_000_000_000]["run_sparse_missing_cols"]["perf_delta"]
        assert d2b is not None and d2b < -1.0
        # At 3.0B (beyond run_sparse_missing_cols 2.0B), must not extrapolate.
        assert aligned_by_step[3_000_000_000]["run_sparse_missing_cols"]["perf"] is None
        assert aligned_by_step[3_000_000_000]["run_sparse_missing_cols"]["perf_delta"] is None
        assert aligned_by_step[2_000_000_000]["run_ckpt_only"]["perf"] is None

        cmp_md = Path(cmp_data["compare_md"]).read_text(encoding="utf-8")
        assert "run_ckpt_only" in cmp_md
        assert "缺 metrics.csv" in cmp_md
        assert "Δ(run_sparse_missing_cols - base)" in cmp_md


def test_f14_extended_and_legacy_csv_schema_compatibility() -> None:
    with tempfile.TemporaryDirectory(prefix="bt_f14_csv_") as td:
        root = Path(td)
        drive_root = root / "fake_drive"
        logs_dir = drive_root / "logs" / "brotato"
        logs_dir.mkdir(parents=True, exist_ok=True)
        reports_dir = root / "reports"

        new_run = "run_f14_new_schema"
        header_new = (
            "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,"
            "episode_length,endless_wave,loss_total,loss_policy,loss_value,"
            "loss_entropy,kl,clipfrac,vram_used_gb,vram_total_gb,gpu_percent,"
            "perf_wave1,perf_snapshot,episode_return_wave1,episode_return_snapshot,"
            "snapshot_starts,start_wave_mean,lr,ent_coef,"
            "shop_actions,shop_budget_hit_rate,"
            "rew_kill,rew_wave,rew_death,rew_buy,rew_upgrade,rew_shaping,"
            "sps_decisions,sps_frames,episode_length_decisions,episode_length_frames,"
            "rew_gold,rw_clamp_loss,rw_clamp_frac"
        )
        rows_new = [
            header_new,
            "100000000,100,120.0,600000.0,64,2.1,20,25.0,900,2.1,0.3,0.02,0.28,1.9,0.01,0.05,18.0,22.0,95.0,"
            "2.100000,,25.000000,,0,1.000000,0.001,0.02,14.500000,0.000000,"
            "12.000000,16.000000,-15.000000,0.000000,0.000000,-0.350000,600000,1190000,460,900,"
            "0.120000,0.000000,0.000000",
            "500000000,500,600.0,580000.0,80,3.2,45,44.0,1100,4.0,0.25,0.01,0.24,1.7,0.01,0.04,18.2,22.0,96.0,"
            "3.200000,7.500000,32.000000,68.000000,20,2.500000,0.0008,0.015,22.250000,0.125000,"
            "28.400000,24.000000,-15.000000,0.000000,0.000000,-0.500000,580000,1150000,565,1100,"
            "0.250000,0.005000,0.002000",
        ]
        (logs_dir / f"{new_run}_metrics.csv").write_text("\n".join(rows_new) + "\n", encoding="utf-8")
        (logs_dir / f"{new_run}.ini").write_text(
            "\n".join(
                [
                    "# PufferLib log v1",
                    "[env]",
                    "character = demon",
                    "difficulty = 6",
                    "endless = 1",
                    "action_repeat = 2",
                    "snapshot_pool_size = 256",
                    "snapshot_min_wave = 5",
                    "snapshot_max_wave = 12",
                    "snapshot_start_prob = 0.25",
                    "[train]",
                    "learning_rate = 0.001",
                    "ent_coef = 0.02",
                ]
            )
            + "\n",
            encoding="utf-8",
        )

        # Old 19-column CSV missing all F14 columns.
        old_run = "run_f14_legacy_19col"
        header_old = (
            "agent_steps,epoch,uptime,sps,env_n,perf,score,episode_return,"
            "episode_length,endless_wave,loss_total,loss_policy,loss_value,"
            "loss_entropy,kl,clipfrac,vram_used_gb,vram_total_gb,gpu_percent"
        )
        rows_old = [
            header_old,
            "100000000,100,120.0,600000.0,64,2.0,18,22.0,850,2.0,0.3,0.02,0.28,1.9,0.01,0.05,18.0,22.0,95.0",
            "500000000,500,600.0,590000.0,72,2.8,36,34.0,1000,2.8,0.25,0.01,0.24,1.7,0.01,0.04,18.1,22.0,96.0",
        ]
        (logs_dir / f"{old_run}_metrics.csv").write_text("\n".join(rows_old) + "\n", encoding="utf-8")
        (logs_dir / f"{old_run}.ini").write_text(
            "# PufferLib log v1\n[env]\ncharacter = demon\ndifficulty = 6\nendless = 1\nsnapshot_pool_size = 0\n"
            "[train]\nlearning_rate = 0.001\nent_coef = 0.02\n",
            encoding="utf-8",
        )

        res_new = _run_report(
            "show", new_run, "--source", "local", "--drive-root", str(drive_root),
            "--reports-dir", str(reports_dir), "--json",
        )
        rep_new = json.loads(res_new.stdout)
        assert rep_new["config"]["action_repeat"] == 2
        assert rep_new["stats"]["sps_mean"] == 590000
        assert rep_new["stats"]["sps_frames_mean"] == 1170000
        assert rep_new["stats"]["episode_length_decisions_last"] == 565
        assert rep_new["stats"]["episode_length_frames_last"] == 1100
        assert rep_new["stats"]["nan_or_inf_count"] == 0
        assert rep_new["stats"]["lr_source"] == "csv"
        assert rep_new["stats"]["ent_coef_source"] == "csv"
        assert abs(rep_new["stats"]["episode_return_wave1_last"] - 32.0) < 1e-6
        assert abs(rep_new["stats"]["episode_return_snapshot_last"] - 68.0) < 1e-6
        assert abs(rep_new["stats"]["start_wave_mean_last"] - 2.5) < 1e-6
        assert abs(rep_new["stats"]["snapshot_starts_last"] - 20.0) < 1e-6
        assert abs(rep_new["stats"]["shop_actions_last"] - 22.25) < 1e-6
        assert abs(rep_new["stats"]["shop_budget_hit_rate_last"] - 0.125) < 1e-6
        assert abs(rep_new["stats"]["reward_breakdown_last"]["rew_kill"] - 28.4) < 1e-6
        assert abs(rep_new["stats"]["reward_breakdown_last"]["rew_wave"] - 24.0) < 1e-6
        assert abs(rep_new["stats"]["reward_breakdown_last"]["rew_death"] - (-15.0)) < 1e-6
        assert abs(rep_new["stats"]["reward_breakdown_last"]["rew_buy"] - 0.0) < 1e-6
        assert abs(rep_new["stats"]["reward_breakdown_last"]["rew_upgrade"] - 0.0) < 1e-6
        assert abs(rep_new["stats"]["reward_breakdown_last"]["rew_shaping"] - (-0.5)) < 1e-6
        assert abs(rep_new["stats"]["reward_breakdown_last"]["rew_gold"] - 0.25) < 1e-6
        assert abs(rep_new["stats"]["rw_clamp_loss_last"] - 0.005) < 1e-6
        assert abs(rep_new["stats"]["rw_clamp_frac_last"] - 0.002) < 1e-6
        assert "w<=12" in rep_new["config"]["snapshot_pool"]
        for k in (
            "env/perf_wave1",
            "env/perf_snapshot",
            "env/episode_return_wave1",
            "env/episode_return_snapshot",
            "env/start_wave_mean",
            "env/snapshot_starts",
            "env/shop_actions",
            "env/shop_budget_hit_rate",
            "env/rw_clamp_loss",
            "env/rw_clamp_frac",
            "env/rew_kill",
            "env/rew_wave",
            "env/rew_death",
            "env/rew_buy",
            "env/rew_upgrade",
            "env/rew_shaping",
            "env/rew_gold",
        ):
            assert k in rep_new["stats"]["breakdown_keys"]
        _assert_valid_png(reports_dir / new_run / "curves.png")

        res_old = _run_report(
            "show", old_run, "--source", "local", "--drive-root", str(drive_root),
            "--reports-dir", str(reports_dir), "--json",
        )
        rep_old = json.loads(res_old.stdout)
        assert rep_old["stats"]["nan_or_inf_count"] == 0
        assert rep_old["stats"]["lr_source"] == "ini_schedule"
        assert rep_old["stats"]["ent_coef_source"] == "ini_schedule"
        assert rep_old["stats"]["episode_return_wave1_last"] is None
        assert rep_old["stats"]["episode_return_snapshot_last"] is None
        assert rep_old["stats"]["start_wave_mean_last"] is None
        assert rep_old["stats"]["snapshot_starts_last"] is None
        assert rep_old["stats"]["shop_actions_last"] is None
        assert rep_old["stats"]["shop_budget_hit_rate_last"] is None
        assert rep_old["stats"]["rw_clamp_loss_last"] is None
        assert rep_old["stats"]["rw_clamp_frac_last"] is None
        for rk in ("rew_kill", "rew_wave", "rew_death", "rew_buy", "rew_upgrade", "rew_shaping", "rew_gold"):
            assert rep_old["stats"]["reward_breakdown_last"][rk] is None
        _assert_valid_png(reports_dir / old_run / "curves.png")
