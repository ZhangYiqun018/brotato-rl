#!/usr/bin/env python3
from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
from typing import Any, Callable, Sequence
import uuid

DEFAULT_SMOKE_TIMESTEPS = 1_000_000_000
DEFAULT_TRAIN_TIMESTEPS = 1_000_000_000_000
CHECKPOINT_SIDECAR_SUFFIXES = ("", ".state", ".meta.json")
_STEP_RE = re.compile(r"(\d+)\.bin$")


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


def compute_stop_budget(
    max_minutes: float,
    margin_minutes: float | None = None,
) -> dict[str, float]:
    max_min = float(max_minutes)
    if max_min < 0:
        raise ValueError(f"max_minutes must be non-negative, got {max_minutes}")
    if max_min == 0.0:
        return {
            "limit_sec": 0.0,
            "margin_sec": 0.0,
            "save_at_sec": 0.0,
            "watchdog_sec": 0.0,
        }

    limit_sec = round(max_min * 60.0, 3)
    if margin_minutes is None:
        auto_margin_min = min(10.0, max(1.0, max_min * 0.05))
        eff_margin_min = min(auto_margin_min, max_min * 0.25)
    else:
        eff_margin_min = float(margin_minutes)
        if eff_margin_min < 0 or eff_margin_min >= max_min:
            raise ValueError(
                f"margin_minutes must be in [0, max_minutes), got margin={margin_minutes}, max={max_minutes}"
            )

    margin_sec = round(eff_margin_min * 60.0, 3)
    save_at_sec = max(0.0, round(limit_sec - margin_sec, 3))
    grace_sec = min(30.0, max(5.0, margin_sec * 0.25)) if margin_sec > 0 else 5.0
    watchdog_sec = round(min(limit_sec, save_at_sec + grace_sec), 3)
    return {
        "limit_sec": limit_sec,
        "margin_sec": margin_sec,
        "save_at_sec": save_at_sec,
        "watchdog_sec": watchdog_sec,
    }


def _is_finalized_ckpt_file(path: Path) -> bool:
    if not path.is_file():
        return False
    name = path.name
    if name.startswith(".") or ".tmp." in name or name.endswith(".tmp"):
        return False
    return True


def _checkpoint_sort_key(ckpt_path: Path) -> tuple[int, str]:
    match = _STEP_RE.search(ckpt_path.name)
    step = int(match.group(1)) if match else -1
    return (step, ckpt_path.name)


