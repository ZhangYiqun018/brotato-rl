#!/usr/bin/env python3
from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import os
from pathlib import Path
import shutil
import subprocess
import sys
import threading
import time
from typing import Any, Sequence
import uuid

DEFAULT_SMOKE_TIMESTEPS = 1_000_000_000
DEFAULT_TRAIN_TIMESTEPS = 1_000_000_000_000
CHECKPOINT_SIDECAR_SUFFIXES = ("", ".state", ".meta.json")


def resolve_run_schedule(
    run_mode: str,
    total_timesteps: int | None,
    smoke_minutes: float,
    train_minutes: float,
) -> dict[str, Any]:
    if run_mode == "smoke":
        eff_timesteps = int(total_timesteps) if total_timesteps is not None else DEFAULT_SMOKE_TIMESTEPS
        eff_minutes = float(smoke_minutes)
    elif run_mode == "train":
        eff_timesteps = int(total_timesteps) if total_timesteps is not None else DEFAULT_TRAIN_TIMESTEPS
        eff_minutes = float(train_minutes)
    else:
        raise ValueError(f"invalid run_mode '{run_mode}'; expected smoke|train")

    if eff_timesteps <= 0:
        raise ValueError(f"total_timesteps must be positive, got {eff_timesteps}")
    if eff_minutes < 0:
        raise ValueError(f"max_minutes must be non-negative, got {eff_minutes}")

    return {
        "run_mode": run_mode,
        "total_timesteps": eff_timesteps,
        "max_minutes": eff_minutes,
    }


def _is_finalized_ckpt_file(path: Path) -> bool:
    if not path.is_file():
        return False
    name = path.name
    if name.startswith(".") or ".tmp." in name or name.endswith(".tmp"):
        return False
    return True


def atomic_copy_file(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp_dst = dst.parent / f".{dst.name}.tmp.{os.getpid()}.{uuid.uuid4().hex[:8]}"
    try:
        shutil.copy2(src, tmp_dst)
        os.replace(tmp_dst, dst)
    except BaseException:
        try:
            if tmp_dst.exists():
                tmp_dst.unlink()
        except OSError:
            pass
        raise


def _default_copy_helper_cmd() -> list[str]:
    return [sys.executable, str(Path(__file__).resolve()), "atomic-copy"]


def atomic_copy_with_timeout(
    src: Path,
    dst: Path,
    timeout_sec: float,
    copy_helper_cmd: Sequence[str] | None = None,
) -> None:
    # Run each FUSE copy in a subprocess so a stalled Drive mount can be timed out without leaking blocked threads.
    if timeout_sec <= 0:
        raise subprocess.TimeoutExpired(cmd=list(copy_helper_cmd or _default_copy_helper_cmd()), timeout=0.0)
    base_cmd = list(copy_helper_cmd) if copy_helper_cmd is not None else _default_copy_helper_cmd()
    cmd = [*base_cmd, "--src", str(src), "--dst", str(dst)]
    subprocess.run(cmd, check=True, timeout=timeout_sec, capture_output=True, text=True)


@dataclass
class SyncResult:
    copied_priority: list[str] = field(default_factory=list)
    copied_checkpoints: list[str] = field(default_factory=list)
    skipped_checkpoints: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)
    timed_out: bool = False
    elapsed_sec: float = 0.0


