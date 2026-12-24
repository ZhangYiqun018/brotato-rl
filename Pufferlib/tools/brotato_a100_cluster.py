#!/usr/bin/env python3
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import csv
from datetime import datetime, timezone
import gzip
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tarfile
import tempfile
import time
from typing import Any, Sequence

PUFFER_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = PUFFER_ROOT / "tools"
POLICY_DIR = PUFFER_ROOT / "ocean" / "brotato" / "policy"

for _p in (str(TOOLS_DIR), str(POLICY_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import brotato_gpu_eval  # noqa: E402
import brotato_train_meta  # noqa: E402
import export_policy  # noqa: E402

DEFAULT_CLUSTER_CONFIG = "config/brotato_d6_endless_all74_allzones_v3.ini"
DEFAULT_SNAPSHOT_POOL_SIZE = 128
DEFAULT_SNAPSHOT_START_PROB = 0.25
DEFAULT_BUNDLE_MAX_BYTES = 64 * 1024 * 1024
ENV_STRUCT_EXTRA_BYTES = 160
CUDA_OVERHEAD_GIB = 0.85
_LAYOUT_LINE_RE = re.compile(
    r"env=(\S+)\s+obs_size=(\d+)\s+num_atns=(\d+)\s+act_n=(\d+)"
)
_NVCC_REL_RE = re.compile(r"release\s+([0-9]+\.[0-9]+)")

PRESET_ABLATIONS: dict[str, list[dict[str, Any]]] = {
    "v32_reward_sweep": [
        {
            "name": "baseline_v32",
            "overrides": {},
        },
        {
            "name": "wave_0p55",
            "overrides": {"env.rw_wave": "0.55"},
        },
        {
            "name": "death_n0p90",
            "overrides": {"env.rw_death": "-0.90"},
        },
        {
            "name": "ent_0p0010",
            "overrides": {"train.ent_coef": "0.0010"},
        },
        {
            "name": "lr_0p0018",
            "overrides": {"train.learning_rate": "0.0018"},
        },
        {
            "name": "snap_128_p0p25",
            "overrides": {
                "env.snapshot_pool_size": "128",
                "env.snapshot_start_prob": "0.25",
            },
        },
        {
            "name": "snap_128_p0p40",
            "overrides": {
                "env.snapshot_pool_size": "128",
                "env.snapshot_start_prob": "0.40",
            },
        },
        {
            "name": "auto_role_0p08",
            "overrides": {"env.rw_auto_role": "0.08"},
        },
    ],
    "v32_seed_stability": [
        {
            "name": f"seed_s{idx}",
            "seed": 73 + idx * 1009,
            "seed_offset": idx * 100000,
            "overrides": {},
        }
        for idx in range(8)
    ],
    "v32_lr_ent_sweep": [
        {"name": "lr15e4_ent3e4", "overrides": {"train.learning_rate": "0.0015", "train.ent_coef": "0.0003"}},
        {"name": "lr15e4_ent5e4", "overrides": {"train.learning_rate": "0.0015", "train.ent_coef": "0.0005"}},
        {"name": "lr20e4_ent5e4", "overrides": {"train.learning_rate": "0.0020", "train.ent_coef": "0.0005"}},
        {"name": "lr25e4_ent5e4_ment1", "overrides": {"train.learning_rate": "0.0025", "train.ent_coef": "0.0005", "train.menu_ent_mult": "1.0"}},
        {"name": "lr25e4_ent5e4_ment10", "overrides": {"train.learning_rate": "0.0025", "train.ent_coef": "0.0005", "train.menu_ent_mult": "10.0"}},
        {"name": "lr25e4_ent5e4_ment20", "overrides": {"train.learning_rate": "0.0025", "train.ent_coef": "0.0005", "train.menu_ent_mult": "20.0"}},
        {"name": "lr25e4_ent10e4", "overrides": {"train.learning_rate": "0.0025", "train.ent_coef": "0.0010"}},
        {"name": "lr30e4_ent5e4", "overrides": {"train.learning_rate": "0.0030", "train.ent_coef": "0.0005"}},
    ],
    "v32_snapshot_pool": [
        {"name": "snap_off", "overrides": {"env.snapshot_pool_size": "0", "env.snapshot_start_prob": "0.0"}},
        {"name": "snap_64_p0p20", "overrides": {"env.snapshot_pool_size": "64", "env.snapshot_start_prob": "0.20"}},
        {"name": "snap_128_p0p25", "overrides": {"env.snapshot_pool_size": "128", "env.snapshot_start_prob": "0.25"}},
        {"name": "snap_128_p0p35", "overrides": {"env.snapshot_pool_size": "128", "env.snapshot_start_prob": "0.35"}},
        {"name": "snap_256_p0p25", "overrides": {"env.snapshot_pool_size": "256", "env.snapshot_start_prob": "0.25"}},
        {"name": "snap_256_p0p40", "overrides": {"env.snapshot_pool_size": "256", "env.snapshot_start_prob": "0.40"}},
        {"name": "snap_128_min3", "overrides": {"env.snapshot_pool_size": "128", "env.snapshot_start_prob": "0.25", "env.snapshot_min_wave": "3"}},
        {"name": "snap_128_min8", "overrides": {"env.snapshot_pool_size": "128", "env.snapshot_start_prob": "0.25", "env.snapshot_min_wave": "8"}},
    ],
    "v32_arch_horizon_8gpu": [
        {
            "name": "arch_h256_l2_T128",
            "overrides": {
                "policy.hidden_size": "256",
                "policy.num_layers": "2",
                "train.horizon": "128",
            },
        },
        {
            "name": "arch_h512_l2_T128",
            "overrides": {
                "policy.hidden_size": "512",
                "policy.num_layers": "2",
                "train.horizon": "128",
            },
        },
        {
            "name": "arch_h512_l3_T128",
            "overrides": {
                "policy.hidden_size": "512",
                "policy.num_layers": "3",
                "train.horizon": "128",
            },
        },
        {
            "name": "arch_h768_l2_T128",
            "overrides": {
                "policy.hidden_size": "768",
                "policy.num_layers": "2",
                "train.horizon": "128",
            },
        },
        {
            "name": "arch_h256_l2_T256",
            "overrides": {
                "policy.hidden_size": "256",
                "policy.num_layers": "2",
                "train.horizon": "256",
            },
        },
        {
            "name": "arch_h512_l2_T256",
            "overrides": {
                "policy.hidden_size": "512",
                "policy.num_layers": "2",
                "train.horizon": "256",
            },
        },
        {
            "name": "arch_h512_l2_snap40",
            "overrides": {
                "policy.hidden_size": "512",
                "policy.num_layers": "2",
                "train.horizon": "128",
                "env.snapshot_start_prob": "0.40",
            },
        },
        {
            "name": "arch_h512_l2_temp35_ent8e4",
            "overrides": {
                "policy.hidden_size": "512",
                "policy.num_layers": "2",
                "train.horizon": "128",
                "env.roster_temperature": "3.5",
                "train.ent_coef": "0.0008",
            },
        },
    ],
}


def _utc_stamp() -> str:
    return datetime.now(timezone.utc).strftime("%Y%m%d_%H%M%S")


def _quantile(sorted_vals: list[float], q: float) -> float | None:
    n = len(sorted_vals)
    if n == 0:
        return None
    if n == 1:
        return float(sorted_vals[0])
    pos = q * (n - 1)
    lo = int(math.floor(pos))
    hi = min(n - 1, lo + 1)
    frac = pos - lo
    return float(sorted_vals[lo] + frac * (sorted_vals[hi] - sorted_vals[lo]))


def _parse_int_csv(raw: str) -> list[int]:
    vals: list[int] = []
    for tok in raw.split(","):
        s = tok.strip()
        if not s:
            continue
        vals.append(int(s))
    return vals


def _parse_str_csv(raw: str) -> list[str]:
    return [tok.strip() for tok in raw.split(",") if tok.strip()]


def _safe_float(raw: Any) -> float | None:
    if raw is None:
        return None
    s = str(raw).strip()
    if not s:
        return None
    try:
        val = float(s)
    except ValueError:
        return None
    return val if math.isfinite(val) else None


def _parse_int_override(raw: Any, name: str) -> int:
    s = str(raw).strip().replace("_", "")
    try:
        return int(round(float(s)))
    except ValueError as exc:
        raise ValueError(f"invalid integer override for {name}: {raw!r}") from exc


def _parse_bool_override(raw: Any, default: bool) -> bool:
    if raw is None:
        return bool(default)
    if isinstance(raw, bool):
        return raw
    s = str(raw).strip().lower()
    if s in ("1", "true", "yes", "on"):
        return True
    if s in ("0", "false", "no", "off"):
        return False
    val = _safe_float(s)
    if val is not None:
        return val != 0.0
    raise ValueError(f"invalid boolean override: {raw!r}")


def read_checkpoint_agent_steps(checkpoint: Path) -> int | None:
    meta_path = Path(str(checkpoint) + ".meta.json")
    if not meta_path.is_file():
        return None
    try:
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    if meta.get("agent_steps") is not None:
        return int(meta["agent_steps"])
    if meta.get("global_step") is not None:
        ws = max(1, int(meta.get("world_size") or 1))
        return int(meta["global_step"]) * ws
    return None


def resolve_trial_concurrency_inputs(
    puffer_dir: Path,
    config_path: str,
    overrides: dict[str, Any],
    default_snapshot_pool_size: int,
    default_horizon_override: int | None,
    default_total_agents_override: int | None,
    default_minibatch_size_override: int | None,
) -> dict[str, Any]:
    cfg = brotato_train_meta.resolve_effective_config(puffer_dir, config_path)
    hidden_size = (
        _parse_int_override(overrides["policy.hidden_size"], "policy.hidden_size")
        if overrides.get("policy.hidden_size") is not None
        else int(cfg["hidden_size"])
    )
    num_layers = (
        _parse_int_override(overrides["policy.num_layers"], "policy.num_layers")
        if overrides.get("policy.num_layers") is not None
        else int(cfg["num_layers"])
    )
    if overrides.get("train.horizon") is not None:
        horizon = _parse_int_override(overrides["train.horizon"], "train.horizon")
    elif default_horizon_override is not None:
        horizon = int(default_horizon_override)
    else:
        horizon = int(cfg["horizon"])

    if overrides.get("env.snapshot_pool_size") is not None:
        snapshot_pool_size = _parse_int_override(
            overrides["env.snapshot_pool_size"], "env.snapshot_pool_size"
        )
    else:
        snapshot_pool_size = int(default_snapshot_pool_size)

    bf16 = _parse_bool_override(overrides.get("train.use_bf16"), True)
    if overrides.get("base.async") is not None:
        async_enabled = _parse_bool_override(overrides["base.async"], bool(cfg["async_enabled"]))
    elif overrides.get("vec.async") is not None:
        async_enabled = _parse_bool_override(overrides["vec.async"], bool(cfg["async_enabled"]))
    else:
        async_enabled = bool(cfg["async_enabled"])

    if overrides.get("vec.total_agents") is not None:
        total_agents_override: int | None = _parse_int_override(
            overrides["vec.total_agents"], "vec.total_agents"
        )
    else:
        total_agents_override = default_total_agents_override

    if overrides.get("train.minibatch_size") is not None:
        minibatch_size_override: int | None = _parse_int_override(
            overrides["train.minibatch_size"], "train.minibatch_size"
        )
    else:
        minibatch_size_override = default_minibatch_size_override

    return {
        "hidden_size": hidden_size,
        "num_layers": num_layers,
        "horizon": horizon,
        "snapshot_pool_size": snapshot_pool_size,
        "bf16": bf16,
        "async_enabled": async_enabled,
        "total_agents_override": total_agents_override,
        "minibatch_size_override": minibatch_size_override,
    }


def estimate_cluster_vram_gib(
    total_agents: int,
    obs_size: int,
    actions: int,
    horizon: int,
    state_bytes: int,
    snapshot_pool_size: int,
    async_enabled: bool,
    bf16: bool,
    hidden_size: int,
    num_layers: int,
    minibatch_size: int | None = None,
) -> dict[str, float]:
    gib = float(1024 ** 3)
    env_bytes = int(total_agents) * (int(state_bytes) + ENV_STRUCT_EXTRA_BYTES)
    snap_bytes = max(0, int(snapshot_pool_size)) * (int(state_bytes) + 2)
    prec_bytes = 2 if bf16 else 4
    # Matches register_rollout_buffers: obs + 4 scalars in prec_t, uint8 action_mask, fp32 action.
    per_step_bytes = (int(obs_size) + 4) * prec_bytes + int(actions) + 4
    rollout_slots = 3 if async_enabled else 2
    rollout_bytes = rollout_slots * int(horizon) * int(total_agents) * per_step_bytes
    env_io_bytes = int(total_agents) * (int(obs_size) * 4 + int(actions) + 16)
    state_slots = (2 if async_enabled else 1) + 2
    init_state_bytes = (
        state_slots
        * int(num_layers)
        * int(total_agents)
        * int(hidden_size)
        * prec_bytes
    )

    eff_mb = (
        int(minibatch_size)
        if minibatch_size is not None
        else pick_minibatch_size(int(total_agents), int(horizon), 16)
    )
    rollout_act_bytes = (
        int(total_agents) * (3 * int(num_layers) + 3) * int(hidden_size) * prec_bytes
    )
    train_act_bytes = (
        eff_mb * (10 * int(num_layers) + 3) * int(hidden_size) * prec_bytes
    )
    n_params = (
        (int(obs_size) + 288) * int(hidden_size)
        + int(num_layers) * 3 * int(hidden_size) * int(hidden_size)
        + (int(actions) + 1) * int(hidden_size)
    )
    param_opt_bytes = n_params * (prec_bytes * (3 if async_enabled else 2) + 8)

    env_gib = env_bytes / gib
    snap_gib = snap_bytes / gib
    rollout_gib = (rollout_bytes + env_io_bytes + init_state_bytes) / gib
    model_gib = (rollout_act_bytes + train_act_bytes + param_opt_bytes) / gib
    total_gib = env_gib + snap_gib + rollout_gib + model_gib + CUDA_OVERHEAD_GIB
    return {
        "env_gib": round(env_gib, 3),
        "snapshot_pool_gib": round(snap_gib, 3),
        "rollout_gib": round(rollout_gib, 3),
        "model_gib": round(model_gib, 3),
        "overhead_gib": round(CUDA_OVERHEAD_GIB, 3),
        "estimated_total_gib": round(total_gib, 3),
    }


def validate_divisibility(
    total_agents: int,
    horizon: int,
    minibatch_size: int,
    bf16: bool,
) -> tuple[int, int]:
    vec_width = 8 if bf16 else 4
    if total_agents <= 0:
        raise ValueError(f"total_agents must be positive, got {total_agents}")
    if horizon <= 0:
        raise ValueError(f"horizon must be positive, got {horizon}")
    if horizon % vec_width != 0:
        raise ValueError(f"horizon ({horizon}) must be divisible by ADV_VEC_WIDTH ({vec_width})")
    if minibatch_size <= 0 or minibatch_size % horizon != 0:
        raise ValueError(
            f"minibatch_size ({minibatch_size}) must be a positive multiple of horizon ({horizon})"
        )
    batch_steps = total_agents * horizon
    if minibatch_size > batch_steps or batch_steps % minibatch_size != 0:
        raise ValueError(
            f"total_agents * horizon ({batch_steps}) must be divisible by minibatch_size ({minibatch_size})"
        )
    mb_segments = minibatch_size // horizon
    if total_agents % mb_segments != 0:
        raise ValueError(
            f"total_agents ({total_agents}) must be divisible by minibatch_size // horizon ({mb_segments})"
        )
    return mb_segments, total_agents // mb_segments


def pick_minibatch_size(total_agents: int, horizon: int, target_minibatches: int) -> int:
    for div in range(min(target_minibatches, total_agents), 0, -1):
        if total_agents % div == 0:
            return (total_agents // div) * horizon
    return total_agents * horizon


def recommend_cluster_concurrency(
    gpu_count: int,
    gpu_mem_mib: int,
    obs_size: int,
    actions: int,
    state_bytes: int,
    horizon: int,
    snapshot_pool_size: int,
    async_enabled: bool,
    bf16: bool,
    hidden_size: int,
    num_layers: int,
    throughput_profile: str,
    total_agents_override: int | None,
    minibatch_size_override: int | None,
    strict_vram: bool,
) -> dict[str, Any]:
    if gpu_count <= 0:
        raise ValueError(f"gpu_count must be positive, got {gpu_count}")
    if throughput_profile not in ("balanced", "max"):
        raise ValueError(f"throughput_profile must be balanced|max, got {throughput_profile}")

    gpu_mem_gib = float(gpu_mem_mib) / 1024.0

    def _fits_vram(agents: int) -> tuple[bool, dict[str, float]]:
        cand_mb = (
            int(minibatch_size_override)
            if minibatch_size_override is not None
            else pick_minibatch_size(agents, horizon, 16)
        )
        est = estimate_cluster_vram_gib(
            total_agents=agents,
            obs_size=obs_size,
            actions=actions,
            horizon=horizon,
            state_bytes=state_bytes,
            snapshot_pool_size=snapshot_pool_size,
            async_enabled=async_enabled,
            bf16=bf16,
            hidden_size=hidden_size,
            num_layers=num_layers,
            minibatch_size=cand_mb,
        )
        return est["estimated_total_gib"] <= gpu_mem_gib * 0.98, est

    if gpu_mem_mib >= 70000:
        balanced_candidates = (16384, 12288, 8192, 6144, 4096, 2048, 1024)
        max_candidates = (32768, 24576, 16384, 12288, 8192, 6144, 4096, 2048, 1024)
    elif gpu_mem_mib >= 38000:
        balanced_candidates = (16384, 12288, 8192, 6144, 4096, 2048, 1024)
        max_candidates = (16384, 12288, 8192, 6144, 4096, 2048, 1024)
    elif gpu_mem_mib >= 22000:
        balanced_candidates = (8192, 6144, 4096, 2048, 1024, 512)
        max_candidates = (8192, 6144, 4096, 2048, 1024, 512)
    elif gpu_mem_mib >= 15000:
        balanced_candidates = (6144, 4096, 2048, 1024, 512)
        max_candidates = (6144, 4096, 2048, 1024, 512)
    else:
        balanced_candidates = (4096, 2048, 1024, 512, 256, 128, 64)
        max_candidates = (4096, 2048, 1024, 512, 256, 128, 64)

    def _pick_first_fit(cands: tuple[int, ...]) -> int:
        for cand in cands:
            ok, _ = _fits_vram(cand)
            if ok:
                return cand
        return cands[-1]

    rec_balanced = _pick_first_fit(balanced_candidates)
    rec_max = _pick_first_fit(max_candidates)
    eff_agents = (
        int(total_agents_override)
        if total_agents_override is not None
        else (rec_max if throughput_profile == "max" else rec_balanced)
    )
    eff_mb = (
        int(minibatch_size_override)
        if minibatch_size_override is not None
        else pick_minibatch_size(eff_agents, horizon, 16)
    )

    mb_segments, num_minibatches = validate_divisibility(eff_agents, horizon, eff_mb, bf16)
    vram = estimate_cluster_vram_gib(
        total_agents=eff_agents,
        obs_size=obs_size,
        actions=actions,
        horizon=horizon,
        state_bytes=state_bytes,
        snapshot_pool_size=snapshot_pool_size,
        async_enabled=async_enabled,
        bf16=bf16,
        hidden_size=hidden_size,
        num_layers=num_layers,
        minibatch_size=eff_mb,
    )
    fits = vram["estimated_total_gib"] <= gpu_mem_gib
    if strict_vram and not fits:
        raise ValueError(
            f"estimated per-GPU VRAM ({vram['estimated_total_gib']:.2f} GiB) exceeds "
            f"GPU memory ({gpu_mem_gib:.2f} GiB) for total_agents={eff_agents}, "
            f"horizon={horizon}, snapshot_pool_size={snapshot_pool_size}"
        )

    return {
        "gpu_count": int(gpu_count),
        "gpu_mem_mib": int(gpu_mem_mib),
        "gpu_mem_gib": round(gpu_mem_gib, 3),
        "throughput_profile": throughput_profile,
        "hidden_size": int(hidden_size),
        "num_layers": int(num_layers),
        "bf16": bool(bf16),
        "async_enabled": bool(async_enabled),
        "recommended_balanced_total_agents": rec_balanced,
        "recommended_max_total_agents": rec_max,
        "total_agents_per_gpu": eff_agents,
        "cluster_total_agents": eff_agents * int(gpu_count),
        "horizon": int(horizon),
        "minibatch_size_per_gpu": eff_mb,
        "minibatch_segments": mb_segments,
        "num_minibatches": num_minibatches,
        "epoch_steps_per_gpu": eff_agents * int(horizon),
        "cluster_epoch_steps": eff_agents * int(horizon) * int(gpu_count),
        "snapshot_pool_size": int(snapshot_pool_size),
        "vram_estimate": vram,
        "vram_headroom_gib": round(gpu_mem_gib - vram["estimated_total_gib"], 3),
        "vram_fits": fits,
    }


def _cc_to_sm_arch(compute_cap: str) -> str:
    cleaned = compute_cap.strip()
    if "." not in cleaned:
        return "native"
    major, minor = cleaned.split(".", 1)
    if major.isdigit() and minor.isdigit():
        return f"sm_{int(major)}{int(minor)}"
    return "native"


def detect_nccl() -> dict[str, Any]:
    header_paths = ("/usr/include/nccl.h", "/usr/local/cuda/include/nccl.h")
    lib_dirs = ("/usr/lib/x86_64-linux-gnu", "/usr/local/cuda/lib64", "/usr/lib64")
    found_header = next((p for p in header_paths if Path(p).is_file()), "")
    found_lib = ""
    for d in lib_dirs:
        for name in ("libnccl.so", "libnccl.so.2"):
            cand = Path(d) / name
            if cand.is_file():
                found_lib = str(cand)
                break
        if found_lib:
            break

    if not found_lib:
        ld = subprocess.run(["ldconfig", "-p"], capture_output=True, text=True, check=False)
        if ld.returncode == 0:
            for line in ld.stdout.splitlines():
                if "libnccl.so" in line and "=>" in line:
                    found_lib = line.split("=>", 1)[1].strip()
                    break

    if not found_header or not found_lib:
        py_probe = subprocess.run(
            [
                sys.executable,
                "-c",
                "import nvidia.nccl, os; p=nvidia.nccl.__path__[0]; print(p)",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if py_probe.returncode == 0 and py_probe.stdout.strip():
            pkg = Path(py_probe.stdout.strip())
            if not found_header and (pkg / "include" / "nccl.h").is_file():
                found_header = str(pkg / "include" / "nccl.h")
            if not found_lib:
                for name in ("libnccl.so", "libnccl.so.2"):
                    if (pkg / "lib" / name).is_file():
                        found_lib = str(pkg / "lib" / name)
                        break

    return {
        "available": bool(found_header and found_lib),
        "header": found_header or None,
        "library": found_lib or None,
    }


def detect_nvcc() -> dict[str, Any]:
    nvcc_bin = shutil.which("nvcc")
    if not nvcc_bin:
        cuda_home = os.environ.get("CUDA_HOME") or os.environ.get("CUDA_PATH") or "/usr/local/cuda"
        cand = Path(cuda_home) / "bin" / "nvcc"
        if cand.is_file():
            nvcc_bin = str(cand)
    if not nvcc_bin:
        return {"available": False, "path": None, "release": None}
    res = subprocess.run([nvcc_bin, "--version"], capture_output=True, text=True, check=False)
    text = (res.stdout or "") + "\n" + (res.stderr or "")
    m = _NVCC_REL_RE.search(text)
    return {
        "available": res.returncode == 0,
        "path": nvcc_bin,
        "release": m.group(1) if m else None,
    }


def detect_gpus() -> list[dict[str, Any]]:
    smi = shutil.which("nvidia-smi")
    if not smi:
        return []
    res = subprocess.run(
        [
            smi,
            "--query-gpu=index,name,memory.total,compute_cap",
            "--format=csv,noheader,nounits",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    if res.returncode != 0:
        return []
    gpus: list[dict[str, Any]] = []
    for raw in res.stdout.splitlines():
        line = raw.strip()
        if not line:
            continue
        parts = [p.strip() for p in line.split(",")]
        if len(parts) < 4:
            continue
        gpus.append(
            {
                "index": int(parts[0]),
                "name": parts[1],
                "memory_mib": int(float(parts[2])),
                "compute_cap": parts[3],
                "sm_arch": _cc_to_sm_arch(parts[3]),
            }
        )
    return gpus


def _arch_slug(arch: str) -> str:
    slug = re.sub(r"[^A-Za-z0-9_]+", "_", arch.strip()).strip("_")
    return slug or "native"


def build_cache_filename(
    build_inputs_hash: str,
    arch: str,
    nvcc_release: str,
    full_opt: bool,
    ptxas_fast_compile: str,
) -> str:
    ver = re.sub(r"[^A-Za-z0-9._-]+", "_", (nvcc_release or "unknown").strip()) or "unknown"
    fast = "" if full_opt or not ptxas_fast_compile or ptxas_fast_compile == "0" else f"_fast{ptxas_fast_compile}"
    return f"puffer_brotato_{build_inputs_hash[:16]}_{_arch_slug(arch)}_cuda{ver}{fast}"


def probe_cluster(
    puffer_dir: Path,
    config_path: str,
    snapshot_pool_size: int,
    throughput_profile: str,
    total_agents_override: int | None,
    minibatch_size_override: int | None,
    horizon_override: int | None,
    simulated_gpu_count: int | None,
    simulated_gpu_mem_mib: int | None,
    simulated_sm_arch: str | None,
    bin_path: Path | None = None,
) -> dict[str, Any]:
    layout = brotato_train_meta.read_layout(puffer_dir, bin_path=bin_path)
    state_bytes = brotato_train_meta.read_state_bytes(puffer_dir)
    cfg = brotato_train_meta.resolve_effective_config(puffer_dir, config_path)
    horizon = int(horizon_override) if horizon_override is not None else int(cfg["horizon"])

    gpus = detect_gpus()
    if simulated_gpu_count is not None or simulated_gpu_mem_mib is not None:
        sim_n = int(simulated_gpu_count if simulated_gpu_count is not None else (len(gpus) or 8))
        sim_mem = int(simulated_gpu_mem_mib if simulated_gpu_mem_mib is not None else 40960)
        sim_arch = simulated_sm_arch or "sm_80"
        gpus = [
            {
                "index": i,
                "name": f"Simulated-{sim_arch}-{sim_mem // 1024}GB",
                "memory_mib": sim_mem,
                "compute_cap": f"{sim_arch[3]}.{sim_arch[4:]}" if sim_arch.startswith("sm_") and len(sim_arch) >= 5 else "8.0",
                "sm_arch": sim_arch,
            }
            for i in range(sim_n)
        ]

    nvcc_info = detect_nvcc()
    nccl_info = detect_nccl()

    plan: dict[str, Any] | None = None
    if gpus:
        min_mem_mib = min(int(g["memory_mib"]) for g in gpus)
        plan = recommend_cluster_concurrency(
            gpu_count=len(gpus),
            gpu_mem_mib=min_mem_mib,
            obs_size=int(layout["obs_size"]),
            actions=int(layout["actions"]),
            state_bytes=state_bytes,
            horizon=horizon,
            snapshot_pool_size=snapshot_pool_size,
            async_enabled=bool(cfg["async_enabled"]),
            bf16=True,
            hidden_size=int(cfg["hidden_size"]),
            num_layers=int(cfg["num_layers"]),
            throughput_profile=throughput_profile,
            total_agents_override=total_agents_override,
            minibatch_size_override=minibatch_size_override,
            strict_vram=True,
        )

    return {
        "puffer_dir": str(puffer_dir),
        "config_path": config_path,
        "layout": {
            "obs_size": int(layout["obs_size"]),
            "actions": int(layout["actions"]),
            "num_atns": int(layout["num_atns"]),
            "characters_count": int(layout["characters_count"]),
            "layout_hash": str(layout["layout_hash"]),
            "base_commit": str(layout["base_commit"]),
            "build_inputs_hash": str(layout["build_inputs_hash"]),
            "state_bytes": int(state_bytes),
            **(
                {"binary_build_info": layout["binary_build_info"]}
                if "binary_build_info" in layout
                else {}
            ),
        },
        "gpus": gpus,
        "gpu_count": len(gpus),
        "sm_arch": gpus[0]["sm_arch"] if gpus else (simulated_sm_arch or "native"),
        "nvcc": nvcc_info,
        "nccl": nccl_info,
        "plan": plan,
    }


def build_puffer_binary(
    puffer_dir: Path,
    out_name: str,
    sm_arch: str,
    full_opt: bool,
    ptxas_fast_compile: str,
    dry_run: bool,
    cache_dir: Path | None = None,
) -> dict[str, Any]:
    layout = brotato_train_meta.read_layout(puffer_dir)
    arch = sm_arch
    if not arch or arch == "auto":
        gpus = detect_gpus()
        arch = gpus[0]["sm_arch"] if gpus else "native"

    nvcc_info = detect_nvcc()
    nvcc_rel = str(nvcc_info.get("release") or "unknown")
    build_inputs_hash = str(layout["build_inputs_hash"])
    cache_name = build_cache_filename(
        build_inputs_hash=build_inputs_hash,
        arch=arch,
        nvcc_release=nvcc_rel,
        full_opt=full_opt,
        ptxas_fast_compile=ptxas_fast_compile,
    )
    cache_path = (Path(cache_dir).resolve() / cache_name) if cache_dir else None

    env = dict(os.environ)
    if full_opt:
        env.pop("PTXAS_FAST_COMPILE", None)
    else:
        env["PTXAS_FAST_COMPILE"] = ptxas_fast_compile

    build_cmd = ["bash", "./build.sh", "brotato", out_name, "--cu", f"--arch={arch}"]
    bin_path = puffer_dir / out_name
    layout_cmd = [str(bin_path), "layout", "--json"]

    info: dict[str, Any] = {
        "build_cmd": build_cmd,
        "layout_cmd": layout_cmd,
        "arch": arch,
        "full_opt": bool(full_opt),
        "ptxas_fast_compile": "0" if full_opt else ptxas_fast_compile,
        "bin_path": str(bin_path),
        "expected_obs_size": int(layout["obs_size"]),
        "expected_actions": int(layout["actions"]),
        "expected_layout_hash": str(layout["layout_hash"]),
        "expected_build_inputs_hash": build_inputs_hash,
        "cache_path": str(cache_path) if cache_path else None,
        "cache_hit": False,
    }
    if dry_run:
        info["dry_run"] = True
        return info

    cache_hit = False
    if cache_path is not None and cache_path.is_file():
        try:
            ver = brotato_train_meta.verify_binary_matches_source(puffer_dir, cache_path)
            bin_arch = str(ver.get("binary_cuda_arch", ""))
            arch_ok = (bin_arch == arch) or (arch == "native" and bool(bin_arch) and bin_arch != "unknown")
            if ver.get("matches") and arch_ok:
                bin_path.parent.mkdir(parents=True, exist_ok=True)
                tmp_dst = bin_path.with_name(f"{bin_path.name}.tmp.{os.getpid()}")
                shutil.copy2(cache_path, tmp_dst)
                os.replace(tmp_dst, bin_path)
                cache_hit = True
        except Exception:
            cache_hit = False

    if cache_hit:
        info["cache_hit"] = True
        info["build_wall_s"] = 0.0
    else:
        t0 = time.monotonic()
        res = subprocess.run(build_cmd, cwd=str(puffer_dir), env=env, check=False)
        info["build_wall_s"] = round(time.monotonic() - t0, 2)
        if res.returncode != 0:
            raise RuntimeError(f"build failed (rc={res.returncode}): {' '.join(build_cmd)}")

    bin_info = brotato_train_meta.read_binary_build_info(bin_path)
    got_env = str(bin_info["env"])
    got_obs = int(bin_info["obs_size"])
    got_heads = int(bin_info["num_atns"])
    got_act = int(bin_info["act_n"])
    if got_obs != int(layout["obs_size"]) or got_act != int(layout["actions"]):
        raise RuntimeError(
            f"layout mismatch: binary=(obs={got_obs}, act={got_act}) "
            f"!= schema=(obs={layout['obs_size']}, act={layout['actions']})"
        )
    got_lh = str(bin_info.get("layout_hash", "none"))
    if got_lh not in ("", "none") and got_lh != str(layout["layout_hash"]):
        raise RuntimeError(
            f"layout_hash mismatch: binary={got_lh} != schema={layout['layout_hash']}"
        )
    got_bih = str(bin_info.get("build_inputs_hash", "unknown"))
    if got_bih not in ("", "unknown") and got_bih != build_inputs_hash:
        raise RuntimeError(
            f"build_inputs_hash mismatch: binary={got_bih} != source={build_inputs_hash}"
        )

    if cache_path is not None and not cache_hit:
        cache_path.parent.mkdir(parents=True, exist_ok=True)
        tmp_cache = cache_path.with_name(f"{cache_path.name}.tmp.{os.getpid()}")
        shutil.copy2(bin_path, tmp_cache)
        os.replace(tmp_cache, cache_path)

    info["verified_layout"] = {
        "env": got_env,
        "obs_size": got_obs,
        "num_atns": got_heads,
        "actions": got_act,
        "layout_hash": str(layout["layout_hash"]),
        "git_commit": str(bin_info.get("git_commit", "unknown")),
        "build_inputs_hash": got_bih,
        "cuda_arch": str(bin_info.get("cuda_arch", "unknown")),
        "nvcc_version": str(bin_info.get("nvcc_version", "unknown")),
    }
    return info


def read_latest_agent_steps(metrics_csv: Path) -> int | None:
    if not metrics_csv.is_file():
        return None
    latest: int | None = None
    try:
        with metrics_csv.open("r", encoding="utf-8", errors="replace") as fh:
            for raw in fh:
                line = raw.strip()
                if not line or line.startswith("#") or line.startswith("agent_steps,"):
                    continue
                first = line.split(",", 1)[0].strip()
                val = _safe_float(first)
                if val is not None:
                    latest = int(round(val))
    except OSError:
        return latest
    return latest


def run_process_with_step_stop(
    cmd: list[str],
    cwd: Path,
    metrics_csv: Path,
    stop_at_steps: int | None,
    poll_interval_s: float,
    grace_timeout_s: float,
    stdout_log: Path,
    env: dict[str, str] | None,
) -> dict[str, Any]:
    stdout_log.parent.mkdir(parents=True, exist_ok=True)
    t0 = time.monotonic()
    stop_sent = False
    stop_sent_at: float | None = None
    last_steps: int | None = None

    with stdout_log.open("w", encoding="utf-8") as log_fh:
        proc = subprocess.Popen(
            cmd,
            cwd=str(cwd),
            env=env,
            stdout=log_fh,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        while True:
            rc = proc.poll()
            if rc is not None:
                break
            cur_steps = read_latest_agent_steps(metrics_csv)
            if cur_steps is not None:
                last_steps = cur_steps
            if stop_at_steps is not None and stop_at_steps > 0 and not stop_sent:
                if cur_steps is not None and cur_steps >= stop_at_steps:
                    # Signal the entire process group so rank 0 and forked NCCL ranks stop together.
                    try:
                        os.killpg(proc.pid, signal.SIGINT)
                    except ProcessLookupError:
                        pass
                    stop_sent = True
                    stop_sent_at = time.monotonic()
            elif stop_sent and stop_sent_at is not None:
                if time.monotonic() - stop_sent_at >= grace_timeout_s:
                    try:
                        os.killpg(proc.pid, signal.SIGTERM)
                    except ProcessLookupError:
                        pass
                    try:
                        proc.wait(timeout=15.0)
                    except subprocess.TimeoutExpired:
                        try:
                            os.killpg(proc.pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                    break
            time.sleep(max(0.05, poll_interval_s))
        rc = proc.wait()

    final_steps = read_latest_agent_steps(metrics_csv)
    if final_steps is not None:
        last_steps = final_steps
    return {
        "returncode": int(rc),
        "wall_s": round(time.monotonic() - t0, 3),
        "stop_signal_sent": stop_sent,
        "last_agent_steps": last_steps,
        "stdout_log": str(stdout_log),
    }


def build_train_command(
    bin_path: Path,
    config_path: str,
    run_id: str,
    checkpoint_dir: Path,
    log_dir: Path,
    gpus: int,
    gpu_offset: int,
    total_agents: int,
    horizon: int,
    minibatch_size: int,
    total_timesteps: int,
    layout_hash: str,
    git_commit: str,
    seed: int | None,
    seed_offset: int | None,
    resume_spec: str,
    overrides: dict[str, Any],
) -> list[str]:
    cmd = [
        str(bin_path),
        "train",
        "--headless",
        f"--config={config_path}",
        f"--base.run_id={run_id}",
        f"--base.checkpoint_dir={checkpoint_dir}",
        f"--base.log_dir={log_dir}",
        f"--base.gpu_offset={gpu_offset}",
        f"--base.layout_hash={layout_hash}",
        f"--base.git_commit={git_commit}",
        f"--train.gpus={gpus}",
        f"--vec.total_agents={total_agents}",
        f"--train.horizon={horizon}",
        f"--train.minibatch_size={minibatch_size}",
        f"--train.total_timesteps={total_timesteps}",
    ]
    if seed is not None:
        cmd.append(f"--base.seed={seed}")
    if seed_offset is not None:
        cmd.append(f"--env.seed_offset={seed_offset}")
    if resume_spec:
        cmd.append(f"--base.load_model_path={resume_spec}")
    if overrides.get("base.eval_episodes") is None:
        cmd.append("--base.eval_episodes=0")
    skip_keys = {"vec.total_agents", "train.horizon", "train.minibatch_size"}
    for key in sorted(overrides.keys()):
        if key in skip_keys:
            continue
        val = overrides[key]
        if val is None:
            continue
        cmd.append(f"--{key}={val}")
    return cmd


def load_ablation_manifest(preset: str | None, manifest_path: Path | None) -> list[dict[str, Any]]:
    if manifest_path is not None:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
        if isinstance(data, dict) and isinstance(data.get("experiments"), list):
            trials = data["experiments"]
        elif isinstance(data, list):
            trials = data
        else:
            raise ValueError(f"manifest must be a JSON list or {{\"experiments\": [...]}}: {manifest_path}")
    else:
        key = preset or "v32_reward_sweep"
        if key not in PRESET_ABLATIONS:
            raise ValueError(f"unknown preset '{key}'; available={sorted(PRESET_ABLATIONS)}")
        trials = [dict(item) for item in PRESET_ABLATIONS[key]]

    if not trials:
        raise ValueError("ablation trial list is empty")

    normalized: list[dict[str, Any]] = []
    seen_names: set[str] = set()
    for idx, raw in enumerate(trials):
        if not isinstance(raw, dict):
            raise ValueError(f"trial #{idx} must be a JSON object")
        name = str(raw.get("name") or f"trial_{idx:02d}").strip()
        if not name or not re.fullmatch(r"[A-Za-z0-9._-]+", name):
            raise ValueError(f"invalid trial name '{name}'")
        if name in seen_names:
            raise ValueError(f"duplicate trial name '{name}'")
        seen_names.add(name)
        overrides = raw.get("overrides") or {}
        if not isinstance(overrides, dict):
            raise ValueError(f"trial '{name}' overrides must be an object")
        normalized.append(
            {
                "name": name,
                "config": str(raw.get("config") or ""),
                "gpus": int(raw.get("gpus") or 0),
                "seed": int(raw["seed"]) if raw.get("seed") is not None else None,
                "seed_offset": int(raw["seed_offset"]) if raw.get("seed_offset") is not None else None,
                "overrides": dict(overrides),
            }
        )
    return normalized


def summarize_metrics_csv_tail(metrics_csv: Path) -> dict[str, Any]:
    if not metrics_csv.is_file():
        return {
            "rows": 0,
            "end_step": None,
            "sps_mean": None,
            "perf_wave1_last": None,
            "episode_return_wave1_last": None,
            "shop_actions_last": None,
            "rw_clamp_loss_max": None,
            "rw_clamp_loss_last": None,
        }
    rows, _ = brotato_train_meta.read_metrics_csv(metrics_csv)
    if not rows:
        return {
            "rows": 0,
            "end_step": None,
            "sps_mean": None,
            "perf_wave1_last": None,
            "episode_return_wave1_last": None,
            "shop_actions_last": None,
            "rw_clamp_loss_max": None,
            "rw_clamp_loss_last": None,
        }

    sps_vals = [v for r in rows if (v := _safe_float(r.get("sps"))) is not None and v > 0]
    pw1_vals = [v for r in rows if (v := _safe_float(r.get("perf_wave1"))) is not None]
    ret_vals = [v for r in rows if (v := _safe_float(r.get("episode_return_wave1"))) is not None]
    shop_vals = [v for r in rows if (v := _safe_float(r.get("shop_actions"))) is not None]
    clamp_vals = [v for r in rows if (v := _safe_float(r.get("rw_clamp_loss"))) is not None]
    end_step_val = _safe_float(rows[-1].get("agent_steps"))

    return {
        "rows": len(rows),
        "end_step": int(round(end_step_val)) if end_step_val is not None else None,
        "sps_mean": round(statistics.fmean(sps_vals), 1) if sps_vals else None,
        "perf_wave1_last": round(pw1_vals[-1], 4) if pw1_vals else None,
        "episode_return_wave1_last": round(ret_vals[-1], 4) if ret_vals else None,
        "shop_actions_last": round(shop_vals[-1], 4) if shop_vals else None,
        "rw_clamp_loss_max": round(max(clamp_vals), 6) if clamp_vals else None,
        "rw_clamp_loss_last": round(clamp_vals[-1], 6) if clamp_vals else None,
    }


def aggregate_eval_reports(eval_reports: Sequence[dict[str, Any]]) -> dict[str, Any]:
    if not eval_reports:
        return {
            "zones": [],
            "modes": [],
            "characters": 0,
            "macro_mean_wave": None,
            "p10_wave": None,
            "p50_wave": None,
            "p90_wave": None,
            "max_wave": None,
            "bottom10_mean_wave": None,
            "bottom10": [],
            "per_zone": {},
        }

    char_waves: dict[str, list[float]] = {}
    all_ep_waves: list[float] = []
    per_zone: dict[str, dict[str, Any]] = {}
    zones_seen: set[int] = set()
    modes_seen: set[str] = set()

    for rep in eval_reports:
        cfg = rep.get("config") or {}
        z = int(cfg.get("zone", 0))
        mode = str(cfg.get("action_mode", "argmax"))
        zones_seen.add(z)
        modes_seen.add(mode)
        overall = rep.get("overall") or {}
        per_zone[f"z{z}_{mode}"] = {
            "zone": z,
            "mode": mode,
            "macro_mean_wave": overall.get("macro_mean_wave"),
            "pooled_median_wave": overall.get("pooled_median_wave"),
            "pooled_p90_wave": overall.get("pooled_p90_wave"),
            "max_wave": overall.get("max_wave"),
            "characters": overall.get("characters"),
        }
        for row in rep.get("summary") or []:
            cname = str(row.get("character_name") or row.get("character_id") or "")
            mw = _safe_float(row.get("mean_wave"))
            if cname and mw is not None:
                char_waves.setdefault(cname, []).append(mw)
        episodes = rep.get("episodes") or {}
        if isinstance(episodes, dict) and episodes:
            for ep_list in episodes.values():
                for ep in ep_list:
                    if ep.get("status", "ok") in ("ok", "bridge_warn"):
                        w = _safe_float(ep.get("waves_reached"))
                        if w is not None:
                            all_ep_waves.append(w)

    char_means = sorted(
        ((cname, round(statistics.fmean(vals), 3)) for cname, vals in char_waves.items()),
        key=lambda item: (item[1], item[0]),
    )
    char_vals = [v for _, v in char_means]
    pooled = sorted(all_ep_waves) if all_ep_waves else sorted(char_vals)
    bottom10 = char_means[:10]
    bottom10_mean = round(statistics.fmean([v for _, v in bottom10]), 3) if bottom10 else None
    p10 = _quantile(pooled, 0.10)
    p50 = _quantile(pooled, 0.50)
    p90 = _quantile(pooled, 0.90)

    return {
        "zones": sorted(zones_seen),
        "modes": sorted(modes_seen),
        "characters": len(char_means),
        "macro_mean_wave": round(statistics.fmean(char_vals), 3) if char_vals else None,
        "p10_wave": round(p10, 3) if p10 is not None else None,
        "p50_wave": round(p50, 3) if p50 is not None else None,
        "p90_wave": round(p90, 3) if p90 is not None else None,
        "max_wave": round(pooled[-1], 2) if pooled else None,
        "bottom10_mean_wave": bottom10_mean,
        "bottom10": [{"character": c, "mean_wave": v} for c, v in bottom10],
        "per_zone": per_zone,
    }


def _fmt_opt(val: Any, fmt: str) -> str:
    if val is None:
        return "-"
    try:
        f = float(val)
    except (TypeError, ValueError):
        return str(val)
    if not math.isfinite(f):
        return "-"
    return fmt % f


def render_ablation_leaderboard(
    title: str,
    entries: list[dict[str, Any]],
) -> tuple[str, list[dict[str, Any]]]:
    ranked = sorted(
        entries,
        key=lambda e: (
            e.get("eval", {}).get("macro_mean_wave") is not None,
            float(e.get("eval", {}).get("macro_mean_wave") or -1e9),
            float(e.get("eval", {}).get("bottom10_mean_wave") or -1e9),
            str(e.get("name", "")),
        ),
        reverse=True,
    )

    lines = [
        f"# {title}",
        "",
        "| # | 实验 | 状态 | 步数 | 宏均波次 | p10 | p50 | p90 | Bottom-10 均波 | ret_w1 | shop_act | rw_clamp_loss | SPS |",
        "| ---: | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for rank, item in enumerate(ranked, start=1):
        ev = item.get("eval") or {}
        tr = item.get("train_metrics") or {}
        lines.append(
            f"| {rank} | `{item.get('name', '-')}` | {item.get('status', '-')} | "
            f"{_fmt_opt(tr.get('end_step'), '%.0f')} | "
            f"{_fmt_opt(ev.get('macro_mean_wave'), '%.2f')} | "
            f"{_fmt_opt(ev.get('p10_wave'), '%.2f')} | "
            f"{_fmt_opt(ev.get('p50_wave'), '%.2f')} | "
            f"{_fmt_opt(ev.get('p90_wave'), '%.2f')} | "
            f"{_fmt_opt(ev.get('bottom10_mean_wave'), '%.2f')} | "
            f"{_fmt_opt(tr.get('episode_return_wave1_last'), '%.3f')} | "
            f"{_fmt_opt(tr.get('shop_actions_last'), '%.2f')} | "
            f"{_fmt_opt(tr.get('rw_clamp_loss_max'), '%.5f')} | "
            f"{_fmt_opt(tr.get('sps_mean'), '%.0f')} |"
        )

    lines += ["", "## 弱势 Bottom-10 明细与分图表现", ""]
    for item in ranked:
        ev = item.get("eval") or {}
        b10 = ev.get("bottom10") or []
        b10_txt = ", ".join(f"{x['character']}({x['mean_wave']:.2f})" for x in b10) if b10 else "-"
        pz = ev.get("per_zone") or {}
        pz_txt = ", ".join(
            f"{k}={_fmt_opt(v.get('macro_mean_wave'), '%.2f')}"
            for k, v in sorted(pz.items())
        ) or "-"
        lines.append(f"- `{item.get('name', '-')}`: 分图 `{pz_txt}`; Bottom-10: {b10_txt}")

    return "\n".join(lines) + "\n", ranked


def run_parallel_gpu_evals(
    puffer_dir: Path,
    bin_path: Path,
    config_path: str,
    checkpoint: Path,
    gpu_ids: list[int],
    zones: list[int],
    modes: list[str],
    characters: str,
    seeds: int,
    danger: int,
    endless: bool,
    batch_size: int,
    out_dir: Path,
) -> list[dict[str, Any]]:
    jobs: list[tuple[int, str, Path, Path]] = []
    for z in zones:
        for m in modes:
            jpath = out_dir / f"eval_z{z}_{m}.json"
            mpath = out_dir / f"eval_z{z}_{m}.md"
            jobs.append((z, m, jpath, mpath))

    out_dir.mkdir(parents=True, exist_ok=True)
    gpu_pool = list(gpu_ids) if gpu_ids else [0]
    results: list[dict[str, Any]] = []

    def _run_one(slot: int, zone: int, mode: str, jpath: Path, mpath: Path) -> dict[str, Any]:
        gid = gpu_pool[slot % len(gpu_pool)]
        env = dict(os.environ)
        env["CUDA_VISIBLE_DEVICES"] = str(gid)
        cmd = [
            sys.executable,
            str(puffer_dir / "tools" / "brotato_gpu_eval.py"),
            "--puffer-dir", str(puffer_dir),
            "--checkpoint", str(checkpoint),
            "--backend", "gpu",
            "--bin-path", str(bin_path),
            "--config", config_path,
            "--characters", characters,
            "--seeds", str(seeds),
            "--action-mode", mode,
            "--danger", str(danger),
            "--zone", str(zone),
            "--batch-size", str(batch_size),
            "--json", str(jpath),
            "--markdown", str(mpath),
            "--quiet",
        ]
        if endless:
            cmd.append("--endless")
        else:
            cmd.append("--no-endless")
        res = subprocess.run(cmd, cwd=str(puffer_dir), env=env, capture_output=True, text=True, check=False)
        if res.returncode != 0:
            raise RuntimeError(
                f"GPU eval failed on GPU {gid} (zone={zone}, mode={mode}, rc={res.returncode}): "
                f"{res.stderr or res.stdout}"
            )
        return json.loads(jpath.read_text(encoding="utf-8"))

    max_workers = min(len(gpu_pool), len(jobs))
    with ThreadPoolExecutor(max_workers=max(1, max_workers)) as pool:
        futs = [
            pool.submit(_run_one, idx, z, m, jp, mp)
            for idx, (z, m, jp, mp) in enumerate(jobs)
        ]
        for fut in as_completed(futs):
            results.append(fut.result())

    results.sort(key=lambda r: (int(r["config"]["zone"]), str(r["config"]["action_mode"])))
    return results


def export_policy_gz(
    puffer_dir: Path,
    checkpoint: Path,
    config_path: Path,
    output_gz: Path,
) -> dict[str, Any]:
    ckpt_info = brotato_gpu_eval.resolve_checkpoint_info(
        puffer_dir=puffer_dir,
        ckpt_path=checkpoint,
        config_path=config_path,
        hidden_override=None,
        layers_override=None,
        run_id_override="",
        step_override="",
        verify_layout=True,
        bin_path=None,
    )
    output_gz.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="bt_policy_export_") as td:
        raw_json = Path(td) / "policy.json"
        export_policy.export(
            checkpoint_path=str(checkpoint),
            output_path=str(raw_json),
            obs_size=int(ckpt_info["obs_size"]),
            hidden=int(ckpt_info["hidden_size"]),
            layers=int(ckpt_info["num_layers"]),
            actions=int(ckpt_info["actions"]),
            continuous=False,
            overwrite=True,
            core_dir=puffer_dir / "ocean" / "brotato",
            train_revision=str(ckpt_info["base_commit"]),
            shop_action_budget=ckpt_info["shop_action_budget"],
            shop_lock_toggle_cap=ckpt_info["shop_lock_toggle_cap"],
            config_path=config_path,
        )
        raw_bytes = raw_json.read_bytes()
        tmp_gz = output_gz.with_suffix(output_gz.suffix + f".tmp.{os.getpid()}")
        try:
            with gzip.open(tmp_gz, "wb", compresslevel=6) as gz:
                gz.write(raw_bytes)
            os.replace(tmp_gz, output_gz)
        except BaseException:
            tmp_gz.unlink(missing_ok=True)
            raise
    return {
        "policy_gz": str(output_gz),
        "raw_bytes": len(raw_bytes),
        "compressed_bytes": output_gz.stat().st_size,
        "checkpoint": ckpt_info,
    }


def create_return_bundle(
    bundle_path: Path,
    checkpoint: Path,
    policy_gz: Path | None,
    metrics_csv: Path | None,
    chars_csv: Path | None,
    effective_ini: Path | None,
    eval_summary_md: Path | None,
    eval_summary_json: Path | None,
    extra_files: Sequence[Path],
    max_bytes: int,
) -> dict[str, Any]:
    bundle_path.parent.mkdir(parents=True, exist_ok=True)
    meta_path = Path(str(checkpoint) + ".meta.json")
    candidates: list[tuple[str, Path]] = []

    if checkpoint.is_file():
        candidates.append((f"checkpoint/{checkpoint.name}", checkpoint))
    if meta_path.is_file():
        candidates.append((f"checkpoint/{meta_path.name}", meta_path))
    if policy_gz is not None and policy_gz.is_file():
        candidates.append(("policy/policy.json.gz", policy_gz))
    if metrics_csv is not None and metrics_csv.is_file():
        candidates.append((f"logs/{metrics_csv.name}", metrics_csv))
    if chars_csv is not None and chars_csv.is_file():
        candidates.append((f"logs/{chars_csv.name}", chars_csv))
    if effective_ini is not None and effective_ini.is_file():
        candidates.append((f"logs/{effective_ini.name}", effective_ini))
    if eval_summary_md is not None and eval_summary_md.is_file():
        candidates.append((f"eval/{eval_summary_md.name}", eval_summary_md))
    if eval_summary_json is not None and eval_summary_json.is_file():
        candidates.append((f"eval/{eval_summary_json.name}", eval_summary_json))
    for ef in extra_files:
        if ef.is_file() and not ef.name.endswith(".state"):
            candidates.append((f"eval/{ef.name}", ef))

    # Deduplicate by arcname while excluding .state sidecars (often >10 MB).
    dedup: list[tuple[str, Path]] = []
    seen: set[str] = set()
    for arcname, src in candidates:
        if src.name.endswith(".state") or arcname in seen:
            continue
        seen.add(arcname)
        dedup.append((arcname, src))

    tmp_tar = bundle_path.with_suffix(bundle_path.suffix + f".tmp.{os.getpid()}")
    slim_level = 0
    dropped_members: list[str] = []
    try:
        with tarfile.open(tmp_tar, "w:gz", compresslevel=6) as tf:
            for arcname, src in dedup:
                tf.add(src, arcname=arcname)
        size = tmp_tar.stat().st_size
        if max_bytes > 0 and size > max_bytes:
            # Tier 1: drop verbose per-zone raw eval JSONs first.
            tier1 = [(a, s) for a, s in dedup if not (a.startswith("eval/eval_z") and a.endswith(".json"))]
            dropped_members.extend(a for a, _ in dedup if a not in {x for x, _ in tier1})
            with tarfile.open(tmp_tar, "w:gz", compresslevel=9) as tf:
                for arcname, src in tier1:
                    tf.add(src, arcname=arcname)
            size = tmp_tar.stat().st_size
            dedup = tier1
            slim_level = 1
        if max_bytes > 0 and size > max_bytes:
            # Tier 2: drop policy.json.gz since it can be deterministically re-exported from .bin + .meta.json.
            tier2 = [(a, s) for a, s in dedup if a != "policy/policy.json.gz"]
            dropped_members.extend(a for a, _ in dedup if a not in {x for x, _ in tier2})
            with tarfile.open(tmp_tar, "w:gz", compresslevel=9) as tf:
                for arcname, src in tier2:
                    tf.add(src, arcname=arcname)
            size = tmp_tar.stat().st_size
            dedup = tier2
            slim_level = 2
        if max_bytes > 0 and size > max_bytes:
            raise RuntimeError(
                f"return bundle {bundle_path} is {size} bytes, exceeding limit {max_bytes} bytes"
            )
        os.replace(tmp_tar, bundle_path)
    except BaseException:
        tmp_tar.unlink(missing_ok=True)
        raise

    return {
        "bundle_path": str(bundle_path),
        "size_bytes": bundle_path.stat().st_size,
        "max_bytes": int(max_bytes),
        "slim_level": slim_level,
        "dropped_members": dropped_members,
        "members": [arc for arc, _ in dedup],
    }


def plan_ablation_run(
    puffer_dir: Path,
    bin_path: Path,
    default_config: str,
    trials: list[dict[str, Any]],
    out_root: Path,
    gpu_ids: list[int],
    gpu_mem_mib: int,
    layout: dict[str, Any],
    throughput_profile: str,
    default_gpus_per_trial: int,
    default_snapshot_pool_size: int,
    default_snapshot_start_prob: float,
    default_total_agents_override: int | None,
    default_horizon_override: int | None,
    default_minibatch_size_override: int | None,
    total_timesteps: int,
    stop_at_steps: int | None,
) -> list[dict[str, Any]]:
    if not gpu_ids:
        raise ValueError("gpu_ids cannot be empty")
    if default_gpus_per_trial <= 0 or default_gpus_per_trial > len(gpu_ids):
        raise ValueError(
            f"gpus_per_trial ({default_gpus_per_trial}) must be in 1..{len(gpu_ids)}"
        )

    planned: list[dict[str, Any]] = []
    n_gpus = len(gpu_ids)
    # Greedy First-Fit wave packing guarantees zero physical GPU overlap for heterogeneous multi-GPU trials.
    waves_free: list[list[int]] = []

    obs_size = int(layout["obs_size"])
    actions = int(layout["actions"])
    state_bytes = int(layout["state_bytes"])
    layout_hash = str(layout["layout_hash"])
    git_commit = str(layout["base_commit"])

    for trial in trials:
        t_gpus = trial["gpus"] if trial["gpus"] > 0 else default_gpus_per_trial
        if t_gpus > n_gpus:
            raise ValueError(f"trial '{trial['name']}' requests {t_gpus} GPUs, only {n_gpus} available")

        wave_idx = -1
        for idx, free in enumerate(waves_free):
            if len(free) >= t_gpus:
                wave_idx = idx
                break
        if wave_idx < 0:
            wave_idx = len(waves_free)
            waves_free.append(list(gpu_ids))
        assigned_gpu_ids = waves_free[wave_idx][:t_gpus]
        del waves_free[wave_idx][:t_gpus]
        cuda_visible_devices = ",".join(str(g) for g in assigned_gpu_ids)

        run_id = trial["name"]
        cfg_path = trial["config"] or default_config
        merged_overrides: dict[str, Any] = {
            "env.snapshot_pool_size": str(default_snapshot_pool_size),
            "env.snapshot_start_prob": str(default_snapshot_start_prob),
        }
        merged_overrides.update(trial["overrides"])

        conc_in = resolve_trial_concurrency_inputs(
            puffer_dir=puffer_dir,
            config_path=cfg_path,
            overrides=merged_overrides,
            default_snapshot_pool_size=default_snapshot_pool_size,
            default_horizon_override=default_horizon_override,
            default_total_agents_override=default_total_agents_override,
            default_minibatch_size_override=default_minibatch_size_override,
        )
        trial_plan = recommend_cluster_concurrency(
            gpu_count=t_gpus,
            gpu_mem_mib=gpu_mem_mib,
            obs_size=obs_size,
            actions=actions,
            state_bytes=state_bytes,
            horizon=conc_in["horizon"],
            snapshot_pool_size=conc_in["snapshot_pool_size"],
            async_enabled=conc_in["async_enabled"],
            bf16=conc_in["bf16"],
            hidden_size=conc_in["hidden_size"],
            num_layers=conc_in["num_layers"],
            throughput_profile=throughput_profile,
            total_agents_override=conc_in["total_agents_override"],
            minibatch_size_override=conc_in["minibatch_size_override"],
            strict_vram=True,
        )

        ckpt_root = out_root / "checkpoints"
        log_root = out_root / "logs"
        cmd = build_train_command(
            bin_path=bin_path,
            config_path=cfg_path,
            run_id=run_id,
            checkpoint_dir=ckpt_root,
            log_dir=log_root,
            gpus=t_gpus,
            gpu_offset=0,
            total_agents=int(trial_plan["total_agents_per_gpu"]),
            horizon=int(trial_plan["horizon"]),
            minibatch_size=int(trial_plan["minibatch_size_per_gpu"]),
            total_timesteps=total_timesteps,
            layout_hash=layout_hash,
            git_commit=git_commit,
            seed=trial["seed"],
            seed_offset=trial["seed_offset"],
            resume_spec="",
            overrides=merged_overrides,
        )
        planned.append(
            {
                "name": trial["name"],
                "run_id": run_id,
                "config": cfg_path,
                "wave": wave_idx,
                "gpus": t_gpus,
                "gpu_offset": 0,
                "assigned_gpu_ids": assigned_gpu_ids,
                "gpu_ids": assigned_gpu_ids,
                "cuda_visible_devices": cuda_visible_devices,
                "plan": trial_plan,
                "checkpoint_dir": str(ckpt_root / "brotato" / run_id),
                "metrics_csv": str(log_root / "brotato" / f"{run_id}_metrics.csv"),
                "chars_csv": str(log_root / "brotato" / f"{run_id}_chars.csv"),
                "stdout_log": str(out_root / "stdout" / f"{run_id}.log"),
                "stop_at_steps": stop_at_steps,
                "cmd": cmd,
            }
        )
    return planned


def run_ablation(args: argparse.Namespace) -> int:
    puffer_dir = Path(args.puffer_dir).resolve()
    bin_path = Path(args.bin_path).resolve() if args.bin_path else (puffer_dir / "puffer_brotato")
    out_root = Path(args.out_dir).resolve() if args.out_dir else (puffer_dir / "runs" / f"ablate_{_utc_stamp()}")

    probe = probe_cluster(
        puffer_dir=puffer_dir,
        config_path=args.config,
        snapshot_pool_size=args.snapshot_pool_size,
        throughput_profile=args.throughput_profile,
        total_agents_override=None,
        minibatch_size_override=None,
        horizon_override=None,
        simulated_gpu_count=args.sim_gpus,
        simulated_gpu_mem_mib=args.sim_mem_mib,
        simulated_sm_arch=args.sim_arch,
        bin_path=bin_path if bin_path.is_file() else None,
    )
    if probe["plan"] is None or not probe["gpus"]:
        raise RuntimeError("no GPUs detected; pass --sim-gpus for --dry-run planning")
    layout = probe["layout"]

    gpu_ids = _parse_int_csv(args.gpu_ids) if args.gpu_ids else [int(g["index"]) for g in probe["gpus"]]
    gpu_mem_by_id = {int(g["index"]): int(g["memory_mib"]) for g in probe["gpus"]}
    selected_mems = [gpu_mem_by_id[gid] for gid in gpu_ids if gid in gpu_mem_by_id]
    min_mem_mib = min(selected_mems) if selected_mems else min(int(g["memory_mib"]) for g in probe["gpus"])

    trials = load_ablation_manifest(args.preset, Path(args.manifest).resolve() if args.manifest else None)
    planned = plan_ablation_run(
        puffer_dir=puffer_dir,
        bin_path=bin_path,
        default_config=args.config,
        trials=trials,
        out_root=out_root,
        gpu_ids=gpu_ids,
        gpu_mem_mib=min_mem_mib,
        layout=layout,
        throughput_profile=args.throughput_profile,
        default_gpus_per_trial=args.gpus_per_trial,
        default_snapshot_pool_size=args.snapshot_pool_size,
        default_snapshot_start_prob=args.snapshot_start_prob,
        default_total_agents_override=args.total_agents,
        default_horizon_override=args.horizon,
        default_minibatch_size_override=args.minibatch_size,
        total_timesteps=int(args.total_timesteps),
        stop_at_steps=args.stop_at_steps,
    )

    wave_groups: dict[int, list[dict[str, Any]]] = {}
    for spec in planned:
        wave_groups.setdefault(int(spec["wave"]), []).append(spec)
    waves_summary = [
        {
            "wave": w,
            "trials": [s["name"] for s in wave_groups[w]],
            "assigned_gpu_ids": [s["assigned_gpu_ids"] for s in wave_groups[w]],
        }
        for w in sorted(wave_groups)
    ]

    if args.dry_run:
        print(
            json.dumps(
                {"out_dir": str(out_root), "probe": probe, "waves": waves_summary, "trials": planned},
                indent=2,
                ensure_ascii=False,
            )
        )
        return 0

    out_root.mkdir(parents=True, exist_ok=True)
    eval_zones = _parse_int_csv(args.eval_zones)
    eval_modes = _parse_str_csv(args.eval_modes)

    entries: list[dict[str, Any]] = []

    def _exec_trial(spec: dict[str, Any]) -> dict[str, Any]:
        trial_env = dict(os.environ)
        trial_env["CUDA_VISIBLE_DEVICES"] = str(spec["cuda_visible_devices"])
        run_res = run_process_with_step_stop(
            cmd=spec["cmd"],
            cwd=puffer_dir,
            metrics_csv=Path(spec["metrics_csv"]),
            stop_at_steps=spec["stop_at_steps"],
            poll_interval_s=args.poll_interval,
            grace_timeout_s=args.grace_timeout,
            stdout_log=Path(spec["stdout_log"]),
            env=trial_env,
        )
        train_metrics = summarize_metrics_csv_tail(Path(spec["metrics_csv"]))
        ckpt_dir = Path(spec["checkpoint_dir"])
        eval_summary: dict[str, Any] = {}
        status = "ok" if run_res["returncode"] == 0 else f"train_rc_{run_res['returncode']}"
        ckpt_path_str = ""
        ckpt_agent_steps: int | None = None
        if run_res["returncode"] == 0 and ckpt_dir.is_dir():
            ckpt_path = brotato_gpu_eval.resolve_checkpoint_path(ckpt_dir)
            ckpt_path_str = str(ckpt_path)
            ckpt_agent_steps = read_checkpoint_agent_steps(ckpt_path)
            if train_metrics.get("end_step") is None and ckpt_agent_steps is not None:
                train_metrics["end_step"] = ckpt_agent_steps
            if not args.skip_eval:
                eval_dir = out_root / "eval" / spec["name"]
                eval_reps = run_parallel_gpu_evals(
                    puffer_dir=puffer_dir,
                    bin_path=bin_path,
                    config_path=spec["config"],
                    checkpoint=ckpt_path,
                    gpu_ids=spec["assigned_gpu_ids"],
                    zones=eval_zones,
                    modes=eval_modes,
                    characters=args.eval_characters,
                    seeds=args.eval_seeds,
                    danger=args.eval_danger,
                    endless=True,
                    batch_size=args.eval_batch_size,
                    out_dir=eval_dir,
                )
                eval_summary = aggregate_eval_reports(eval_reps)
        return {
            "name": spec["name"],
            "status": status,
            "wave": spec["wave"],
            "assigned_gpu_ids": spec["assigned_gpu_ids"],
            "gpu_ids": spec["assigned_gpu_ids"],
            "cuda_visible_devices": spec["cuda_visible_devices"],
            "plan": spec["plan"],
            "checkpoint": ckpt_path_str,
            "checkpoint_agent_steps": ckpt_agent_steps,
            "train_run": run_res,
            "train_metrics": train_metrics,
            "eval": eval_summary,
        }

    for wave_idx in sorted(wave_groups):
        wave = wave_groups[wave_idx]
        with ThreadPoolExecutor(max_workers=len(wave)) as pool:
            futs = [pool.submit(_exec_trial, spec) for spec in wave]
            for fut in as_completed(futs):
                entries.append(fut.result())

    md_text, ranked = render_ablation_leaderboard(
        title=f"8×A100 消融实验排行榜 ({args.preset or Path(args.manifest).name})",
        entries=entries,
    )
    lb_md = out_root / "leaderboard.md"
    lb_json = out_root / "leaderboard.json"
    lb_md.write_text(md_text, encoding="utf-8")
    lb_json.write_text(
        json.dumps({"out_dir": str(out_root), "waves": waves_summary, "ranked": ranked}, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )
    print(md_text)
    print(f"[ablate] leaderboard written to {lb_md} and {lb_json}")
    return 0 if all(e["status"] == "ok" for e in ranked) else 1


def run_cluster_train(args: argparse.Namespace) -> int:
    puffer_dir = Path(args.puffer_dir).resolve()
    bin_path = Path(args.bin_path).resolve() if args.bin_path else (puffer_dir / "puffer_brotato")
    run_id = args.run_id or f"a100_all74_allzones_{_utc_stamp()}"
    out_root = Path(args.out_dir).resolve() if args.out_dir else (puffer_dir / "runs" / run_id)

    overrides: dict[str, Any] = {
        "env.snapshot_pool_size": str(args.snapshot_pool_size),
        "env.snapshot_start_prob": str(args.snapshot_start_prob),
    }
    for kv in args.override or []:
        if "=" not in kv:
            raise ValueError(f"override must be section.key=value, got '{kv}'")
        k, v = kv.split("=", 1)
        overrides[k.strip()] = v.strip()

    probe = probe_cluster(
        puffer_dir=puffer_dir,
        config_path=args.config,
        snapshot_pool_size=args.snapshot_pool_size,
        throughput_profile=args.throughput_profile,
        total_agents_override=None,
        minibatch_size_override=None,
        horizon_override=None,
        simulated_gpu_count=args.sim_gpus,
        simulated_gpu_mem_mib=args.sim_mem_mib,
        simulated_sm_arch=args.sim_arch,
        bin_path=bin_path if bin_path.is_file() else None,
    )
    if probe["plan"] is None or not probe["gpus"]:
        raise RuntimeError("no GPUs detected; pass --sim-gpus for --dry-run planning")
    layout = probe["layout"]

    detected_gpu_ids = [int(g["index"]) for g in probe["gpus"]]
    gpu_mem_by_id = {int(g["index"]): int(g["memory_mib"]) for g in probe["gpus"]}
    if args.gpu_ids:
        explicit_gpu_ids = _parse_int_csv(args.gpu_ids)
        if not explicit_gpu_ids:
            raise ValueError("--gpu-ids cannot be empty")
        use_gpus = int(args.gpus) if args.gpus is not None else len(explicit_gpu_ids)
        if use_gpus <= 0 or use_gpus > len(explicit_gpu_ids):
            raise ValueError(f"--gpus ({use_gpus}) must be in 1..{len(explicit_gpu_ids)}")
        assigned_gpu_ids = explicit_gpu_ids[:use_gpus]
    else:
        detected_gpus = len(detected_gpu_ids)
        use_gpus = int(args.gpus) if args.gpus is not None else detected_gpus
        if use_gpus <= 0 or use_gpus > detected_gpus:
            raise ValueError(f"--gpus ({use_gpus}) must be in 1..{detected_gpus}")
        if args.gpu_offset < 0 or args.gpu_offset + use_gpus > detected_gpus:
            raise ValueError(
                f"--gpu-offset ({args.gpu_offset}) + --gpus ({use_gpus}) exceeds detected GPUs ({detected_gpus})"
            )
        assigned_gpu_ids = detected_gpu_ids[args.gpu_offset : args.gpu_offset + use_gpus]

    selected_mems = [gpu_mem_by_id[gid] for gid in assigned_gpu_ids if gid in gpu_mem_by_id]
    min_mem_mib = min(selected_mems) if selected_mems else min(int(g["memory_mib"]) for g in probe["gpus"])
    conc_in = resolve_trial_concurrency_inputs(
        puffer_dir=puffer_dir,
        config_path=args.config,
        overrides=overrides,
        default_snapshot_pool_size=args.snapshot_pool_size,
        default_horizon_override=args.horizon,
        default_total_agents_override=args.total_agents,
        default_minibatch_size_override=args.minibatch_size,
    )
    plan = recommend_cluster_concurrency(
        gpu_count=use_gpus,
        gpu_mem_mib=min_mem_mib,
        obs_size=int(layout["obs_size"]),
        actions=int(layout["actions"]),
        state_bytes=int(layout["state_bytes"]),
        horizon=conc_in["horizon"],
        snapshot_pool_size=conc_in["snapshot_pool_size"],
        async_enabled=conc_in["async_enabled"],
        bf16=conc_in["bf16"],
        hidden_size=conc_in["hidden_size"],
        num_layers=conc_in["num_layers"],
        throughput_profile=args.throughput_profile,
        total_agents_override=conc_in["total_agents_override"],
        minibatch_size_override=conc_in["minibatch_size_override"],
        strict_vram=True,
    )
    probe["plan"] = plan

    cuda_visible_devices = ",".join(str(g) for g in assigned_gpu_ids)
    ckpt_root = out_root / "checkpoints"
    log_root = out_root / "logs"
    cmd = build_train_command(
        bin_path=bin_path,
        config_path=args.config,
        run_id=run_id,
        checkpoint_dir=ckpt_root,
        log_dir=log_root,
        gpus=use_gpus,
        gpu_offset=0,
        total_agents=int(plan["total_agents_per_gpu"]),
        horizon=int(plan["horizon"]),
        minibatch_size=int(plan["minibatch_size_per_gpu"]),
        total_timesteps=int(args.total_timesteps),
        layout_hash=str(layout["layout_hash"]),
        git_commit=str(layout["base_commit"]),
        seed=args.seed,
        seed_offset=args.seed_offset,
        resume_spec=args.resume or "",
        overrides=overrides,
    )

    train_plan = {
        "run_id": run_id,
        "out_dir": str(out_root),
        "gpus": use_gpus,
        "gpu_offset": 0,
        "assigned_gpu_ids": assigned_gpu_ids,
        "cuda_visible_devices": cuda_visible_devices,
        "cluster_total_agents": int(plan["total_agents_per_gpu"]) * use_gpus,
        "stop_at_steps": args.stop_at_steps,
        "resume": args.resume or None,
        "plan": plan,
        "cmd": cmd,
        "probe": probe,
    }
    if args.dry_run:
        print(json.dumps(train_plan, indent=2, ensure_ascii=False))
        return 0

    out_root.mkdir(parents=True, exist_ok=True)
    metrics_csv = log_root / "brotato" / f"{run_id}_metrics.csv"
    chars_csv = log_root / "brotato" / f"{run_id}_chars.csv"
    effective_ini = log_root / "brotato" / f"{run_id}.ini"
    stdout_log = out_root / "train.log"

    train_env = dict(os.environ)
    train_env["CUDA_VISIBLE_DEVICES"] = cuda_visible_devices
    train_res = run_process_with_step_stop(
        cmd=cmd,
        cwd=puffer_dir,
        metrics_csv=metrics_csv,
        stop_at_steps=args.stop_at_steps,
        poll_interval_s=args.poll_interval,
        grace_timeout_s=args.grace_timeout,
        stdout_log=stdout_log,
        env=train_env,
    )
    if train_res["returncode"] != 0:
        raise RuntimeError(
            f"training exited with rc={train_res['returncode']}; see {stdout_log}"
        )

    ckpt_dir = ckpt_root / "brotato" / run_id
    ckpt_path = brotato_gpu_eval.resolve_checkpoint_path(ckpt_dir)
    ckpt_agent_steps = read_checkpoint_agent_steps(ckpt_path)
    cfg_abs = (puffer_dir / args.config).resolve() if not Path(args.config).is_absolute() else Path(args.config)

    policy_gz = out_root / "policy" / f"{run_id}_policy.json.gz"
    export_info = export_policy_gz(puffer_dir, ckpt_path, cfg_abs, policy_gz)

    eval_dir = out_root / "eval"
    eval_summary_md = eval_dir / "eval_summary.md"
    eval_summary_json = eval_dir / "eval_summary.json"
    eval_extra: list[Path] = []
    eval_agg: dict[str, Any] = {}

    if not args.skip_eval:
        eval_zones = _parse_int_csv(args.eval_zones)
        eval_modes = _parse_str_csv(args.eval_modes)
        eval_reps = run_parallel_gpu_evals(
            puffer_dir=puffer_dir,
            bin_path=bin_path,
            config_path=args.config,
            checkpoint=ckpt_path,
            gpu_ids=assigned_gpu_ids,
            zones=eval_zones,
            modes=eval_modes,
            characters=args.eval_characters,
            seeds=args.eval_seeds,
            danger=args.eval_danger,
            endless=True,
            batch_size=args.eval_batch_size,
            out_dir=eval_dir,
        )
        eval_agg = aggregate_eval_reports(eval_reps)
        train_metrics = summarize_metrics_csv_tail(metrics_csv)
        if train_metrics.get("end_step") is None and ckpt_agent_steps is not None:
            train_metrics["end_step"] = ckpt_agent_steps
        eval_summary_json.write_text(
            json.dumps(
                {
                    "run_id": run_id,
                    "assigned_gpu_ids": assigned_gpu_ids,
                    "checkpoint": str(ckpt_path),
                    "checkpoint_agent_steps": ckpt_agent_steps,
                    "train_metrics": train_metrics,
                    "eval": eval_agg,
                },
                indent=2,
                ensure_ascii=False,
            )
            + "\n",
            encoding="utf-8",
        )
        md_lines = [
            f"# {run_id} 评估汇总 ({args.eval_characters} × 3 地图)",
            "",
            f"- Checkpoint: `{ckpt_path.name}` (`agent_steps={ckpt_agent_steps}`, `layout_hash={layout['layout_hash'][:12]}`)",
            f"- 宏均波次: `{_fmt_opt(eval_agg.get('macro_mean_wave'), '%.2f')}`, "
            f"p10/p50/p90: `{_fmt_opt(eval_agg.get('p10_wave'), '%.2f')}` / "
            f"`{_fmt_opt(eval_agg.get('p50_wave'), '%.2f')}` / "
            f"`{_fmt_opt(eval_agg.get('p90_wave'), '%.2f')}`, "
            f"Bottom-10 均波: `{_fmt_opt(eval_agg.get('bottom10_mean_wave'), '%.2f')}`",
            "",
            "| 地图 / 模式 | 宏均波次 | 中位波次 | p90 波次 | 最大波次 |",
            "| --- | ---: | ---: | ---: | ---: |",
        ]
        for k, v in sorted((eval_agg.get("per_zone") or {}).items()):
            md_lines.append(
                f"| `{k}` | {_fmt_opt(v.get('macro_mean_wave'), '%.2f')} | "
                f"{_fmt_opt(v.get('pooled_median_wave'), '%.2f')} | "
                f"{_fmt_opt(v.get('pooled_p90_wave'), '%.2f')} | "
                f"{_fmt_opt(v.get('max_wave'), '%.0f')} |"
            )
        eval_summary_md.write_text("\n".join(md_lines) + "\n", encoding="utf-8")
        eval_extra = sorted(eval_dir.glob("eval_z*.*"))

    bundle_info: dict[str, Any] | None = None
    if not args.skip_bundle:
        bundle_path = out_root / f"{run_id}_return_bundle.tar.gz"
        bundle_info = create_return_bundle(
            bundle_path=bundle_path,
            checkpoint=ckpt_path,
            policy_gz=policy_gz,
            metrics_csv=metrics_csv,
            chars_csv=chars_csv,
            effective_ini=effective_ini,
            eval_summary_md=eval_summary_md if eval_summary_md.is_file() else None,
            eval_summary_json=eval_summary_json if eval_summary_json.is_file() else None,
            extra_files=eval_extra,
            max_bytes=args.bundle_max_bytes,
        )

    summary = {
        "run_id": run_id,
        "assigned_gpu_ids": assigned_gpu_ids,
        "cuda_visible_devices": cuda_visible_devices,
        "train_run": train_res,
        "checkpoint": str(ckpt_path),
        "checkpoint_agent_steps": ckpt_agent_steps,
        "policy_export": export_info,
        "eval_summary": eval_agg,
        "bundle": bundle_info,
    }
    print(json.dumps(summary, indent=2, ensure_ascii=False))
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Brotato 8xA100 Linux cluster probe, build, parallel ablation, and NCCL training orchestrator"
    )
    parser.add_argument("--puffer-dir", default=str(PUFFER_ROOT))
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_probe = sub.add_parser("probe", help="Probe GPUs, SM arch, VRAM, NCCL, and recommend concurrency")
    p_probe.add_argument("--config", default=DEFAULT_CLUSTER_CONFIG)
    p_probe.add_argument("--snapshot-pool-size", type=int, default=DEFAULT_SNAPSHOT_POOL_SIZE)
    p_probe.add_argument("--throughput-profile", choices=("balanced", "max"), default="balanced")
    p_probe.add_argument("--total-agents", type=int, default=None)
    p_probe.add_argument("--minibatch-size", type=int, default=None)
    p_probe.add_argument("--horizon", type=int, default=None)
    p_probe.add_argument("--sim-gpus", type=int, default=None)
    p_probe.add_argument("--sim-mem-mib", type=int, default=None)
    p_probe.add_argument("--sim-arch", default=None)
    p_probe.add_argument("--bin-path", default="")
    p_probe.add_argument("--json", action="store_true")

    p_build = sub.add_parser("build", help="Compile puffer_brotato for cluster GPU arch and verify layout")
    p_build.add_argument("--out", default="puffer_brotato")
    p_build.add_argument("--arch", default="auto")
    p_build.add_argument("--full-opt", action="store_true")
    p_build.add_argument("--ptxas-fast-compile", default="mid")
    p_build.add_argument("--cache-dir", default="")
    p_build.add_argument("--dry-run", action="store_true")

    p_abl = sub.add_parser("ablate", help="Run parallel multi-GPU ablation matrix and rank all trials")
    p_abl.add_argument("--preset", default="v32_reward_sweep", choices=sorted(PRESET_ABLATIONS))
    p_abl.add_argument("--manifest", default="")
    p_abl.add_argument("--config", default=DEFAULT_CLUSTER_CONFIG)
    p_abl.add_argument("--bin-path", default="")
    p_abl.add_argument("--out-dir", default="")
    p_abl.add_argument("--gpu-ids", default="")
    p_abl.add_argument("--gpus-per-trial", type=int, default=1)
    p_abl.add_argument("--throughput-profile", choices=("balanced", "max"), default="balanced")
    p_abl.add_argument("--total-agents", type=int, default=None)
    p_abl.add_argument("--minibatch-size", type=int, default=None)
    p_abl.add_argument("--horizon", type=int, default=None)
    p_abl.add_argument("--snapshot-pool-size", type=int, default=DEFAULT_SNAPSHOT_POOL_SIZE)
    p_abl.add_argument("--snapshot-start-prob", type=float, default=DEFAULT_SNAPSHOT_START_PROB)
    p_abl.add_argument("--total-timesteps", type=int, default=4_000_000_000)
    p_abl.add_argument("--stop-at-steps", type=int, default=None)
    p_abl.add_argument("--poll-interval", type=float, default=2.0)
    p_abl.add_argument("--grace-timeout", type=float, default=180.0)
    p_abl.add_argument("--eval-characters", default="all")
    p_abl.add_argument("--eval-zones", default="0,1,2")
    p_abl.add_argument("--eval-modes", default="argmax")
    p_abl.add_argument("--eval-seeds", type=int, default=4)
    p_abl.add_argument("--eval-danger", type=int, default=6)
    p_abl.add_argument("--eval-batch-size", type=int, default=1024)
    p_abl.add_argument("--skip-eval", action="store_true")
    p_abl.add_argument("--sim-gpus", type=int, default=None)
    p_abl.add_argument("--sim-mem-mib", type=int, default=None)
    p_abl.add_argument("--sim-arch", default=None)
    p_abl.add_argument("--dry-run", action="store_true")

    p_tr = sub.add_parser("train", help="Launch multi-GPU NCCL training, export policy, eval, and bundle")
    p_tr.add_argument("--run-id", default="")
    p_tr.add_argument("--config", default=DEFAULT_CLUSTER_CONFIG)
    p_tr.add_argument("--bin-path", default="")
    p_tr.add_argument("--out-dir", default="")
    p_tr.add_argument("--gpus", type=int, default=None)
    p_tr.add_argument("--gpu-ids", default="")
    p_tr.add_argument("--gpu-offset", type=int, default=0)
    p_tr.add_argument("--throughput-profile", choices=("balanced", "max"), default="balanced")
    p_tr.add_argument("--total-agents", type=int, default=None)
    p_tr.add_argument("--minibatch-size", type=int, default=None)
    p_tr.add_argument("--horizon", type=int, default=None)
    p_tr.add_argument("--snapshot-pool-size", type=int, default=DEFAULT_SNAPSHOT_POOL_SIZE)
    p_tr.add_argument("--snapshot-start-prob", type=float, default=DEFAULT_SNAPSHOT_START_PROB)
    p_tr.add_argument("--total-timesteps", type=int, default=20_000_000_000)
    p_tr.add_argument("--stop-at-steps", type=int, default=None)
    p_tr.add_argument("--resume", default="")
    p_tr.add_argument("--seed", type=int, default=None)
    p_tr.add_argument("--seed-offset", type=int, default=None)
    p_tr.add_argument("--override", action="append", default=[])
    p_tr.add_argument("--poll-interval", type=float, default=2.0)
    p_tr.add_argument("--grace-timeout", type=float, default=180.0)
    p_tr.add_argument("--eval-characters", default="all")
    p_tr.add_argument("--eval-zones", default="0,1,2")
    p_tr.add_argument("--eval-modes", default="argmax,sample")
    p_tr.add_argument("--eval-seeds", type=int, default=8)
    p_tr.add_argument("--eval-danger", type=int, default=6)
    p_tr.add_argument("--eval-batch-size", type=int, default=1024)
    p_tr.add_argument("--bundle-max-bytes", type=int, default=DEFAULT_BUNDLE_MAX_BYTES)
    p_tr.add_argument("--skip-eval", action="store_true")
    p_tr.add_argument("--skip-bundle", action="store_true")
    p_tr.add_argument("--sim-gpus", type=int, default=None)
    p_tr.add_argument("--sim-mem-mib", type=int, default=None)
    p_tr.add_argument("--sim-arch", default=None)
    p_tr.add_argument("--dry-run", action="store_true")

    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    puffer_dir = Path(args.puffer_dir).resolve()

    if args.cmd == "probe":
        bp = Path(args.bin_path).resolve() if args.bin_path else None
        out = probe_cluster(
            puffer_dir=puffer_dir,
            config_path=args.config,
            snapshot_pool_size=args.snapshot_pool_size,
            throughput_profile=args.throughput_profile,
            total_agents_override=args.total_agents,
            minibatch_size_override=args.minibatch_size,
            horizon_override=args.horizon,
            simulated_gpu_count=args.sim_gpus,
            simulated_gpu_mem_mib=args.sim_mem_mib,
            simulated_sm_arch=args.sim_arch,
            bin_path=bp,
        )
        print(json.dumps(out, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "build":
        out = build_puffer_binary(
            puffer_dir=puffer_dir,
            out_name=args.out,
            sm_arch=args.arch,
            full_opt=bool(args.full_opt),
            ptxas_fast_compile=args.ptxas_fast_compile,
            dry_run=bool(args.dry_run),
            cache_dir=Path(args.cache_dir) if args.cache_dir else None,
        )
        print(json.dumps(out, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "ablate":
        return run_ablation(args)

    if args.cmd == "train":
        return run_cluster_train(args)

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