def check_checkpoint_triplet(ckpt_path: Path) -> tuple[bool, str]:
    if not _is_finalized_ckpt_file(ckpt_path) or ckpt_path.stat().st_size <= 0:
        return False, f"missing or empty .bin ({ckpt_path.name})"
    state_path = Path(str(ckpt_path) + ".state")
    if not _is_finalized_ckpt_file(state_path) or state_path.stat().st_size <= 0:
        return False, f"missing or empty .state ({state_path.name})"
    meta_path = Path(str(ckpt_path) + ".meta.json")
    if not _is_finalized_ckpt_file(meta_path) or meta_path.stat().st_size <= 0:
        return False, f"missing or empty .meta.json ({meta_path.name})"
    try:
        parsed = json.loads(meta_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        return False, f"corrupt .meta.json ({meta_path.name}): {exc}"
    if not isinstance(parsed, dict):
        return False, f"non-object .meta.json ({meta_path.name})"
    return True, ""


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
            (self.local_log_dir / f"{self.run_id}_chars.csv", self.drive_log_dir / f"{self.run_id}_chars.csv"),
        ]

    def sync_startup_ini(
        self,
        timeout_sec: float,
        wait_sec: float = 30.0,
        poll_sec: float = 0.5,
        stop_event: threading.Event | None = None,
    ) -> SyncResult:
        ini_local = self.local_log_dir / f"{self.run_id}.ini"
        wait_deadline = time.monotonic() + max(0.0, wait_sec)
        while not (ini_local.is_file() and ini_local.stat().st_size > 0):
            if stop_event is not None and stop_event.is_set():
                return SyncResult()
            remaining = wait_deadline - time.monotonic()
            if remaining <= 0:
                return SyncResult(warnings=[f"等待启动配置超时({wait_sec:.1f}s): {ini_local.name}"])
            step = min(poll_sec, remaining)
            if stop_event is not None:
                if stop_event.wait(step):
                    return SyncResult()
            else:
                time.sleep(step)
        return self.sync_to_drive(timeout_sec=timeout_sec, full=False)

    def sync_from_drive(self, pull_latest_ckpt: bool, timeout_sec: float) -> dict[str, Any]:
        self.local_ckpt_dir.mkdir(parents=True, exist_ok=True)
        self.local_log_dir.mkdir(parents=True, exist_ok=True)
        self.drive_ckpt_dir.mkdir(parents=True, exist_ok=True)
        self.drive_log_dir.mkdir(parents=True, exist_ok=True)

        deadline = time.monotonic() + timeout_sec
        pulled_logs: list[str] = []
        pulled_checkpoints: list[str] = []
        skipped_incomplete: list[dict[str, str]] = []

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
            drive_bins = sorted(
                (p for p in drive_files if p.name.endswith(".bin")),
                key=_checkpoint_sort_key,
                reverse=True,
            )
            chosen_bin: Path | None = None
            for cand in drive_bins:
                ok, reason = check_checkpoint_triplet(cand)
                if ok:
                    chosen_bin = cand
                    break
                skipped_incomplete.append({"checkpoint": str(cand), "reason": reason})
            if chosen_bin is not None:
                for suffix in CHECKPOINT_SIDECAR_SUFFIXES:
                    src = Path(str(chosen_bin) + suffix)
                    dst = self.local_ckpt_dir / src.name
                    if dst.is_file() and dst.stat().st_size == src.stat().st_size:
                        continue
                    remaining = deadline - time.monotonic()
                    atomic_copy_with_timeout(src, dst, remaining, self.copy_helper_cmd)
                    pulled_checkpoints.append(src.name)

        return {
            "pulled_logs": pulled_logs,
            "pulled_checkpoints": pulled_checkpoints,
            "skipped_incomplete": skipped_incomplete,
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


def _collect_auto_search_dirs(
    drive_root: Path,
    local_ckpt_dir: Path,
    drive_ckpt_dir: Path | None,
    run_id: str | None,
) -> list[Path]:
    dirs: list[Path] = []
    seen: set[str] = set()

    def _add(p: Path | None) -> None:
        if p is None:
            return
        key = str(p)
        if key not in seen:
            seen.add(key)
            dirs.append(p)

    _add(drive_ckpt_dir)
    if run_id:
        _add(Path(drive_root) / "checkpoints" / "brotato" / run_id)
        _add(Path(drive_root) / "checkpoints" / run_id)
    _add(local_ckpt_dir)
    return dirs


def find_latest_valid_checkpoint(
    puffer_dir: Path,
    search_dirs: Sequence[Path],
    bin_obs_size: int,
    bin_actions: int,
    bin_num_atns: int,
    expected_layout_hash: str,
) -> dict[str, Any]:
    tools_dir = str(Path(__file__).resolve().parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import brotato_train_meta  # type: ignore

    candidates: list[Path] = []
    seen_paths: set[str] = set()
    for d in search_dirs:
        if not d.is_dir():
            continue
        for p in d.iterdir():
            if not _is_finalized_ckpt_file(p) or not p.name.endswith(".bin"):
                continue
            key = str(p.resolve())
            if key in seen_paths:
                continue
            seen_paths.add(key)
            candidates.append(p)

    candidates.sort(key=_checkpoint_sort_key, reverse=True)
    skipped_incomplete: list[dict[str, str]] = []
    skipped_mismatch: list[dict[str, str]] = []

    for ckpt in candidates:
        ok, reason = check_checkpoint_triplet(ckpt)
        if not ok:
            skipped_incomplete.append({"checkpoint": str(ckpt), "reason": reason})
            continue
        try:
            verification = brotato_train_meta.verify_checkpoint(
                puffer_dir=puffer_dir,
                ckpt_path=ckpt,
                bin_obs_size=bin_obs_size,
                bin_actions=bin_actions,
                bin_num_atns=bin_num_atns,
                expected_layout_hash=expected_layout_hash,
                require_state=True,
            )
        except RuntimeError as exc:
            skipped_mismatch.append({"checkpoint": str(ckpt), "reason": str(exc)})
            continue
        return {
            "checkpoint": ckpt,
            "verification": verification,
            "skipped_incomplete": skipped_incomplete,
            "skipped_mismatch": skipped_mismatch,
        }

    return {
        "checkpoint": None,
        "verification": None,
        "skipped_incomplete": skipped_incomplete,
        "skipped_mismatch": skipped_mismatch,
    }


def _stage_checkpoint_triplet(
    source_ckpt: Path,
    dest_dir: Path,
    timeout_sec: float,
    copy_helper_cmd: Sequence[str] | None,
) -> Path:
    dest_dir.mkdir(parents=True, exist_ok=True)
    staged_ckpt = dest_dir / source_ckpt.name
    if staged_ckpt.resolve() == source_ckpt.resolve():
        return staged_ckpt
    deadline = time.monotonic() + timeout_sec
    for suffix in CHECKPOINT_SIDECAR_SUFFIXES:
        src = Path(str(source_ckpt) + suffix)
        dst = Path(str(staged_ckpt) + suffix)
        if dst.is_file() and dst.stat().st_size == src.stat().st_size:
            continue
        remaining = deadline - time.monotonic()
        atomic_copy_with_timeout(src, dst, remaining, copy_helper_cmd)
    return staged_ckpt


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
    resume_mode: str = "auto",
    drive_ckpt_dir: Path | None = None,
    run_id: str | None = None,
) -> dict[str, Any]:
    tools_dir = str(Path(__file__).resolve().parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import brotato_train_meta  # type: ignore

    explicit = resume_from.strip()
    mode_norm = resume_mode.strip() if isinstance(resume_mode, str) else ("auto" if resume_mode else "off")
    mode_lower = mode_norm.lower()
    if not explicit and mode_lower not in ("", "auto", "off", "none", "false", "fresh"):
        explicit = mode_norm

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
        staged_ckpt = _stage_checkpoint_triplet(
            source_ckpt=source_ckpt,
            dest_dir=local_resume_dir,
            timeout_sec=timeout_sec,
            copy_helper_cmd=copy_helper_cmd,
        )
        return {
            "mode": "explicit",
            "source_checkpoint": str(source_ckpt),
            "load_model_path": str(staged_ckpt),
            "resumed_from": str(source_ckpt),
            "skipped_incomplete": [],
            "skipped_mismatch": [],
            "verification": verification,
        }

    if mode_lower in ("off", "none", "false", "fresh"):
        return {
            "mode": "fresh",
            "source_checkpoint": "",
            "load_model_path": "None",
            "resumed_from": "",
            "skipped_incomplete": [],
            "skipped_mismatch": [],
            "verification": None,
        }

    search_dirs = _collect_auto_search_dirs(
        drive_root=drive_root,
        local_ckpt_dir=local_ckpt_dir,
        drive_ckpt_dir=drive_ckpt_dir,
        run_id=run_id,
    )
    found = find_latest_valid_checkpoint(
        puffer_dir=puffer_dir,
        search_dirs=search_dirs,
        bin_obs_size=bin_obs_size,
        bin_actions=bin_actions,
        bin_num_atns=bin_num_atns,
        expected_layout_hash=expected_layout_hash,
    )
    chosen: Path | None = found["checkpoint"]
    if chosen is None:
        if found["skipped_mismatch"]:
            first_bad = found["skipped_mismatch"][0]
            raise RuntimeError(
                f"no compatible checkpoint found in {[str(d) for d in search_dirs]}; "
                f"latest mismatch ({first_bad['checkpoint']}): {first_bad['reason']}"
            )
        return {
            "mode": "fresh",
            "source_checkpoint": "",
            "load_model_path": "None",
            "resumed_from": "",
            "skipped_incomplete": found["skipped_incomplete"],
            "skipped_mismatch": [],
            "verification": None,
        }

    # If chosen checkpoint lives in local_ckpt_dir already, load in place; otherwise stage from Drive.
    if chosen.parent.resolve() == local_ckpt_dir.resolve():
        load_path = chosen
    else:
        load_path = _stage_checkpoint_triplet(
            source_ckpt=chosen,
            dest_dir=local_resume_dir,
            timeout_sec=timeout_sec,
            copy_helper_cmd=copy_helper_cmd,
        )
    return {
        "mode": "auto",
        "source_checkpoint": str(chosen),
        "load_model_path": str(load_path),
        "resumed_from": chosen.name,
        "skipped_incomplete": found["skipped_incomplete"],
        "skipped_mismatch": found["skipped_mismatch"],
        "verification": found["verification"],
    }


class GracefulTrainController:
    def __init__(
        self,
        proc: subprocess.Popen[Any],
        budget: dict[str, float],
        log_fn: Callable[[str], None] | None = None,
    ) -> None:
        self.proc = proc
        self.budget = budget
        self.log_fn = log_fn or (lambda msg: print(msg, flush=True))
        self._lock = threading.Lock()
        self.stop_reason: str | None = None
        self._watchdog_timer: threading.Timer | None = None
        self._prev_handlers: dict[int, Any] = {}

    def request_stop(self, reason: str, sig: int = signal.SIGTERM) -> None:
        with self._lock:
            if self.stop_reason is not None or self.proc.poll() is not None:
                return
            self.stop_reason = reason
        self.log_fn(f"[stop] {reason}，向训练进程发送信号 {sig} 触发保存与退出...")
        try:
            self.proc.send_signal(sig)
        except OSError:
            pass

    def _on_signal(self, signum: int, _frame: Any) -> None:
        self.request_stop(f"收到系统断开/中断信号({signum})", sig=signal.SIGTERM)

    def install(self) -> None:
        if threading.current_thread() is threading.main_thread():
            for sig_name in ("SIGTERM", "SIGHUP", "SIGUSR1"):
                sig = getattr(signal, sig_name, None)
                if sig is None:
                    continue
                try:
                    self._prev_handlers[sig] = signal.getsignal(sig)
                    signal.signal(sig, self._on_signal)
                except (OSError, ValueError):
                    pass

        watchdog_sec = float(self.budget.get("watchdog_sec", 0.0))
        if watchdog_sec > 0.0:
            self._watchdog_timer = threading.Timer(
                watchdog_sec,
                self.request_stop,
                args=(
                    f"剩余时长低于安全阈值(limit={self.budget['limit_sec']:.0f}s, "
                    f"margin={self.budget['margin_sec']:.0f}s)",
                    signal.SIGTERM,
                ),
            )
            self._watchdog_timer.daemon = True
            self._watchdog_timer.start()

    def cleanup(self) -> None:
        if self._watchdog_timer is not None:
            self._watchdog_timer.cancel()
            self._watchdog_timer = None
        if threading.current_thread() is threading.main_thread():
            for sig, prev in self._prev_handlers.items():
                try:
                    signal.signal(sig, prev)
                except (OSError, ValueError):
                    pass
            self._prev_handlers.clear()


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