class DriveSyncer:
    def __init__(
        self,
        local_ckpt_dir: Path,
        drive_ckpt_dir: Path,
        local_log_dir: Path,
        drive_log_dir: Path,
        run_id: str,
        copy_helper_cmd: Sequence[str] | None = None,
    ) -> None:
        self.local_ckpt_dir = Path(local_ckpt_dir)
        self.drive_ckpt_dir = Path(drive_ckpt_dir)
        self.local_log_dir = Path(local_log_dir)
        self.drive_log_dir = Path(drive_log_dir)
        self.run_id = run_id
        self.copy_helper_cmd = list(copy_helper_cmd) if copy_helper_cmd is not None else _default_copy_helper_cmd()
        self.synced_ckpt_files: set[str] = set()
        self._lock = threading.Lock()

    def _priority_pairs(self) -> list[tuple[Path, Path]]:
        return [
            (self.local_log_dir / f"{self.run_id}_metrics.csv", self.drive_log_dir / f"{self.run_id}_metrics.csv"),
            (self.local_log_dir / f"{self.run_id}.ini", self.drive_log_dir / f"{self.run_id}.ini"),
        ]

    def sync_from_drive(self, pull_latest_ckpt: bool, timeout_sec: float) -> dict[str, Any]:
        self.local_ckpt_dir.mkdir(parents=True, exist_ok=True)
        self.local_log_dir.mkdir(parents=True, exist_ok=True)
        self.drive_ckpt_dir.mkdir(parents=True, exist_ok=True)
        self.drive_log_dir.mkdir(parents=True, exist_ok=True)

        deadline = time.monotonic() + timeout_sec
        pulled_logs: list[str] = []
        pulled_checkpoints: list[str] = []

        for local_dst, drive_src in self._priority_pairs():
            if not drive_src.is_file():
                continue
            remaining = deadline - time.monotonic()
            atomic_copy_with_timeout(drive_src, local_dst, remaining, self.copy_helper_cmd)
            pulled_logs.append(drive_src.name)

        drive_files = sorted(p for p in self.drive_ckpt_dir.iterdir() if _is_finalized_ckpt_file(p))
        for p in drive_files:
            self.synced_ckpt_files.add(p.name)

        if pull_latest_ckpt:
            drive_bins = [p for p in drive_files if p.name.endswith(".bin")]
            if drive_bins:
                latest_bin = drive_bins[-1]
                for suffix in CHECKPOINT_SIDECAR_SUFFIXES:
                    src = Path(str(latest_bin) + suffix)
                    if not src.is_file():
                        continue
                    dst = self.local_ckpt_dir / src.name
                    if dst.is_file() and dst.stat().st_size == src.stat().st_size:
                        continue
                    remaining = deadline - time.monotonic()
                    atomic_copy_with_timeout(src, dst, remaining, self.copy_helper_cmd)
                    pulled_checkpoints.append(src.name)

        return {
            "pulled_logs": pulled_logs,
            "pulled_checkpoints": pulled_checkpoints,
            "known_drive_ckpt_files": len(self.synced_ckpt_files),
        }

    def sync_to_drive(self, timeout_sec: float, full: bool = False) -> SyncResult:
        t0 = time.monotonic()
        result = SyncResult()
        acquired = (
            self._lock.acquire(timeout=min(timeout_sec * 0.25, 15.0))
            if full
            else self._lock.acquire(blocking=False)
        )
        if not acquired and not full:
            result.warnings.append("上一轮同步仍在进行，跳过本次周期同步")
            result.elapsed_sec = round(time.monotonic() - t0, 3)
            return result
        if not acquired and full:
            result.warnings.append("上一轮周期同步未释放锁，直接执行最终完整同步")

        try:
            deadline = t0 + timeout_sec
            for src, dst in self._priority_pairs():
                if not src.is_file():
                    continue
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    result.timed_out = True
                    result.warnings.append(f"同步超时({timeout_sec:.1f}s)，跳过剩余文件（停在 {src.name}）")
                    return result
                try:
                    atomic_copy_with_timeout(src, dst, remaining, self.copy_helper_cmd)
                    result.copied_priority.append(src.name)
                except subprocess.TimeoutExpired:
                    result.timed_out = True
                    result.warnings.append(f"同步超时({timeout_sec:.1f}s): {src.name}")
                    return result
                except (subprocess.CalledProcessError, OSError) as exc:
                    result.warnings.append(f"同步失败({src.name}): {exc}")

            if not self.local_ckpt_dir.is_dir():
                return result

            local_files = sorted(p for p in self.local_ckpt_dir.iterdir() if _is_finalized_ckpt_file(p))
            drive_sizes: dict[str, int] | None = None
            if full:
                try:
                    self.drive_ckpt_dir.mkdir(parents=True, exist_ok=True)
                    drive_sizes = {
                        p.name: p.stat().st_size
                        for p in self.drive_ckpt_dir.iterdir()
                        if _is_finalized_ckpt_file(p)
                    }
                except OSError as exc:
                    result.warnings.append(f"完整同步扫描 Drive 目录失败，将补传未记录文件: {exc}")
                    drive_sizes = None

            for src in local_files:
                already_synced = src.name in self.synced_ckpt_files
                if full and drive_sizes is not None:
                    if already_synced and drive_sizes.get(src.name) == src.stat().st_size:
                        result.skipped_checkpoints.append(src.name)
                        continue
                elif already_synced:
                    result.skipped_checkpoints.append(src.name)
                    continue

                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    result.timed_out = True
                    result.warnings.append(f"同步超时({timeout_sec:.1f}s)，跳过剩余 checkpoint（停在 {src.name}）")
                    return result
                dst = self.drive_ckpt_dir / src.name
                try:
                    atomic_copy_with_timeout(src, dst, remaining, self.copy_helper_cmd)
                    self.synced_ckpt_files.add(src.name)
                    result.copied_checkpoints.append(src.name)
                except subprocess.TimeoutExpired:
                    result.timed_out = True
                    result.warnings.append(f"同步超时({timeout_sec:.1f}s): {src.name}")
                    return result
                except (subprocess.CalledProcessError, OSError) as exc:
                    result.warnings.append(f"同步失败({src.name}): {exc}")
            return result
        finally:
            result.elapsed_sec = round(time.monotonic() - t0, 3)
            if acquired:
                self._lock.release()


def resolve_resume_path(resume_from: str, drive_root: Path) -> Path:
    raw = resume_from.strip()
    candidate = Path(raw)
    if candidate.is_absolute():
        return candidate
    return Path(drive_root) / candidate


def prepare_resume(
    puffer_dir: Path,
    drive_root: Path,
    local_ckpt_dir: Path,
    local_resume_dir: Path,
    resume_from: str,
    bin_obs_size: int,
    bin_actions: int,
    bin_num_atns: int,
    expected_layout_hash: str,
    timeout_sec: float = 60.0,
    copy_helper_cmd: Sequence[str] | None = None,
) -> dict[str, Any]:
    tools_dir = str(Path(__file__).resolve().parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import brotato_train_meta  # type: ignore

    explicit = resume_from.strip()
    if explicit:
        source_ckpt = resolve_resume_path(explicit, drive_root)
        verification = brotato_train_meta.verify_checkpoint(
            puffer_dir=puffer_dir,
            ckpt_path=source_ckpt,
            bin_obs_size=bin_obs_size,
            bin_actions=bin_actions,
            bin_num_atns=bin_num_atns,
            expected_layout_hash=expected_layout_hash,
            require_state=True,
        )
        local_resume_dir.mkdir(parents=True, exist_ok=True)
        deadline = time.monotonic() + timeout_sec
        staged_ckpt = local_resume_dir / source_ckpt.name
        for suffix in CHECKPOINT_SIDECAR_SUFFIXES:
            src = Path(str(source_ckpt) + suffix)
            dst = Path(str(staged_ckpt) + suffix)
            remaining = deadline - time.monotonic()
            atomic_copy_with_timeout(src, dst, remaining, copy_helper_cmd)
        return {
            "mode": "explicit",
            "source_checkpoint": str(source_ckpt),
            "load_model_path": str(staged_ckpt),
            "resumed_from": str(source_ckpt),
            "verification": verification,
        }

    existing_bins = sorted(local_ckpt_dir.glob("*.bin")) if local_ckpt_dir.is_dir() else []
    if not existing_bins:
        return {
            "mode": "fresh",
            "source_checkpoint": "",
            "load_model_path": "None",
            "resumed_from": "",
            "verification": None,
        }

    latest_ckpt = existing_bins[-1]
    verification = brotato_train_meta.verify_checkpoint(
        puffer_dir=puffer_dir,
        ckpt_path=latest_ckpt,
        bin_obs_size=bin_obs_size,
        bin_actions=bin_actions,
        bin_num_atns=bin_num_atns,
        expected_layout_hash=expected_layout_hash,
        require_state=True,
    )
    return {
        "mode": "auto",
        "source_checkpoint": str(latest_ckpt),
        "load_model_path": str(latest_ckpt),
        "resumed_from": latest_ckpt.name,
        "verification": verification,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Brotato Colab Drive sync and resume utility")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_copy = sub.add_parser("atomic-copy", help="Copy a single file via temp file and atomic replace")
    p_copy.add_argument("--src", required=True)
    p_copy.add_argument("--dst", required=True)

    args = parser.parse_args()
    if args.cmd == "atomic-copy":
        atomic_copy_file(Path(args.src), Path(args.dst))
        return 0
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
