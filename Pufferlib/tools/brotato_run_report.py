#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# dependencies = ["matplotlib"]
# ///
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
from dataclasses import dataclass, field
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from typing import Any

DEFAULT_RCLONE_REMOTE = "gdrive"
DEFAULT_DRIVE_ROOT = "brotato-rl"
DEFAULT_ENV_NAME = "brotato"
DEFAULT_SAMPLE_STEP = 500_000_000
DEFAULT_PLATEAU_WINDOW_STEPS = 500_000_000
DEFAULT_PLATEAU_MIN_WINDOWS = 3
DEFAULT_PLATEAU_REL_TOL = 0.03
DEFAULT_PLATEAU_SPREAD_TOL = 0.15

_STEP_BIN_RE = re.compile(r"(\d+)\.bin$")
_STEP_META_RE = re.compile(r"(\d+)\.bin\.meta\.json$")
_PERF_DIFF_RE = re.compile(r"^(?:env/)?perf_d(\d+)$")
_PERF_CHAR_RE = re.compile(r"^(?:env/)?perf_([a-z0-9_]+)$")
_NON_CHAR_PERF_SUFFIXES = frozenset(
    {
        "wave1",
        "snapshot",
        "p50",
        "p90",
        "max",
        "mean",
        "min",
        "rollout",
        "train",
        "train_misc",
        "train_model",
        "eval_model",
        "eval_env",
        "eval_copy",
    }
)


def default_reports_dir() -> Path:
    if sys.platform.startswith("linux"):
        return Path("/mnt/e/brotato-work/tmp/reports")
    return Path(r"E:\brotato-work\tmp\reports")


def format_steps(steps: float | int | None) -> str:
    if steps is None or not math.isfinite(float(steps)):
        return "-"
    val = float(steps)
    abs_val = abs(val)
    if abs_val >= 1e9:
        return f"{val / 1e9:.2f}B"
    if abs_val >= 1e6:
        return f"{val / 1e6:.2f}M"
    if abs_val >= 1e3:
        return f"{val / 1e3:.1f}K"
    return f"{int(round(val))}"


def format_num(val: float | None, digits: int = 3) -> str:
    if val is None or not math.isfinite(val):
        return "-"
    return f"{val:.{digits}f}"


def format_sci(val: float | None) -> str:
    if val is None or not math.isfinite(val):
        return "-"
    if val == 0.0:
        return "0"
    if abs(val) < 1e-2 or abs(val) >= 1e4:
        return f"{val:.3e}"
    return f"{val:.5f}"


def format_delta(val: float | None, base: float | None, digits: int = 3) -> str:
    if val is None or base is None or not math.isfinite(val) or not math.isfinite(base):
        return "-"
    diff = val - base
    sign = "+" if diff >= 0 else ""
    if abs(base) > 1e-9:
        pct = 100.0 * diff / abs(base)
        return f"{sign}{diff:.{digits}f} ({sign}{pct:.1f}%)"
    return f"{sign}{diff:.{digits}f}"


def _quantile(sorted_vals: list[float], q: float) -> float:
    n = len(sorted_vals)
    if n == 0:
        return math.nan
    if n == 1:
        return sorted_vals[0]
    pos = q * (n - 1)
    lo = int(math.floor(pos))
    hi = min(n - 1, lo + 1)
    frac = pos - lo
    return sorted_vals[lo] + frac * (sorted_vals[hi] - sorted_vals[lo])


def _mean(vals: list[float]) -> float | None:
    if not vals:
        return None
    return sum(vals) / len(vals)


def _rolling_quantiles(vals: list[float], window: int) -> tuple[list[float], list[float], list[float]]:
    n = len(vals)
    if n == 0:
        return [], [], []
    eff_win = max(1, min(window, n))
    p50: list[float] = []
    p90: list[float] = []
    pmax: list[float] = []
    for i in range(n):
        lo = max(0, i - eff_win + 1)
        seg = sorted(vals[lo : i + 1])
        p50.append(_quantile(seg, 0.50))
        p90.append(_quantile(seg, 0.90))
        pmax.append(seg[-1])
    return p50, p90, pmax


def _rolling_mean(vals: list[float], window: int) -> list[float]:
    n = len(vals)
    if n == 0:
        return []
    eff_win = max(1, min(window, n))
    out: list[float] = []
    running = 0.0
    for i, v in enumerate(vals):
        running += v
        if i >= eff_win:
            running -= vals[i - eff_win]
            out.append(running / eff_win)
        else:
            out.append(running / (i + 1))
    return out


def _cosine_annealing(base: float, min_v: float, t: float, total: float) -> float:
    # Mirrors src/pufferl.cu:1501-1514 cosine_annealing.
    if total <= 0.0:
        return base
    u = max(0.0, min(1.0, t / total))
    return min_v + 0.5 * (base - min_v) * (1.0 + math.cos(math.pi * u))


def parse_ini_text(text: str) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    current = ""
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1].strip()
            sections.setdefault(current, {})
            continue
        if "=" not in line:
            continue
        key, val = line.split("=", 1)
        key = key.strip()
        val = val.strip()
        if current != "metrics":
            for marker in (" ;", "\t;", " #", "\t#"):
                idx = val.find(marker)
                if idx >= 0:
                    val = val[:idx].strip()
        if len(val) >= 2 and ((val[0] == "'" and val[-1] == "'") or (val[0] == '"' and val[-1] == '"')):
            val = val[1:-1]
        sections.setdefault(current, {})[key] = val
    return sections


def _ini_str(ini: dict[str, dict[str, str]], section: str, key: str) -> str | None:
    sec = ini.get(section)
    if not sec or key not in sec:
        return None
    val = sec[key].strip()
    if not val or val.lower() == "none":
        return None
    return val


def _ini_float(ini: dict[str, dict[str, str]], section: str, key: str) -> float | None:
    raw = _ini_str(ini, section, key)
    if raw is None:
        return None
    try:
        val = float(raw.replace("_", ""))
    except ValueError:
        return None
    return val if math.isfinite(val) else None


def _ini_int(ini: dict[str, dict[str, str]], section: str, key: str) -> int | None:
    val = _ini_float(ini, section, key)
    if val is None:
        return None
    return int(round(val))


def _resolve_rclone_bin(requested: str) -> str:
    if requested != "rclone":
        return requested
    found = shutil.which("rclone")
    if found:
        return found
    local_bin = Path.home() / ".local" / "bin" / "rclone"
    if local_bin.is_file():
        return str(local_bin)
    return requested


def _rclone_spec(remote: str, drive_root: str, rel_path: str) -> str:
    clean_root = drive_root.strip("/")
    clean_rel = rel_path.strip("/")
    if clean_root and clean_rel:
        joined = f"{clean_root}/{clean_rel}"
    else:
        joined = clean_root or clean_rel
    return f"{remote}:{joined}"


class RunStorage:
    def __init__(
        self,
        source: str,
        remote: str,
        drive_root: str,
        env_name: str,
        rclone_bin: str,
    ) -> None:
        if source not in ("rclone", "local"):
            raise ValueError(f"unsupported source '{source}'; expected rclone|local")
        self.source = source
        self.remote = remote
        self.drive_root = drive_root
        self.env_name = env_name
        self.rclone_bin = _resolve_rclone_bin(rclone_bin)

    def _run_rclone(self, args: list[str]) -> subprocess.CompletedProcess[str]:
        try:
            return subprocess.run(
                [self.rclone_bin, *args],
                capture_output=True,
                text=True,
                check=False,
            )
        except FileNotFoundError as exc:
            raise RuntimeError(
                f"rclone binary not found: {self.rclone_bin} "
                f"(install rclone and configure remote '{self.remote}')"
            ) from exc

    def list_dir(self, rel_path: str, dirs_only: bool = False) -> list[str]:
        if self.source == "local":
            target = Path(self.drive_root) / rel_path
            if not target.is_dir():
                return []
            out: list[str] = []
            for p in sorted(target.iterdir()):
                if dirs_only and not p.is_dir():
                    continue
                out.append(p.name + ("/" if p.is_dir() else ""))
            return out

        spec = _rclone_spec(self.remote, self.drive_root, rel_path)
        cmd = ["lsf"]
        if dirs_only:
            cmd.append("--dirs-only")
        cmd.append(spec)
        res = self._run_rclone(cmd)
        if res.returncode != 0:
            err = res.stderr.strip().lower()
            if "directory not found" in err or "object not found" in err or "not found" in err:
                return []
            raise RuntimeError(f"rclone lsf failed for {spec}: {res.stderr.strip()}")
        return sorted(line.strip() for line in res.stdout.splitlines() if line.strip())

    def read_text(self, rel_path: str) -> str | None:
        if self.source == "local":
            target = Path(self.drive_root) / rel_path
            if not target.is_file():
                return None
            return target.read_text(encoding="utf-8", errors="replace")

        spec = _rclone_spec(self.remote, self.drive_root, rel_path)
        res = self._run_rclone(["cat", spec])
        if res.returncode != 0:
            err = res.stderr.strip().lower()
            if "not found" in err or "failed to open" in err:
                return None
            raise RuntimeError(f"rclone cat failed for {spec}: {res.stderr.strip()}")
        return res.stdout

    def fetch_file(self, rel_path: str, dest_path: Path, refresh: bool = True) -> Path | None:
        if not refresh and dest_path.is_file() and dest_path.stat().st_size > 0:
            return dest_path
        dest_path.parent.mkdir(parents=True, exist_ok=True)
        if self.source == "local":
            src = Path(self.drive_root) / rel_path
            if not src.is_file():
                return None
            shutil.copy2(src, dest_path)
            return dest_path

        spec = _rclone_spec(self.remote, self.drive_root, rel_path)
        res = self._run_rclone(["copyto", spec, str(dest_path)])
        if res.returncode != 0:
            dest_path.unlink(missing_ok=True)
            err = res.stderr.strip().lower()
            if "not found" in err or "doesn't exist" in err:
                return None
            raise RuntimeError(f"rclone copyto failed for {spec}: {res.stderr.strip()}")
        return dest_path if dest_path.is_file() else None


@dataclass
class RunLocation:
    run_id: str
    csv_rel: str | None = None
    chars_rel: str | None = None
    ini_rel: str | None = None
    ckpt_dir_rel: str | None = None
    eval_dir_rel: str | None = None


def _eval_step_sort_key(step: str) -> tuple[int, str]:
    clean = step.strip().rstrip("/")
    if clean.isdigit():
        return (int(clean), clean)
    return (-1, clean)


def list_eval_steps(storage: RunStorage, run_id: str) -> list[str]:
    entries = storage.list_dir(f"evals/{run_id}", dirs_only=True)
    steps = [e.rstrip("/") for e in entries if e.rstrip("/") and not e.startswith(".")]
    steps.sort(key=_eval_step_sort_key)
    return steps


def fetch_eval_table(
    storage: RunStorage,
    run_id: str,
    step: str = "latest",
    cache_dir: Path | None = None,
    refresh: bool = True,
) -> dict[str, Any] | None:
    steps = list_eval_steps(storage, run_id)
    eff_step = step.strip() if step else "latest"
    if eff_step == "latest":
        latest_text = storage.read_text(f"evals/{run_id}/latest.json")
        if latest_text:
            try:
                latest_doc = json.loads(latest_text)
                if isinstance(latest_doc, dict) and latest_doc.get("step"):
                    eff_step = str(latest_doc["step"])
            except json.JSONDecodeError:
                pass
        if eff_step == "latest":
            if not steps:
                return None
            eff_step = steps[-1]

    rel_json = f"evals/{run_id}/{eff_step}/eval_table.json"
    raw_text: str | None = None
    cached_json: Path | None = None
    if cache_dir is not None:
        cached_json = cache_dir / eff_step / "eval_table.json"
        fetched = storage.fetch_file(rel_json, cached_json, refresh=refresh)
        if fetched is not None and fetched.is_file():
            raw_text = fetched.read_text(encoding="utf-8", errors="replace")
    else:
        raw_text = storage.read_text(rel_json)

    if not raw_text:
        return None
    try:
        data = json.loads(raw_text)
    except json.JSONDecodeError as exc:
        raise RuntimeError(f"invalid eval_table.json at {rel_json}: {exc}") from exc
    if not isinstance(data, dict):
        raise RuntimeError(f"eval_table.json must be a JSON object: {rel_json}")

    if eff_step not in steps:
        steps = sorted([*steps, eff_step], key=_eval_step_sort_key)

    return {
        "run_id": run_id,
        "step": eff_step,
        "available_steps": steps,
        "rel_path": rel_json,
        "cached_path": str(cached_json) if (cached_json and cached_json.is_file()) else None,
        "data": data,
    }


def format_eval_markdown(
    eval_info: dict[str, Any],
    top_n: int | None = None,
    sort_by: str | None = None,
    heading_level: int = 1,
) -> str:
    data = eval_info["data"]
    ckpt = data.get("checkpoint") or {}
    cfg = data.get("config") or {}
    overall = data.get("overall") or {}
    timing = data.get("timing") or {}
    summary = list(data.get("summary") or [])

    if sort_by:
        if sort_by == "character_name":
            summary.sort(key=lambda r: str(r.get("character_name", "")))
        else:
            summary.sort(
                key=lambda r: (r.get(sort_by) is not None, float(r.get(sort_by) or -1e9)),
                reverse=True,
            )
    shown = summary[:top_n] if (top_n is not None and top_n > 0) else summary

    h_main = "#" * heading_level
    h_sub = "#" * (heading_level + 1)
    lines: list[str] = []
    if heading_level == 1:
        lines.append(f"{h_main} GPU 批量评估表：{eval_info['run_id']} (step {eval_info['step']})")
        lines.append("")

    seeds = cfg.get("seeds") or []
    lines.append(
        f"- 评估步数：`{eval_info['step']}`（可用步数：{', '.join(eval_info['available_steps'])}），"
        f"后端：`{data.get('backend', '-')}`，评估时间：`{data.get('evaluated_at', '-')}`"
    )
    lines.append(
        f"- 规则：危险 {cfg.get('danger', '-')}, {'无尽' if cfg.get('endless', True) else '战役'}, "
        f"起始波次 {cfg.get('start_wave', 1)}（局面池关闭，课程关闭），"
        f"动作模式 `{cfg.get('action_mode', '-')}`，战斗动作重复 {cfg.get('action_repeat', 1)} 帧，每角色 {len(seeds)} 局"
    )
    if ckpt:
        lh = str(ckpt.get("layout_hash") or "-")
        lines.append(
            f"- Checkpoint：`{ckpt.get('name', '-')}`，obs/act={ckpt.get('obs_size', '-')}/{ckpt.get('actions', '-')}, "
            f"layout_hash=`{lh[:12] if len(lh) > 12 else lh}`"
        )
    if timing:
        lines.append(
            f"- 耗时：{format_num(timing.get('wall_s'), 2)} s，"
            f"总步数：{format_steps(timing.get('total_steps'))}，"
            f"{format_steps(timing.get('steps_per_second'))} 决策步/秒，{format_steps(timing.get('frames_per_second'))} 游戏帧/秒"
        )
    lines.append(
        f"- 汇总：角色数={overall.get('characters', len(summary))}，"
        f"有效局数={overall.get('episodes_usable', '-')}/{overall.get('episodes_total', '-')}，"
        f"宏平均到达波次={format_num(overall.get('macro_mean_wave'), 2)}，"
        f"中位={format_num(overall.get('pooled_median_wave'), 2)}，"
        f"p90={format_num(overall.get('pooled_p90_wave'), 2)}，"
        f"最大={format_num(overall.get('max_wave'), 0)}，"
        f"平均存活={format_num(overall.get('macro_mean_survival_s'), 2)} s"
    )
    lines.append("")

    if heading_level == 1:
        lines.append(f"{h_sub} 按角色结果" + (f"（前 {len(shown)}/{len(summary)} 个）" if len(shown) < len(summary) else ""))
        lines.append("")

    lines.append("| 角色 | 起始武器 | 有效/总局 | 平均波次 | 中位波次 | p90 波次 | 最大波次 | 平均存活(s) | 通关率 | 平均击杀 |")
    lines.append("| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for row in shown:
        wr = row.get("win_rate")
        wr_str = f"{float(wr) * 100.0:.1f}%" if isinstance(wr, (int, float)) and math.isfinite(float(wr)) else "-"
        lines.append(
            f"| {row.get('character_name', '-')} | {row.get('weapon_id') or 'none'} | "
            f"{row.get('episodes_usable', '-')}/{row.get('episodes_total', '-')} | "
            f"{format_num(row.get('mean_wave'), 2)} | {format_num(row.get('median_wave'), 2)} | "
            f"{format_num(row.get('p90_wave'), 2)} | {format_num(row.get('max_wave'), 0)} | "
            f"{format_num(row.get('mean_survival_s'), 2)} | {wr_str} | {format_num(row.get('mean_kills'), 1)} |"
        )
    lines.append("")
    return "\n".join(lines)


def discover_run_locations(storage: RunStorage) -> dict[str, RunLocation]:
    runs: dict[str, RunLocation] = {}

    def _ensure(run_id: str) -> RunLocation:
        loc = runs.get(run_id)
        if loc is None:
            loc = RunLocation(run_id=run_id)
            runs[run_id] = loc
        return loc

    # Primary logs/<env_name>/ then flat logs/ fallback.
    for log_prefix in (f"logs/{storage.env_name}", "logs"):
        entries = storage.list_dir(log_prefix, dirs_only=False)
        for name in entries:
            if name.endswith("/"):
                continue
            if name.endswith("_metrics.csv"):
                run_id = name[: -len("_metrics.csv")]
                loc = _ensure(run_id)
                if loc.csv_rel is None:
                    loc.csv_rel = f"{log_prefix}/{name}"
            elif name.endswith(".ini"):
                run_id = name[: -len(".ini")]
                loc = _ensure(run_id)
                if loc.ini_rel is None:
                    loc.ini_rel = f"{log_prefix}/{name}"

    # Primary checkpoints/<env_name>/<run_id>/ then flat checkpoints/<run_id>/ fallback.
    for ckpt_prefix in (f"checkpoints/{storage.env_name}", "checkpoints"):
        dirs = storage.list_dir(ckpt_prefix, dirs_only=True)
        for raw_name in dirs:
            name = raw_name.rstrip("/")
            if ckpt_prefix == "checkpoints" and name == storage.env_name:
                continue
            loc = _ensure(name)
            if loc.ckpt_dir_rel is None:
                loc.ckpt_dir_rel = f"{ckpt_prefix}/{name}"

    for raw_name in storage.list_dir("evals", dirs_only=True):
        name = raw_name.rstrip("/")
        if not name or name.startswith("."):
            continue
        loc = _ensure(name)
        if loc.eval_dir_rel is None:
            loc.eval_dir_rel = f"evals/{name}"

    return dict(sorted(runs.items()))


def resolve_run_location(storage: RunStorage, run_id: str) -> RunLocation:
    loc = RunLocation(run_id=run_id)
    for log_prefix in (f"logs/{storage.env_name}", "logs"):
        entries = set(storage.list_dir(log_prefix, dirs_only=False))
        chars_name = f"{run_id}_chars.csv"
        if loc.chars_rel is None and chars_name in entries:
            loc.chars_rel = f"{log_prefix}/{chars_name}"
        csv_name = f"{run_id}_metrics.csv"
        ini_name = f"{run_id}.ini"
        if loc.csv_rel is None and csv_name in entries:
            loc.csv_rel = f"{log_prefix}/{csv_name}"
        if loc.ini_rel is None and ini_name in entries:
            loc.ini_rel = f"{log_prefix}/{ini_name}"
    for ckpt_prefix in (f"checkpoints/{storage.env_name}", "checkpoints"):
        dirs = {d.rstrip("/") for d in storage.list_dir(ckpt_prefix, dirs_only=True)}
        if run_id in dirs:
            loc.ckpt_dir_rel = f"{ckpt_prefix}/{run_id}"
            break
    eval_dirs = {d.rstrip("/") for d in storage.list_dir("evals", dirs_only=True)}
    if run_id in eval_dirs:
        loc.eval_dir_rel = f"evals/{run_id}"
    return loc


def _scan_checkpoint_entries(entries: list[str]) -> tuple[list[tuple[int, str]], list[tuple[int, str]]]:
    bins: list[tuple[int, str]] = []
    metas: list[tuple[int, str]] = []
    for name in entries:
        if name.endswith("/") or name.startswith(".") or ".tmp." in name or name.endswith(".tmp"):
            continue
        m_bin = _STEP_BIN_RE.search(name)
        if m_bin:
            bins.append((int(m_bin.group(1)), name))
            continue
        m_meta = _STEP_META_RE.search(name)
        if m_meta:
            metas.append((int(m_meta.group(1)), name))
    bins.sort(key=lambda x: (x[0], x[1]))
    metas.sort(key=lambda x: (x[0], x[1]))
    return bins, metas


def extract_config_summary(
    ini: dict[str, dict[str, str]] | None,
    meta: dict[str, Any] | None,
) -> dict[str, Any]:
    ini = ini or {}
    meta = meta or {}

    chars_multi = _ini_str(ini, "env", "characters")
    char_single = _ini_str(ini, "env", "character") or (str(meta["character"]) if meta.get("character") else None)
    character = chars_multi or char_single or "-"

    wpn_multi = _ini_str(ini, "env", "starting_weapons")
    wpn_single = _ini_str(ini, "env", "starting_weapon") or (
        str(meta["starting_weapon"]) if meta.get("starting_weapon") else None
    )
    starting_weapon = wpn_multi or wpn_single or "-"

    diffs_multi = _ini_str(ini, "env", "difficulties")
    diff_single = _ini_int(ini, "env", "difficulty")
    if diff_single is None and meta.get("difficulty") is not None:
        diff_single = int(meta["difficulty"])
    difficulty = diffs_multi if diffs_multi else (f"D{diff_single}" if diff_single is not None else "-")

    endless = _ini_int(ini, "env", "endless")
    if endless is None and meta.get("endless") is not None:
        endless = int(meta["endless"])

    total_agents = _ini_int(ini, "vec", "total_agents")
    if total_agents is None and meta.get("rng_total_agents") is not None:
        total_agents = int(meta["rng_total_agents"])

    horizon = _ini_int(ini, "train", "horizon")
    minibatch_size = _ini_int(ini, "train", "minibatch_size")
    total_timesteps = _ini_int(ini, "train", "total_timesteps")
    gpus = _ini_int(ini, "train", "gpus") or 1

    rw_scale = _ini_float(ini, "env", "rw_scale")
    rw_decay = _ini_int(ini, "env", "rw_decay_steps")
    if rw_decay is None and meta.get("rw_decay_steps") is not None:
        rw_decay = int(meta["rw_decay_steps"])
    if rw_scale is not None:
        rw_desc = f"{rw_scale:g}"
        if rw_decay and rw_decay > 0:
            rw_desc += f"(decay={format_steps(rw_decay)})"
    else:
        rw_desc = "-"

    snap_size = _ini_int(ini, "env", "snapshot_pool_size")
    if snap_size is None:
        snapshot_desc = "-"
    elif snap_size <= 0:
        snapshot_desc = "off"
    else:
        snap_min = _ini_int(ini, "env", "snapshot_min_wave")
        snap_max = _ini_int(ini, "env", "snapshot_max_wave")
        snap_prob = _ini_float(ini, "env", "snapshot_start_prob")
        parts = [f"sz={snap_size}"]
        if snap_min is not None:
            parts.append(f"w>={snap_min}")
        if snap_max is not None and snap_max > 0:
            parts.append(f"w<={snap_max}")
        if snap_prob is not None:
            parts.append(f"p={snap_prob:g}")
        snapshot_desc = ",".join(parts)

    curr_mode = _ini_str(ini, "env", "curriculum")
    if curr_mode is None:
        curriculum_desc = "-"
    elif curr_mode.lower() == "off":
        curriculum_desc = "off"
    else:
        c_start = _ini_int(ini, "env", "curriculum_start")
        c_wave = _ini_float(ini, "env", "curriculum_promote_wave")
        parts = [curr_mode]
        if c_start is not None:
            parts.append(f"s={c_start}")
        if c_wave is not None:
            parts.append(f"w={c_wave:g}")
        curriculum_desc = ",".join(parts)

    base_commit = (
        str(meta["base_commit"])
        if meta.get("base_commit")
        else (_ini_str(ini, "base", "git_commit") or "-")
    )
    layout_hash = (
        str(meta["layout_hash"])
        if meta.get("layout_hash")
        else (_ini_str(ini, "base", "layout_hash") or "-")
    )

    obs_size = int(meta["obs_size"]) if meta.get("obs_size") is not None else None
    actions = int(meta["actions"]) if meta.get("actions") is not None else None
    hidden_size = _ini_int(ini, "policy", "hidden_size") or (
        int(meta["hidden_size"]) if meta.get("hidden_size") is not None else None
    )
    num_layers = _ini_int(ini, "policy", "num_layers") or (
        int(meta["num_layers"]) if meta.get("num_layers") is not None else None
    )

    return {
        "base_commit": base_commit,
        "layout_hash": layout_hash,
        "obs_size": obs_size,
        "actions": actions,
        "hidden_size": hidden_size,
        "num_layers": num_layers,
        "character": character,
        "starting_weapon": starting_weapon,
        "difficulty": difficulty,
        "endless": endless,
        "total_agents": total_agents,
        "horizon": horizon,
        "action_repeat": _ini_int(ini, "env", "action_repeat") or int(meta.get("action_repeat", 1)),
        "minibatch_size": minibatch_size,
        "total_timesteps": total_timesteps,
        "gpus": gpus,
        "rw_scale": rw_scale,
        "rw_decay_steps": rw_decay,
        "rw_desc": rw_desc,
        "snapshot_pool": snapshot_desc,
        "curriculum": curriculum_desc,
        "learning_rate": _ini_float(ini, "train", "learning_rate"),
        "anneal_lr": _ini_int(ini, "train", "anneal_lr"),
        "min_lr_ratio": _ini_float(ini, "train", "min_lr_ratio"),
        "ent_coef": _ini_float(ini, "train", "ent_coef"),
        "anneal_ent_coef": _ini_int(ini, "train", "anneal_ent_coef"),
        "min_ent_coef_ratio": _ini_float(ini, "train", "min_ent_coef_ratio"),
    }


def _last_csv_step(csv_text: str) -> int | None:
    lines = [ln.strip() for ln in csv_text.splitlines() if ln.strip() and not ln.strip().startswith("#")]
    if len(lines) < 2:
        return None
    header = [h.strip() for h in lines[0].split(",")]
    step_idx = -1
    for col in ("agent_steps", "steps", "global_step"):
        if col in header:
            step_idx = header.index(col)
            break
    if step_idx < 0:
        return None
    for row_line in reversed(lines[1:]):
        parts = row_line.split(",")
        if step_idx < len(parts):
            try:
                val = float(parts[step_idx].strip())
                if math.isfinite(val):
                    return int(round(val))
            except ValueError:
                continue
    return None


def inspect_run_for_list(storage: RunStorage, loc: RunLocation) -> dict[str, Any]:
    latest_ckpt: str | None = None
    ckpt_count = 0
    ckpt_step: int | None = None
    latest_meta: dict[str, Any] | None = None

    if loc.ckpt_dir_rel:
        entries = storage.list_dir(loc.ckpt_dir_rel, dirs_only=False)
        bins, metas = _scan_checkpoint_entries(entries)
        ckpt_count = len(bins)
        if bins:
            ckpt_step, latest_ckpt = bins[-1]
        if metas:
            meta_text = storage.read_text(f"{loc.ckpt_dir_rel}/{metas[-1][1]}")
            if meta_text:
                try:
                    parsed = json.loads(meta_text)
                    if isinstance(parsed, dict):
                        latest_meta = parsed
                except json.JSONDecodeError:
                    latest_meta = None

    ini_data: dict[str, dict[str, str]] | None = None
    if loc.ini_rel:
        ini_text = storage.read_text(loc.ini_rel)
        if ini_text:
            ini_data = parse_ini_text(ini_text)

    cfg = extract_config_summary(ini_data, latest_meta)

    steps: int | None = None
    if latest_meta and latest_meta.get("global_step") is not None:
        steps = int(latest_meta["global_step"])
    elif ckpt_step is not None:
        steps = ckpt_step

    if steps is None and loc.csv_rel:
        csv_text = storage.read_text(loc.csv_rel)
        if csv_text:
            steps = _last_csv_step(csv_text)

    if steps is None and ini_data and "metrics" in ini_data:
        raw_steps = ini_data["metrics"].get("agent_steps", "")
        nums = [s.strip() for s in raw_steps.split(",") if s.strip()]
        if nums:
            try:
                steps = int(round(float(nums[-1])))
            except ValueError:
                pass

    eval_steps = list_eval_steps(storage, loc.run_id) if loc.eval_dir_rel else []

    return {
        "run_id": loc.run_id,
        "steps": steps,
        "latest_checkpoint": latest_ckpt or "-",
        "checkpoint_count": ckpt_count,
        "has_metrics": loc.csv_rel is not None,
        "has_ini": loc.ini_rel is not None,
        "has_checkpoints": ckpt_count > 0,
        "has_evals": len(eval_steps) > 0,
        "eval_count": len(eval_steps),
        "latest_eval_step": eval_steps[-1] if eval_steps else None,
        "base_commit": cfg["base_commit"],
        "layout_hash": cfg["layout_hash"],
        "obs_size": cfg["obs_size"],
        "actions": cfg["actions"],
        "character": cfg["character"],
        "difficulty": cfg["difficulty"],
        "total_agents": cfg["total_agents"],
        "action_repeat": cfg["action_repeat"],
        "rw_scale": cfg["rw_desc"],
        "snapshot_pool": cfg["snapshot_pool"],
        "curriculum": cfg["curriculum"],
    }


def list_runs(storage: RunStorage, max_workers: int = 4) -> list[dict[str, Any]]:
    locations = discover_run_locations(storage)
    if not locations:
        return []
    loc_list = list(locations.values())
    if storage.source == "local" or max_workers <= 1:
        return [inspect_run_for_list(storage, loc) for loc in loc_list]
    with ThreadPoolExecutor(max_workers=min(max_workers, len(loc_list))) as pool:
        return list(pool.map(lambda loc: inspect_run_for_list(storage, loc), loc_list))


def format_list_markdown(rows: list[dict[str, Any]]) -> str:
    headers = [
        "run_id",
        "步数",
        "最新 checkpoint",
        "base_commit",
        "layout_hash",
        "obs/act",
        "角色",
        "危险等级",
        "total_agents",
        "action_repeat",
        "rw_scale",
        "局面池",
        "课程",
        "产物",
    ]
    lines = [
        "| " + " | ".join(headers) + " |",
        "| " + " | ".join(["---"] * len(headers)) + " |",
    ]
    for r in rows:
        commit_short = r["base_commit"][:7] if r["base_commit"] != "-" else "-"
        hash_short = r["layout_hash"][:12] if r["layout_hash"] != "-" else "-"
        obs_act = (
            f"{r['obs_size']}/{r['actions']}"
            if r["obs_size"] is not None and r["actions"] is not None
            else "-"
        )
        artifacts = []
        if r["has_metrics"]:
            artifacts.append("csv")
        if r["has_ini"]:
            artifacts.append("ini")
        if r["has_checkpoints"]:
            artifacts.append(f"ckpt({r['checkpoint_count']})")
        if r.get("has_evals"):
            artifacts.append(f"eval({r['eval_count']})")
        vals = [
            str(r["run_id"]),
            format_steps(r["steps"]),
            str(r["latest_checkpoint"]),
            commit_short,
            hash_short,
            obs_act,
            str(r["character"]),
            str(r["difficulty"]),
            str(r["total_agents"]) if r["total_agents"] is not None else "-",
            str(r["action_repeat"]),
            str(r["rw_scale"]),
            str(r["snapshot_pool"]),
            str(r["curriculum"]),
            ",".join(artifacts) if artifacts else "-",
        ]
        lines.append("| " + " | ".join(vals) + " |")
    return "\n".join(lines)


@dataclass
class Series:
    steps: list[float] = field(default_factory=list)
    values: list[float] = field(default_factory=list)
    source: str = "missing"


@dataclass
class ParsedMetrics:
    row_count: int
    start_step: float | None
    end_step: float | None
    step_monotonic: bool
    step_drop_count: int
    nan_or_inf_count: int
    uptime_sec: float | None
    vram_peak_gb: float | None
    vram_total_gb: float | None
    resume_points: list[dict[str, Any]]
    columns: list[str]
    episode_return: Series
    perf: Series
    perf_p50_explicit: Series
    perf_p90_explicit: Series
    perf_max_explicit: Series
    sps: Series
    sps_frames: Series
    length_decisions: Series
    length_frames: Series
    lr: Series
    ent_coef: Series
    perf_wave1: Series
    perf_snapshot: Series
    episode_return_wave1: Series
    episode_return_snapshot: Series
    snapshot_starts: Series
    start_wave_mean: Series
    shop_actions: Series
    shop_budget_hit_rate: Series
    rw_clamp_loss: Series
    rw_clamp_frac: Series
    reward_breakdown: dict[str, Series]
    perf_difficulties: dict[str, Series]
    perf_characters: dict[str, Series]


_REWARD_BREAKDOWN_KEYS = (
    "rew_kill",
    "rew_wave",
    "rew_death",
    "rew_buy",
    "rew_upgrade",
    "rew_shaping",
    "rew_gold",
)


def _pick_col(fieldnames: list[str], candidates: tuple[str, ...]) -> str | None:
    for name in candidates:
        if name in fieldnames:
            return name
    return None


def _try_float(raw: str | None) -> tuple[float | None, bool]:
    if raw is None:
        return None, False
    s = raw.strip()
    if not s:
        return None, False
    try:
        v = float(s)
    except ValueError:
        return None, True
    if not math.isfinite(v):
        return None, True
    return v, False


def _parse_ini_metric_series(
    ini: dict[str, dict[str, str]] | None,
    key: str,
) -> Series:
    if not ini or "metrics" not in ini:
        return Series()
    metrics_sec = ini["metrics"]
    if "agent_steps" not in metrics_sec or key not in metrics_sec:
        return Series()
    raw_steps = [s.strip() for s in metrics_sec["agent_steps"].split(",") if s.strip()]
    raw_vals = [s.strip() for s in metrics_sec[key].split(",") if s.strip()]
    n = min(len(raw_steps), len(raw_vals))
    steps: list[float] = []
    vals: list[float] = []
    for i in range(n):
        s_val, s_bad = _try_float(raw_steps[i])
        v_val, v_bad = _try_float(raw_vals[i])
        if s_bad or v_bad or s_val is None or v_val is None:
            continue
        steps.append(s_val)
        vals.append(v_val)
    if not steps:
        return Series()
    return Series(steps=steps, values=vals, source="ini_metrics")


def parse_metrics_csv(
    csv_path: Path,
    ini: dict[str, dict[str, str]] | None,
    ckpt_metas: list[dict[str, Any]],
) -> ParsedMetrics:
    data_lines: list[str] = []
    resume_points: list[dict[str, Any]] = []
    with csv_path.open("r", encoding="utf-8", errors="replace", newline="") as f:
        for line_no, raw_line in enumerate(f, start=1):
            stripped = raw_line.strip()
            if not stripped:
                continue
            if stripped.startswith("#"):
                body = stripped.lstrip("#").strip()
                if body.startswith("resume"):
                    entry: dict[str, Any] = {"line": line_no, "raw": stripped}
                    for part in body.split(",")[1:]:
                        if "=" not in part:
                            continue
                        k, v = part.split("=", 1)
                        k = k.strip()
                        v = v.strip()
                        if k in ("agent_steps", "epoch"):
                            try:
                                entry[k] = int(v)
                            except ValueError:
                                entry[k] = v
                        else:
                            entry[k] = v
                    resume_points.append(entry)
                continue
            data_lines.append(raw_line)

    reader = csv.DictReader(data_lines)
    fieldnames = [c.strip() for c in (reader.fieldnames or []) if c]
    rows = list(reader)

    col_step = _pick_col(fieldnames, ("agent_steps", "steps", "global_step"))
    col_epoch = _pick_col(fieldnames, ("epoch",))
    col_uptime = _pick_col(fieldnames, ("uptime", "elapsed_sec"))
    col_sps = _pick_col(fieldnames, ("sps_decisions", "SPS_decisions", "sps", "SPS"))
    col_fps = _pick_col(fieldnames, ("sps_frames", "SPS_frames"))
    col_decisions = _pick_col(fieldnames, ("episode_length_decisions", "env/episode_length_decisions"))
    col_frames = _pick_col(fieldnames, ("episode_length_frames", "env/episode_length_frames", "episode_length", "env/episode_length"))
    col_env_n = _pick_col(fieldnames, ("env_n", "env/n"))
    col_perf = _pick_col(fieldnames, ("perf", "env/perf"))
    col_perf_p50 = _pick_col(fieldnames, ("perf_p50", "env/perf_p50"))
    col_perf_p90 = _pick_col(fieldnames, ("perf_p90", "env/perf_p90"))
    col_perf_max = _pick_col(fieldnames, ("perf_max", "env/perf_max"))
    col_ret = _pick_col(fieldnames, ("episode_return", "env/episode_return"))
    col_lr = _pick_col(fieldnames, ("lr", "learning_rate", "train/lr"))
    col_ent = _pick_col(fieldnames, ("ent_coef", "entropy_coef", "train/ent_coef"))
    col_vram = _pick_col(fieldnames, ("vram_used_gb", "util/vram_used_gb"))
    col_vram_total = _pick_col(fieldnames, ("vram_total_gb", "util/vram_total_gb"))
    col_wave1 = _pick_col(fieldnames, ("env/perf_wave1", "perf_wave1"))
    col_snap = _pick_col(fieldnames, ("env/perf_snapshot", "perf_snapshot"))
    col_ret_wave1 = _pick_col(fieldnames, ("env/episode_return_wave1", "episode_return_wave1"))
    col_ret_snap = _pick_col(fieldnames, ("env/episode_return_snapshot", "episode_return_snapshot"))
    col_snap_starts = _pick_col(fieldnames, ("env/snapshot_starts", "snapshot_starts"))
    col_start_wave = _pick_col(fieldnames, ("env/start_wave_mean", "start_wave_mean"))
    col_shop_actions = _pick_col(fieldnames, ("env/shop_actions", "shop_actions"))
    col_shop_budget_hit_rate = _pick_col(fieldnames, ("env/shop_budget_hit_rate", "shop_budget_hit_rate"))
    col_rw_clamp_loss = _pick_col(fieldnames, ("env/rw_clamp_loss", "rw_clamp_loss"))
    col_rw_clamp_frac = _pick_col(fieldnames, ("env/rw_clamp_frac", "rw_clamp_frac"))
    rew_cols = {
        k: _pick_col(fieldnames, (f"env/{k}", k))
        for k in _REWARD_BREAKDOWN_KEYS
    }

    diff_cols: dict[str, str] = {}
    char_cols: dict[str, str] = {}
    for col in fieldnames:
        m_d = _PERF_DIFF_RE.match(col)
        if m_d:
            diff_cols[f"d{m_d.group(1)}"] = col
            continue
        m_c = _PERF_CHAR_RE.match(col)
        if m_c:
            suffix = m_c.group(1)
            if suffix not in _NON_CHAR_PERF_SUFFIXES:
                char_cols[suffix] = col

    all_steps: list[float] = []
    all_epochs: list[float] = []
    nan_count = 0
    uptime_last: float | None = None
    vram_peak: float | None = None
    vram_total: float | None = None

    ep_ret = Series(source="csv" if col_ret else "missing")
    perf = Series(source="csv" if col_perf else "missing")
    perf_p50_exp = Series(source="csv" if col_perf_p50 else "missing")
    perf_p90_exp = Series(source="csv" if col_perf_p90 else "missing")
    perf_max_exp = Series(source="csv" if col_perf_max else "missing")
    sps_frames = Series(source="csv" if col_fps else "missing")
    length_decisions = Series(source="csv" if col_decisions else "missing")
    length_frames = Series(source="csv" if col_frames else "missing")
    sps = Series(source="csv" if col_sps else "missing")
    lr = Series(source="csv" if col_lr else "missing")
    ent = Series(source="csv" if col_ent else "missing")
    wave1 = Series(source="csv" if col_wave1 else "missing")
    snap = Series(source="csv" if col_snap else "missing")
    ret_wave1 = Series(source="csv" if col_ret_wave1 else "missing")
    ret_snap = Series(source="csv" if col_ret_snap else "missing")
    snap_starts = Series(source="csv" if col_snap_starts else "missing")
    start_wave = Series(source="csv" if col_start_wave else "missing")
    shop_actions = Series(source="csv" if col_shop_actions else "missing")
    shop_budget_hit_rate = Series(source="csv" if col_shop_budget_hit_rate else "missing")
    rw_clamp_loss = Series(source="csv" if col_rw_clamp_loss else "missing")
    rw_clamp_frac = Series(source="csv" if col_rw_clamp_frac else "missing")
    reward_breakdown = {
        k: Series(source="csv" if rew_cols[k] else "missing")
        for k in _REWARD_BREAKDOWN_KEYS
    }
    perf_diffs = {k: Series(source="csv") for k in sorted(diff_cols, key=lambda x: int(x[1:]))}
    perf_chars = {k: Series(source="csv") for k in sorted(char_cols)}

    for idx, row in enumerate(rows):
        for k, raw in row.items():
            if k is None:
                continue
            _, is_bad = _try_float(raw)
            if is_bad:
                nan_count += 1

        if col_step:
            step_val, _ = _try_float(row.get(col_step))
        else:
            step_val = float(idx + 1)
        if step_val is None:
            continue
        all_steps.append(step_val)

        epoch_val = None
        if col_epoch:
            epoch_val, _ = _try_float(row.get(col_epoch))
        all_epochs.append(epoch_val if epoch_val is not None else float(idx + 1))

        if col_uptime:
            up_v, _ = _try_float(row.get(col_uptime))
            if up_v is not None:
                uptime_last = up_v
        if col_vram:
            vr_v, _ = _try_float(row.get(col_vram))
            if vr_v is not None and (vram_peak is None or vr_v > vram_peak):
                vram_peak = vr_v
        if col_vram_total:
            vt_v, _ = _try_float(row.get(col_vram_total))
            if vt_v is not None:
                vram_total = vt_v

        env_active = True
        if col_env_n:
            en_v, _ = _try_float(row.get(col_env_n))
            if en_v is not None and en_v <= 0.0:
                env_active = False

        for col, series in ((col_fps, sps_frames), (col_decisions, length_decisions), (col_frames, length_frames)):
            if col and (env_active or series is sps_frames):
                v, _ = _try_float(row.get(col))
                if v is not None:
                    series.steps.append(step_val)
                    series.values.append(v)
        if col_sps:
            v, _ = _try_float(row.get(col_sps))
            if v is not None and v > 0.0:
                sps.steps.append(step_val)
                sps.values.append(v)

        if col_lr:
            v, _ = _try_float(row.get(col_lr))
            if v is not None:
                lr.steps.append(step_val)
                lr.values.append(v)

        if col_ent:
            v, _ = _try_float(row.get(col_ent))
            if v is not None:
                ent.steps.append(step_val)
                ent.values.append(v)

        if env_active:
            if col_ret:
                v, _ = _try_float(row.get(col_ret))
                if v is not None:
                    ep_ret.steps.append(step_val)
                    ep_ret.values.append(v)
            if col_perf:
                v, _ = _try_float(row.get(col_perf))
                if v is not None:
                    perf.steps.append(step_val)
                    perf.values.append(v)
            if col_perf_p50:
                v, _ = _try_float(row.get(col_perf_p50))
                if v is not None:
                    perf_p50_exp.steps.append(step_val)
                    perf_p50_exp.values.append(v)
            if col_perf_p90:
                v, _ = _try_float(row.get(col_perf_p90))
                if v is not None:
                    perf_p90_exp.steps.append(step_val)
                    perf_p90_exp.values.append(v)
            if col_perf_max:
                v, _ = _try_float(row.get(col_perf_max))
                if v is not None:
                    perf_max_exp.steps.append(step_val)
                    perf_max_exp.values.append(v)
            if col_wave1:
                v, _ = _try_float(row.get(col_wave1))
                if v is not None:
                    wave1.steps.append(step_val)
                    wave1.values.append(v)
            if col_snap:
                v, _ = _try_float(row.get(col_snap))
                if v is not None:
                    snap.steps.append(step_val)
                    snap.values.append(v)
            if col_ret_wave1:
                v, _ = _try_float(row.get(col_ret_wave1))
                if v is not None:
                    ret_wave1.steps.append(step_val)
                    ret_wave1.values.append(v)
            if col_ret_snap:
                v, _ = _try_float(row.get(col_ret_snap))
                if v is not None:
                    ret_snap.steps.append(step_val)
                    ret_snap.values.append(v)
            if col_snap_starts:
                v, _ = _try_float(row.get(col_snap_starts))
                if v is not None:
                    snap_starts.steps.append(step_val)
                    snap_starts.values.append(v)
            if col_start_wave:
                v, _ = _try_float(row.get(col_start_wave))
                if v is not None:
                    start_wave.steps.append(step_val)
                    start_wave.values.append(v)
            if col_shop_actions:
                v, _ = _try_float(row.get(col_shop_actions))
                if v is not None:
                    shop_actions.steps.append(step_val)
                    shop_actions.values.append(v)
            if col_shop_budget_hit_rate:
                v, _ = _try_float(row.get(col_shop_budget_hit_rate))
                if v is not None:
                    shop_budget_hit_rate.steps.append(step_val)
                    shop_budget_hit_rate.values.append(v)
            if col_rw_clamp_loss:
                v, _ = _try_float(row.get(col_rw_clamp_loss))
                if v is not None:
                    rw_clamp_loss.steps.append(step_val)
                    rw_clamp_loss.values.append(v)
            if col_rw_clamp_frac:
                v, _ = _try_float(row.get(col_rw_clamp_frac))
                if v is not None:
                    rw_clamp_frac.steps.append(step_val)
                    rw_clamp_frac.values.append(v)
            for rk, col in rew_cols.items():
                if col:
                    v, _ = _try_float(row.get(col))
                    if v is not None:
                        reward_breakdown[rk].steps.append(step_val)
                        reward_breakdown[rk].values.append(v)
            for dk, col in diff_cols.items():
                v, _ = _try_float(row.get(col))
                if v is not None:
                    perf_diffs[dk].steps.append(step_val)
                    perf_diffs[dk].values.append(v)
            for ck, col in char_cols.items():
                v, _ = _try_float(row.get(col))
                if v is not None:
                    perf_chars[ck].steps.append(step_val)
                    perf_chars[ck].values.append(v)

    # Reconstruct lr / ent_coef from effective ini cosine schedule or checkpoint meta when missing from CSV.
    cfg = extract_config_summary(ini, ckpt_metas[-1] if ckpt_metas else None)
    batch_size = 0
    if cfg["total_agents"] and cfg["horizon"]:
        batch_size = int(cfg["total_agents"]) * int(cfg["horizon"])
    total_epochs = 0
    if cfg["total_timesteps"] and batch_size > 0:
        total_epochs = int(cfg["total_timesteps"]) // max(1, int(cfg["gpus"])) // batch_size

    if not lr.values:
        meta_lr_pts = [
            (float(m["global_step"]), float(m["learning_rate"]))
            for m in ckpt_metas
            if m.get("global_step") is not None and m.get("learning_rate") is not None
        ]
        if cfg["learning_rate"] is not None and all_steps:
            base_lr = float(cfg["learning_rate"])
            anneal = bool(cfg["anneal_lr"]) if cfg["anneal_lr"] is not None else False
            min_ratio = float(cfg["min_lr_ratio"]) if cfg["min_lr_ratio"] is not None else 0.0
            lr = Series(
                steps=list(all_steps),
                values=[
                    _cosine_annealing(base_lr, min_ratio * base_lr, ep, float(total_epochs))
                    if (anneal and total_epochs > 0)
                    else base_lr
                    for ep in all_epochs
                ],
                source="ini_schedule",
            )
        elif meta_lr_pts:
            meta_lr_pts.sort(key=lambda x: x[0])
            lr = Series(
                steps=[p[0] for p in meta_lr_pts],
                values=[p[1] for p in meta_lr_pts],
                source="ckpt_meta",
            )

    if not ent.values:
        meta_ent_pts = [
            (float(m["global_step"]), float(m["ent_coef"]))
            for m in ckpt_metas
            if m.get("global_step") is not None and m.get("ent_coef") is not None
        ]
        if cfg["ent_coef"] is not None and all_steps:
            base_ent = float(cfg["ent_coef"])
            anneal = bool(cfg["anneal_ent_coef"]) if cfg["anneal_ent_coef"] is not None else False
            min_ratio = float(cfg["min_ent_coef_ratio"]) if cfg["min_ent_coef_ratio"] is not None else 0.1
            ent = Series(
                steps=list(all_steps),
                values=[
                    _cosine_annealing(base_ent, min_ratio * base_ent, ep, float(total_epochs))
                    if (anneal and total_epochs > 0)
                    else base_ent
                    for ep in all_epochs
                ],
                source="ini_schedule",
            )
        elif meta_ent_pts:
            meta_ent_pts.sort(key=lambda x: x[0])
            ent = Series(
                steps=[p[0] for p in meta_ent_pts],
                values=[p[1] for p in meta_ent_pts],
                source="ckpt_meta",
            )

    # Fallback to [metrics] section in effective .ini for breakdown series not written to CSV.
    if ini and "metrics" in ini:
        if not wave1.values:
            wave1 = _parse_ini_metric_series(ini, "env/perf_wave1")
        if not snap.values:
            snap = _parse_ini_metric_series(ini, "env/perf_snapshot")
        if not ret_wave1.values:
            ret_wave1 = _parse_ini_metric_series(ini, "env/episode_return_wave1")
        if not ret_snap.values:
            ret_snap = _parse_ini_metric_series(ini, "env/episode_return_snapshot")
        if not snap_starts.values:
            snap_starts = _parse_ini_metric_series(ini, "env/snapshot_starts")
        if not start_wave.values:
            start_wave = _parse_ini_metric_series(ini, "env/start_wave_mean")
        if not shop_actions.values:
            shop_actions = _parse_ini_metric_series(ini, "env/shop_actions")
        if not shop_budget_hit_rate.values:
            shop_budget_hit_rate = _parse_ini_metric_series(ini, "env/shop_budget_hit_rate")
        if not rw_clamp_loss.values:
            rw_clamp_loss = _parse_ini_metric_series(ini, "env/rw_clamp_loss")
        if not rw_clamp_frac.values:
            rw_clamp_frac = _parse_ini_metric_series(ini, "env/rw_clamp_frac")
        for rk in _REWARD_BREAKDOWN_KEYS:
            if not reward_breakdown[rk].values:
                reward_breakdown[rk] = _parse_ini_metric_series(ini, f"env/{rk}")
        for key in sorted(ini["metrics"].keys()):
            m_d = _PERF_DIFF_RE.match(key)
            if m_d:
                dk = f"d{m_d.group(1)}"
                if dk not in perf_diffs or not perf_diffs[dk].values:
                    ser = _parse_ini_metric_series(ini, key)
                    if ser.values:
                        perf_diffs[dk] = ser
                continue
            m_c = _PERF_CHAR_RE.match(key)
            if m_c:
                suffix = m_c.group(1)
                if suffix not in _NON_CHAR_PERF_SUFFIXES and (suffix not in perf_chars or not perf_chars[suffix].values):
                    ser = _parse_ini_metric_series(ini, key)
                    if ser.values:
                        perf_chars[suffix] = ser

    perf_diffs = {k: v for k, v in sorted(perf_diffs.items(), key=lambda kv: int(kv[0][1:])) if v.values}
    perf_chars = {k: v for k, v in sorted(perf_chars.items()) if v.values}

    drops = sum(1 for i in range(1, len(all_steps)) if all_steps[i] < all_steps[i - 1])
    return ParsedMetrics(
        row_count=len(all_steps),
        start_step=all_steps[0] if all_steps else None,
        end_step=all_steps[-1] if all_steps else None,
        step_monotonic=(drops == 0),
        step_drop_count=drops,
        nan_or_inf_count=nan_count,
        uptime_sec=uptime_last,
        vram_peak_gb=vram_peak,
        vram_total_gb=vram_total,
        resume_points=resume_points,
        columns=fieldnames,
        episode_return=ep_ret,
        perf=perf,
        perf_p50_explicit=perf_p50_exp,
        perf_p90_explicit=perf_p90_exp,
        perf_max_explicit=perf_max_exp,
        sps=sps,
        sps_frames=sps_frames,
        length_decisions=length_decisions,
        length_frames=length_frames,
        lr=lr,
        ent_coef=ent,
        perf_wave1=wave1,
        perf_snapshot=snap,
        episode_return_wave1=ret_wave1,
        episode_return_snapshot=ret_snap,
        snapshot_starts=snap_starts,
        start_wave_mean=start_wave,
        shop_actions=shop_actions,
        shop_budget_hit_rate=shop_budget_hit_rate,
        rw_clamp_loss=rw_clamp_loss,
        rw_clamp_frac=rw_clamp_frac,
        reward_breakdown=reward_breakdown,
        perf_difficulties=perf_diffs,
        perf_characters=perf_chars,
    )


def _interpolate_series(series: Series, target_step: float) -> float | None:
    if not series.steps or not series.values:
        return None
    steps = series.steps
    values = series.values
    if any(steps[i] < steps[i - 1] for i in range(1, len(steps))):
        pairs = sorted(zip(steps, values), key=lambda p: p[0])
        steps = [p[0] for p in pairs]
        values = [p[1] for p in pairs]
    if target_step < steps[0] or target_step > steps[-1]:
        return None
    if len(steps) == 1:
        return values[0]
    lo = 0
    hi = len(steps) - 1
    while lo < hi:
        mid = (lo + hi) // 2
        if steps[mid] < target_step:
            lo = mid + 1
        else:
            hi = mid
    if lo == 0 or steps[lo] == target_step:
        return values[lo]
    s0, s1 = steps[lo - 1], steps[lo]
    v0, v1 = values[lo - 1], values[lo]
    if s1 <= s0:
        return v1
    alpha = (target_step - s0) / (s1 - s0)
    return v0 + alpha * (v1 - v0)


def _bucket_values(series: Series, lo_exclusive: float, hi_inclusive: float) -> list[float]:
    return [v for s, v in zip(series.steps, series.values) if lo_exclusive < s <= hi_inclusive]


def build_step_samples(metrics: ParsedMetrics, sample_step: int) -> list[dict[str, Any]]:
    if metrics.start_step is None or metrics.end_step is None:
        return []
    start_s = metrics.start_step
    end_s = metrics.end_step
    targets: list[tuple[float, float]] = []

    if end_s < sample_step:
        targets.append((start_s - 1.0, start_s))
        if end_s > start_s:
            targets.append((start_s, end_s))
    else:
        k = 1
        prev = 0.0
        while k * sample_step <= end_s:
            cur = float(k * sample_step)
            targets.append((prev, cur))
            prev = cur
            k += 1
        if end_s - prev > sample_step * 0.02:
            targets.append((prev, end_s))

    rows: list[dict[str, Any]] = []
    for lo, hi in targets:
        perf_vals = _bucket_values(metrics.perf, lo, hi)
        perf_sorted = sorted(perf_vals)
        ret_vals = _bucket_values(metrics.episode_return, lo, hi)
        sps_vals = _bucket_values(metrics.sps, lo, hi)
        lr_val = _interpolate_series(metrics.lr, hi)
        if lr_val is None and metrics.lr.values:
            b_lr = _bucket_values(metrics.lr, lo, hi)
            lr_val = b_lr[-1] if b_lr else None
        ent_val = _interpolate_series(metrics.ent_coef, hi)
        if ent_val is None and metrics.ent_coef.values:
            b_ent = _bucket_values(metrics.ent_coef, lo, hi)
            ent_val = b_ent[-1] if b_ent else None

        p50 = _quantile(perf_sorted, 0.50) if perf_sorted else _interpolate_series(metrics.perf, hi)
        p90 = _quantile(perf_sorted, 0.90) if perf_sorted else None
        pmax = perf_sorted[-1] if perf_sorted else None
        ret_mean = _mean(ret_vals) if ret_vals else _interpolate_series(metrics.episode_return, hi)
        sps_mean = _mean(sps_vals) if sps_vals else _interpolate_series(metrics.sps, hi)

        rows.append(
            {
                "step": hi,
                "window_start": max(0.0, lo),
                "perf_p50": p50,
                "perf_p90": p90,
                "perf_max": pmax,
                "episode_return": ret_mean,
                "sps": sps_mean,
                "lr": lr_val,
                "ent_coef": ent_val,
            }
        )
    return rows


def detect_plateaus(
    perf: Series,
    window_steps: int,
    min_windows: int,
    rel_tol: float,
    spread_tol: float,
) -> dict[str, Any]:
    if not perf.steps or not perf.values:
        return {
            "detected": False,
            "status": "no_perf_data",
            "reason": "无有效 perf 数据",
            "window_steps": window_steps,
            "min_windows": min_windows,
            "segments": [],
        }

    start_s = perf.steps[0]
    end_s = perf.steps[-1]
    span = end_s - start_s
    min_span = window_steps * min_windows
    if span < min_span:
        return {
            "detected": False,
            "status": "insufficient_steps",
            "reason": f"总步数跨度 {format_steps(span)} 低于平台期最小检测跨度 {format_steps(min_span)}",
            "window_steps": window_steps,
            "min_windows": min_windows,
            "segments": [],
        }

    bins: list[dict[str, Any]] = []
    cur = math.floor(start_s / window_steps) * window_steps
    while cur < end_s:
        nxt = cur + window_steps
        vals = [v for s, v in zip(perf.steps, perf.values) if cur <= s < nxt]
        if vals:
            sv = sorted(vals)
            bins.append(
                {
                    "start": cur,
                    "end": min(nxt, end_s),
                    "mid": 0.5 * (cur + min(nxt, end_s)),
                    "p50": _quantile(sv, 0.50),
                    "mean": sum(vals) / len(vals),
                    "max": sv[-1],
                    "n": len(vals),
                }
            )
        cur = nxt

    if len(bins) < min_windows:
        return {
            "detected": False,
            "status": "insufficient_bins",
            "reason": f"有效采样窗口数 {len(bins)} 少于阈值 {min_windows}",
            "window_steps": window_steps,
            "min_windows": min_windows,
            "segments": [],
        }

    segments: list[dict[str, Any]] = []
    i = 0
    while i <= len(bins) - min_windows:
        base_val = bins[i]["p50"]
        denom = max(abs(base_val), 1e-6)
        j = i
        best_j = -1
        while j < len(bins):
            window_p50s = [b["p50"] for b in bins[i : j + 1]]
            seg_max = max(window_p50s)
            seg_min = min(window_p50s)
            seg_mean = sum(window_p50s) / len(window_p50s)
            gain_ok = (seg_max - base_val) / denom <= rel_tol
            spread_ok = (seg_max - seg_min) / max(abs(seg_mean), 1e-6) <= spread_tol
            if gain_ok and spread_ok:
                if j - i + 1 >= min_windows:
                    best_j = j
                j += 1
            else:
                break
        if best_j >= 0:
            seg_bins = bins[i : best_j + 1]
            xs = [b["mid"] / 1e9 for b in seg_bins]
            ys = [b["p50"] for b in seg_bins]
            mx = sum(xs) / len(xs)
            my = sum(ys) / len(ys)
            var_x = sum((x - mx) ** 2 for x in xs)
            slope = (
                sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / var_x
                if var_x > 1e-12
                else 0.0
            )
            rel_change = (ys[-1] - ys[0]) / max(abs(ys[0]), 1e-6)
            segments.append(
                {
                    "start_step": seg_bins[0]["start"],
                    "end_step": seg_bins[-1]["end"],
                    "span_steps": seg_bins[-1]["end"] - seg_bins[0]["start"],
                    "windows": len(seg_bins),
                    "perf_p50_mean": my,
                    "perf_p50_start": ys[0],
                    "perf_p50_end": ys[-1],
                    "rel_change": rel_change,
                    "slope_per_1b": slope,
                }
            )
            i = best_j + 1
        else:
            i += 1

    return {
        "detected": len(segments) > 0,
        "status": "plateau_detected" if segments else "no_plateau",
        "reason": "" if segments else "各连续窗口均有明显上升或波动超过平台期阈值",
        "window_steps": window_steps,
        "min_windows": min_windows,
        "rel_tol": rel_tol,
        "segments": segments,
    }


def _import_matplotlib():
    try:
        import matplotlib

        matplotlib.use("Agg")
        import matplotlib.pyplot as plt

        return plt
    except ModuleNotFoundError as exc:
        raise RuntimeError(
            "matplotlib is required for plotting; run via `uv run tools/brotato_run_report.py ...` "
            "or install matplotlib"
        ) from exc


def _to_billions(steps: list[float]) -> list[float]:
    return [s / 1e9 for s in steps]


def _draw_resume_lines(ax: Any, resume_points: list[dict[str, Any]], label_first: bool = True) -> None:
    for idx, rp in enumerate(resume_points):
        step = rp.get("agent_steps")
        if not isinstance(step, (int, float)):
            continue
        x = float(step) / 1e9
        ax.axvline(
            x,
            color="#d62728",
            linestyle="--",
            linewidth=1.1,
            alpha=0.75,
            label="resume" if (label_first and idx == 0) else None,
        )


def plot_character_curves(path: Path, selected: str, out_dir: Path, resume_points: list[dict[str, Any]]) -> list[Path]:
    plt = _import_matplotlib()
    keys = ("perf_wave1", "episode_return", "episodes", "weight")
    names = set() if selected == "all" else {name.strip() for name in selected.split(",")}
    curves: dict[str, dict[str, list[tuple[float, float]]]] = {}
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            name = row.get("character")
            step, _ = _try_float(row.get("agent_steps"))
            if not name or step is None or (names and name not in names):
                continue
            series = curves.setdefault(name, {key: [] for key in keys})
            for key in keys:
                value, _ = _try_float(row.get(key))
                if value is not None:
                    series[key].append((step / 1e9, value))
    missing = names.difference(curves)
    if missing:
        raise RuntimeError(f"{path.name} 缺少角色 {', '.join(sorted(missing))}")
    files = []
    for start in range(0, len(curves), 8):
        group = sorted(curves)[start:start + 8]
        fig, axes = plt.subplots(2, 2, figsize=(14, 8), sharex=True)
        for ax, key in zip(axes.flat, keys):
            for index, name in enumerate(group):
                points = curves[name][key]
                x, y = zip(*points) if points else ([], [])
                ax.plot(x, y, color=f"C{index}", label=name, linewidth=1.25,
                        marker="." if len(points) < 60 else None)
            ax.set_title(key)
            ax.grid(alpha=0.2)
            _draw_resume_lines(ax, resume_points, label_first=False)
        for ax in axes[1]:
            ax.set_xlabel("Agent steps (billions)")
        fig.legend(*axes[0, 0].get_legend_handles_labels(), loc="upper center", ncol=4)
        fig.tight_layout(rect=(0, 0, 1, 0.91))
        target = out_dir / f"characters_{start // 8 + 1:02d}.png"
        fig.savefig(target, dpi=140)
        plt.close(fig)
        files.append(target)
    return files


def plot_single_run(
    run_id: str,
    metrics: ParsedMetrics | None,
    ckpt_metas: list[dict[str, Any]],
    plateau: dict[str, Any],
    out_dir: Path,
    rolling_window: int | None,
) -> list[Path]:
    plt = _import_matplotlib()
    generated: list[Path] = []
    out_dir.mkdir(parents=True, exist_ok=True)

    # Checkpoint-only fallback chart when metrics.csv is absent.
    if metrics is None or metrics.row_count == 0:
        pts = [
            (float(m["global_step"]), float(m["elapsed_sec"]))
            for m in ckpt_metas
            if m.get("global_step") is not None and m.get("elapsed_sec") is not None
        ]
        pts.sort(key=lambda x: x[0])
        fig, axes = plt.subplots(1, 2, figsize=(12, 4.5), dpi=140)
        fig.suptitle(f"{run_id} (metrics.csv missing; checkpoint metadata only)", fontsize=12)
        if pts:
            steps_b = [p[0] / 1e9 for p in pts]
            hours = [p[1] / 3600.0 for p in pts]
            axes[0].plot(hours, steps_b, marker="o", linewidth=1.8, color="#1f77b4")
            axes[0].set_title("Checkpoint Progress")
            axes[0].set_xlabel("Elapsed Hours")
            axes[0].set_ylabel("Steps (B)")
            axes[0].grid(True, alpha=0.3)

            sps_x: list[float] = []
            sps_y: list[float] = []
            for idx, (st, el) in enumerate(pts):
                if idx == 0 and el > 0:
                    sps_x.append(st / 1e9)
                    sps_y.append(st / el / 1e3)
                elif idx > 0 and el > pts[idx - 1][1]:
                    ds = st - pts[idx - 1][0]
                    dt = el - pts[idx - 1][1]
                    sps_x.append(st / 1e9)
                    sps_y.append(ds / dt / 1e3)
            axes[1].plot(sps_x, sps_y, marker="o", linewidth=1.8, color="#2ca02c")
            axes[1].set_title("Derived Interval SPS (from checkpoints)")
            axes[1].set_xlabel("Steps (B)")
            axes[1].set_ylabel("SPS (K)")
            axes[1].grid(True, alpha=0.3)
        else:
            for ax in axes:
                ax.text(0.5, 0.5, "No metrics.csv or checkpoint timeline", ha="center", va="center")
                ax.axis("off")
        fig.tight_layout()
        out_path = out_dir / "curves.png"
        fig.savefig(out_path)
        plt.close(fig)
        generated.append(out_path)
        return generated

    eff_win = rolling_window or max(5, min(50, max(1, len(metrics.perf.values) // 10)))

    fig, axes = plt.subplots(3, 2, figsize=(14, 11), dpi=140)
    fig.suptitle(f"Training Report: {run_id}", fontsize=13)

    # 1. episode_return
    ax = axes[0][0]
    if metrics.episode_return.values:
        xs = _to_billions(metrics.episode_return.steps)
        ys = metrics.episode_return.values
        smooth = _rolling_mean(ys, eff_win)
        ax.plot(xs, ys, color="#1f77b4", alpha=0.22, linewidth=0.8, label="raw")
        ax.plot(xs, smooth, color="#1f77b4", linewidth=1.8, label=f"mean(w={eff_win})")
        if metrics.episode_return_wave1.values:
            ax.plot(
                _to_billions(metrics.episode_return_wave1.steps),
                _rolling_mean(metrics.episode_return_wave1.values, eff_win),
                color="#2ca02c",
                linewidth=1.4,
                linestyle="--",
                label="wave1",
            )
        if metrics.episode_return_snapshot.values:
            ax.plot(
                _to_billions(metrics.episode_return_snapshot.steps),
                _rolling_mean(metrics.episode_return_snapshot.values, eff_win),
                color="#e377c2",
                linewidth=1.4,
                linestyle=":",
                label="snapshot",
            )
        _draw_resume_lines(ax, metrics.resume_points)
        ax.legend(loc="best", fontsize=8)
    else:
        ax.text(0.5, 0.5, "episode_return missing", ha="center", va="center", transform=ax.transAxes)
    ax.set_title("episode_return")
    ax.set_xlabel("Steps (B)")
    ax.set_ylabel("Return")
    ax.grid(True, alpha=0.3)

    # 2. perf p50 / p90 / max
    ax = axes[0][1]
    if metrics.perf.values:
        xs = _to_billions(metrics.perf.steps)
        ys = metrics.perf.values
        ax.plot(xs, ys, color="#7f7f7f", alpha=0.2, linewidth=0.7, label="raw")
        if metrics.perf_p50_explicit.values:
            ax.plot(_to_billions(metrics.perf_p50_explicit.steps), metrics.perf_p50_explicit.values, color="#1f77b4", linewidth=1.8, label="p50 (csv)")
        else:
            p50, p90, pmax = _rolling_quantiles(ys, eff_win)
            ax.plot(xs, p50, color="#1f77b4", linewidth=1.8, label=f"p50 (w={eff_win})")
            if not metrics.perf_p90_explicit.values:
                ax.plot(xs, p90, color="#ff7f0e", linewidth=1.5, label=f"p90 (w={eff_win})")
            if not metrics.perf_max_explicit.values:
                ax.plot(xs, pmax, color="#2ca02c", linewidth=1.3, linestyle=":", label=f"max (w={eff_win})")
        if metrics.perf_p90_explicit.values:
            ax.plot(_to_billions(metrics.perf_p90_explicit.steps), metrics.perf_p90_explicit.values, color="#ff7f0e", linewidth=1.5, label="p90 (csv)")
        if metrics.perf_max_explicit.values:
            ax.plot(_to_billions(metrics.perf_max_explicit.steps), metrics.perf_max_explicit.values, color="#2ca02c", linewidth=1.3, linestyle=":", label="max (csv)")

        for seg_idx, seg in enumerate(plateau.get("segments") or []):
            ax.axvspan(
                seg["start_step"] / 1e9,
                seg["end_step"] / 1e9,
                color="#ffbb78",
                alpha=0.25,
                label="plateau" if seg_idx == 0 else None,
            )
        _draw_resume_lines(ax, metrics.resume_points)
        ax.legend(loc="best", fontsize=8)
    else:
        ax.text(0.5, 0.5, "perf missing", ha="center", va="center", transform=ax.transAxes)
    ax.set_title("perf (Wave Reached: p50 / p90 / max)")
    ax.set_xlabel("Steps (B)")
    ax.set_ylabel("Wave")
    ax.grid(True, alpha=0.3)

    # 3. SPS
    ax = axes[1][0]
    if metrics.sps.values:
        xs = _to_billions(metrics.sps.steps)
        ys_k = [v / 1e3 for v in metrics.sps.values]
        smooth_k = _rolling_mean(ys_k, eff_win)
        ax.plot(xs, ys_k, color="#2ca02c", alpha=0.22, linewidth=0.8, label="raw")
        ax.plot(xs, smooth_k, color="#2ca02c", linewidth=1.8, label=f"mean(w={eff_win})")
        if metrics.sps_frames.values:
            ax.plot(_to_billions(metrics.sps_frames.steps),
                    _rolling_mean([v / 1e3 for v in metrics.sps_frames.values], eff_win),
                    color="#ff7f0e", linewidth=1.8, label="game frames/s")
        mean_k = sum(ys_k) / len(ys_k)
        ax.axhline(mean_k, color="#17becf", linestyle="-.", linewidth=1.1, label=f"avg={mean_k:.1f}K")
        _draw_resume_lines(ax, metrics.resume_points)
        ax.legend(loc="best", fontsize=8)
    else:
        ax.text(0.5, 0.5, "SPS missing", ha="center", va="center", transform=ax.transAxes)
    ax.set_title("Throughput (SPS)")
    ax.set_xlabel("Steps (B)")
    ax.set_ylabel("SPS (K)")
    ax.grid(True, alpha=0.3)

    # 4. lr
    ax = axes[1][1]
    if metrics.lr.values:
        xs = _to_billions(metrics.lr.steps)
        ax.plot(xs, metrics.lr.values, color="#9467bd", linewidth=1.8, label=f"lr ({metrics.lr.source})")
        _draw_resume_lines(ax, metrics.resume_points)
        ax.legend(loc="best", fontsize=8)
    else:
        ax.text(0.5, 0.5, "lr missing", ha="center", va="center", transform=ax.transAxes)
    ax.set_title("Learning Rate (lr)")
    ax.set_xlabel("Steps (B)")
    ax.set_ylabel("lr")
    ax.grid(True, alpha=0.3)

    # 5. ent_coef
    ax = axes[2][0]
    if metrics.ent_coef.values:
        xs = _to_billions(metrics.ent_coef.steps)
        ax.plot(xs, metrics.ent_coef.values, color="#8c564b", linewidth=1.8, label=f"ent_coef ({metrics.ent_coef.source})")
        _draw_resume_lines(ax, metrics.resume_points)
        ax.legend(loc="best", fontsize=8)
    else:
        ax.text(0.5, 0.5, "ent_coef missing", ha="center", va="center", transform=ax.transAxes)
    ax.set_title("Entropy Coefficient (ent_coef)")
    ax.set_xlabel("Steps (B)")
    ax.set_ylabel("ent_coef")
    ax.grid(True, alpha=0.3)

    # 6. Summary / Wave1 vs Snapshot quick panel
    ax = axes[2][1]
    if metrics.perf_wave1.values or metrics.perf_snapshot.values:
        if metrics.perf_wave1.values:
            ax.plot(
                _to_billions(metrics.perf_wave1.steps),
                metrics.perf_wave1.values,
                color="#1f77b4",
                linewidth=1.6,
                marker="o" if len(metrics.perf_wave1.values) <= 12 else None,
                markersize=3,
                label=f"perf_wave1 ({metrics.perf_wave1.source})",
            )
        if metrics.perf_snapshot.values:
            ax.plot(
                _to_billions(metrics.perf_snapshot.steps),
                metrics.perf_snapshot.values,
                color="#e377c2",
                linewidth=1.6,
                marker="s" if len(metrics.perf_snapshot.values) <= 12 else None,
                markersize=3,
                label=f"perf_snapshot ({metrics.perf_snapshot.source})",
            )
        _draw_resume_lines(ax, metrics.resume_points)
        ax.set_title("env/perf_wave1 & env/perf_snapshot")
        ax.set_xlabel("Steps (B)")
        ax.set_ylabel("Wave")
        ax.grid(True, alpha=0.3)
        ax.legend(loc="best", fontsize=8)
    else:
        ax.text(
            0.5,
            0.5,
            "No env/perf_wave1 or env/perf_snapshot",
            ha="center",
            va="center",
            transform=ax.transAxes,
        )
        ax.set_title("Wave1 / Snapshot Breakdown")
        ax.grid(True, alpha=0.2)

    fig.tight_layout()
    curves_path = out_dir / "curves.png"
    fig.savefig(curves_path)
    plt.close(fig)
    generated.append(curves_path)

    # Dedicated breakdown PNG whenever any optional env/perf_* breakdown series exist.
    breakdown_panels: list[tuple[str, list[tuple[str, Series]]]] = []
    if metrics.perf_wave1.values or metrics.perf_snapshot.values:
        items: list[tuple[str, Series]] = []
        if metrics.perf_wave1.values:
            items.append((f"env/perf_wave1 ({metrics.perf_wave1.source})", metrics.perf_wave1))
        if metrics.perf_snapshot.values:
            items.append((f"env/perf_snapshot ({metrics.perf_snapshot.source})", metrics.perf_snapshot))
        breakdown_panels.append(("Wave1 vs Snapshot", items))
    if metrics.perf_difficulties:
        breakdown_panels.append(
            (
                "Per-Difficulty (env/perf_d<k>)",
                [(f"env/perf_{k} ({ser.source})", ser) for k, ser in metrics.perf_difficulties.items()],
            )
        )
    if metrics.perf_characters:
        breakdown_panels.append(
            (
                "Per-Character (env/perf_<char>)",
                [(f"env/perf_{k} ({ser.source})", ser) for k, ser in metrics.perf_characters.items()],
            )
        )

    if breakdown_panels:
        n_panels = len(breakdown_panels)
        fig_b, axes_b = plt.subplots(n_panels, 1, figsize=(12, 3.8 * n_panels), dpi=140, squeeze=False)
        fig_b.suptitle(f"Perf Breakdown: {run_id}", fontsize=13)
        for idx, (title, series_list) in enumerate(breakdown_panels):
            ax_b = axes_b[idx][0]
            for label, ser in series_list:
                xs = _to_billions(ser.steps)
                ys = ser.values
                if len(ys) > 30:
                    ys_plot = _rolling_mean(ys, max(3, min(25, len(ys) // 10)))
                    ax_b.plot(xs, ys, alpha=0.18, linewidth=0.7)
                    ax_b.plot(xs, ys_plot, linewidth=1.7, label=label)
                else:
                    ax_b.plot(xs, ys, linewidth=1.7, marker="o", markersize=3, label=label)
            _draw_resume_lines(ax_b, metrics.resume_points)
            ax_b.set_title(title)
            ax_b.set_xlabel("Steps (B)")
            ax_b.set_ylabel("Wave")
            ax_b.grid(True, alpha=0.3)
            ax_b.legend(loc="best", fontsize=8, ncol=min(3, len(series_list) + 1))
        fig_b.tight_layout()
        bd_path = out_dir / "perf_breakdown.png"
        fig_b.savefig(bd_path)
        plt.close(fig_b)
        generated.append(bd_path)

    return generated


def render_single_markdown(
    run_id: str,
    storage: RunStorage,
    cfg: dict[str, Any],
    latest_ckpt: str | None,
    ckpt_count: int,
    ckpt_metas: list[dict[str, Any]],
    metrics: ParsedMetrics | None,
    samples: list[dict[str, Any]],
    plateau: dict[str, Any],
    sample_step: int,
    plot_files: list[Path],
    eval_info: dict[str, Any] | None = None,
) -> str:
    lines: list[str] = [f"# 训练报告：{run_id}", ""]

    steps_total: float | None = None
    if metrics and metrics.end_step is not None:
        steps_total = metrics.end_step
    elif ckpt_metas and ckpt_metas[-1].get("global_step") is not None:
        steps_total = float(ckpt_metas[-1]["global_step"])

    uptime_sec = metrics.uptime_sec if (metrics and metrics.uptime_sec is not None) else None
    if uptime_sec is None and ckpt_metas and ckpt_metas[-1].get("elapsed_sec") is not None:
        uptime_sec = float(ckpt_metas[-1]["elapsed_sec"])

    lines.append("## 1. 元数据与生效配置")
    lines.append("")
    lines.append("| 字段 | 值 |")
    lines.append("| --- | --- |")
    meta_rows = [
        ("run_id", run_id),
        ("数据源", f"{storage.source} ({storage.remote}:{storage.drive_root})" if storage.source == "rclone" else f"local ({storage.drive_root})"),
        ("总步数", f"{int(steps_total):,} ({format_steps(steps_total)})" if steps_total is not None else "-"),
        ("最新 checkpoint", f"{latest_ckpt}（共 {ckpt_count} 份）" if latest_ckpt else "无"),
        ("base_commit", cfg["base_commit"]),
        ("layout_hash", cfg["layout_hash"]),
        ("obs_size / actions", f"{cfg['obs_size']} / {cfg['actions']}" if cfg["obs_size"] is not None else "-"),
        ("网络规模", f"hidden={cfg['hidden_size']}, layers={cfg['num_layers']}" if cfg["hidden_size"] else "-"),
        ("角色 / 起始武器", f"{cfg['character']} / {cfg['starting_weapon']}"),
        ("危险等级 / 无尽", f"{cfg['difficulty']} / endless={cfg['endless']}" if cfg["endless"] is not None else str(cfg["difficulty"])),
        (
            "并行配置",
            (
                f"total_agents={cfg['total_agents'] if cfg['total_agents'] is not None else '-'}, "
                f"horizon={cfg['horizon'] if cfg['horizon'] is not None else '-'}, "
                f"minibatch={cfg['minibatch_size'] if cfg['minibatch_size'] is not None else '-'}"
                if any(cfg[k] is not None for k in ("total_agents", "horizon", "minibatch_size"))
                else "-"
            ),
        ),
        ("战斗动作重复 (action_repeat)", str(cfg["action_repeat"])),
        ("引导量级 (rw_scale)", cfg["rw_desc"]),
        ("局面池", cfg["snapshot_pool"]),
        ("课程调度", cfg["curriculum"]),
        ("运行时长", f"{uptime_sec:.1f} s ({uptime_sec / 3600.0:.2f} h)" if uptime_sec is not None else "-"),
    ]
    for k, v in meta_rows:
        lines.append(f"| {k} | {v} |")
    lines.append("")

    if metrics is None or metrics.row_count == 0:
        lines.append("## 2. 指标状态")
        lines.append("")
        lines.append("未找到 `metrics.csv`（该 run 仅有 checkpoint 元数据），无法绘制 `episode_return` 与 `perf` 学习曲线。")
        if ckpt_metas:
            last_m = ckpt_metas[-1]
            derived_sps = (
                float(last_m["global_step"]) / float(last_m["elapsed_sec"])
                if last_m.get("global_step") and last_m.get("elapsed_sec") and float(last_m["elapsed_sec"]) > 0
                else None
            )
            lines.append("")
            lines.append("| 统计项 | 值 |")
            lines.append("| --- | --- |")
            lines.append(f"| 最新 checkpoint 步数 | {int(last_m['global_step']):,} ({format_steps(last_m['global_step'])}) |")
            lines.append(f"| 最新 checkpoint Epoch | {last_m.get('epoch', '-')} |")
            lines.append(f"| 累计耗时 | {format_num(last_m.get('elapsed_sec'), 1)} s |")
            lines.append(f"| 平均吞吐（按 checkpoint 推算） | {format_steps(derived_sps)} SPS |")
        lines.append("")
        if eval_info is not None:
            lines.append(f"## 3. GPU 批量评估表（step {eval_info['step']}）")
            lines.append("")
            lines.append(format_eval_markdown(eval_info, heading_level=2).rstrip("\n"))
            lines.append("")
            lines.append("## 4. 输出图表")
        else:
            lines.append("## 3. 输出图表")
        lines.append("")
        for p in plot_files:
            lines.append(f"- `{p.name}`")
        lines.append("")
        return "\n".join(lines)

    perf_sorted = sorted(metrics.perf.values)
    ret_vals = metrics.episode_return.values
    sps_vals = metrics.sps.values

    lines.append("## 2. 核心指标总览")
    lines.append("")
    lines.append("| 指标 | 统计值 | 数据来源 |")
    lines.append("| --- | --- | --- |")
    lines.append(f"| CSV 行数 / 步数单调 | {metrics.row_count} / {'是' if metrics.step_monotonic else f'否（回退 {metrics.step_drop_count} 次）'} | csv |")
    lines.append(f"| NaN / Inf 异常计数 | {metrics.nan_or_inf_count} | csv |")
    if perf_sorted:
        lines.append(
            f"| perf（波次）首/末/p50/p90/max | "
            f"{metrics.perf.values[0]:.3f} / {metrics.perf.values[-1]:.3f} / "
            f"{_quantile(perf_sorted, 0.50):.3f} / {_quantile(perf_sorted, 0.90):.3f} / {perf_sorted[-1]:.3f} | "
            f"{metrics.perf.source} |"
        )
    else:
        lines.append("| perf（波次） | 缺失 | missing |")
    if ret_vals:
        lines.append(
            f"| episode_return 首/末/max | {ret_vals[0]:.3f} / {ret_vals[-1]:.3f} / {max(ret_vals):.3f} | {metrics.episode_return.source} |"
        )
    else:
        lines.append("| episode_return | 缺失 | missing |")
    for label, series in (("游戏帧/秒均值", metrics.sps_frames),
                          ("最近一批完整对局平均决策步数", metrics.length_decisions),
                          ("最近一批完整对局平均游戏帧数", metrics.length_frames)):
        if series.values:
            value = _mean(series.values) if series is metrics.sps_frames else series.values[-1]
            lines.append(f"| {label} | {format_steps(value)} | {series.source} |")
    if sps_vals:
        sps_sorted = sorted(sps_vals)
        lines.append(
            f"| 决策步/秒 (SPS) 均值/p50/max | {format_steps(sum(sps_vals) / len(sps_vals))} / "
            f"{format_steps(_quantile(sps_sorted, 0.50))} / {format_steps(sps_sorted[-1])} | {metrics.sps.source} |"
        )
    else:
        lines.append("| SPS | 缺失 | missing |")
    if metrics.lr.values:
        lines.append(f"| lr 首/末 | {format_sci(metrics.lr.values[0])} / {format_sci(metrics.lr.values[-1])} | {metrics.lr.source} |")
    else:
        lines.append("| lr | 缺失 | missing |")
    if metrics.ent_coef.values:
        lines.append(
            f"| ent_coef 首/末 | {format_sci(metrics.ent_coef.values[0])} / {format_sci(metrics.ent_coef.values[-1])} | {metrics.ent_coef.source} |"
        )
    else:
        lines.append("| ent_coef | 缺失 | missing |")
    if metrics.vram_peak_gb is not None:
        vram_str = f"{metrics.vram_peak_gb:.3f} GiB"
        if metrics.vram_total_gb is not None:
            vram_str += f" / {metrics.vram_total_gb:.3f} GiB"
        lines.append(f"| VRAM 峰值 | {vram_str} | csv |")
    lines.append("")

    # Optional breakdown summary
    breakdown_rows: list[tuple[str, Series]] = []
    if metrics.perf_wave1.values:
        breakdown_rows.append(("env/perf_wave1", metrics.perf_wave1))
    if metrics.perf_snapshot.values:
        breakdown_rows.append(("env/perf_snapshot", metrics.perf_snapshot))
    if metrics.episode_return_wave1.values:
        breakdown_rows.append(("env/episode_return_wave1", metrics.episode_return_wave1))
    if metrics.episode_return_snapshot.values:
        breakdown_rows.append(("env/episode_return_snapshot", metrics.episode_return_snapshot))
    if metrics.start_wave_mean.values:
        breakdown_rows.append(("env/start_wave_mean", metrics.start_wave_mean))
    if metrics.snapshot_starts.values:
        breakdown_rows.append(("env/snapshot_starts", metrics.snapshot_starts))
    if metrics.shop_actions.values:
        breakdown_rows.append(("env/shop_actions", metrics.shop_actions))
    if metrics.shop_budget_hit_rate.values:
        breakdown_rows.append(("env/shop_budget_hit_rate", metrics.shop_budget_hit_rate))
    if metrics.rw_clamp_loss.values:
        breakdown_rows.append(("env/rw_clamp_loss", metrics.rw_clamp_loss))
    if metrics.rw_clamp_frac.values:
        breakdown_rows.append(("env/rw_clamp_frac", metrics.rw_clamp_frac))
    for rk in _REWARD_BREAKDOWN_KEYS:
        ser = metrics.reward_breakdown.get(rk)
        if ser and ser.values:
            breakdown_rows.append((f"env/{rk}", ser))
    for k, ser in metrics.perf_difficulties.items():
        breakdown_rows.append((f"env/perf_{k}", ser))
    for k, ser in metrics.perf_characters.items():
        breakdown_rows.append((f"env/perf_{k}", ser))
    if breakdown_rows:
        lines.append("## 3. 分组 perf 指标")
        lines.append("")
        lines.append("| 指标 | 点数 | 首值 | 末值 | p50 | max | 来源 |")
        lines.append("| --- | ---: | ---: | ---: | ---: | ---: | --- |")
        for name, ser in breakdown_rows:
            sv = sorted(ser.values)
            lines.append(
                f"| {name} | {len(sv)} | {ser.values[0]:.3f} | {ser.values[-1]:.3f} | "
                f"{_quantile(sv, 0.50):.3f} | {sv[-1]:.3f} | {ser.source} |"
            )
        lines.append("")

    lines.append(f"## 4. 步数采样表（间隔 {format_steps(sample_step)}）")
    lines.append("")
    if samples:
        lines.append("| 步数 | perf p50 | perf p90 | perf max | episode_return | SPS | lr | ent_coef |")
        lines.append("| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
        for s in samples:
            lines.append(
                f"| {format_steps(s['step'])} | {format_num(s['perf_p50'])} | {format_num(s['perf_p90'])} | "
                f"{format_num(s['perf_max'])} | {format_num(s['episode_return'], 2)} | "
                f"{format_steps(s['sps'])} | {format_sci(s['lr'])} | {format_sci(s['ent_coef'])} |"
            )
    else:
        lines.append("无有效采样点。")
    lines.append("")

    lines.append("## 5. 平台期检测")
    lines.append("")
    if plateau["detected"]:
        lines.append("| 起始步数 | 结束步数 | 跨度 | 窗口数 | perf p50 均值 | 相对变化 | 斜率 (/1B 步) |")
        lines.append("| ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
        for seg in plateau["segments"]:
            lines.append(
                f"| {format_steps(seg['start_step'])} | {format_steps(seg['end_step'])} | "
                f"{format_steps(seg['span_steps'])} | {seg['windows']} | "
                f"{seg['perf_p50_mean']:.3f} | {seg['rel_change'] * 100:+.1f}% | {seg['slope_per_1b']:+.3f} |"
            )
    else:
        lines.append(f"状态：`{plateau['status']}` — {plateau['reason']}。")
    lines.append("")

    lines.append("## 6. 续训点标记")
    lines.append("")
    if metrics.resume_points:
        lines.append("| # | agent_steps | epoch | checkpoint | layout_hash | CSV 行号 |")
        lines.append("| ---: | ---: | ---: | --- | --- | ---: |")
        for idx, rp in enumerate(metrics.resume_points, start=1):
            lh = str(rp.get("layout_hash", "-"))
            lh_disp = lh[:12] if len(lh) > 12 else lh
            lines.append(
                f"| {idx} | {format_steps(rp.get('agent_steps'))} | {rp.get('epoch', '-')} | "
                f"{rp.get('checkpoint', '-')} | {lh_disp} | {rp.get('line', '-')} |"
            )
    else:
        lines.append("未检测到 `# resume,...` 续训点标记。")
    lines.append("")

    if eval_info is not None:
        lines.append(f"## 7. GPU 批量评估表（step {eval_info['step']}）")
        lines.append("")
        lines.append(format_eval_markdown(eval_info, heading_level=2).rstrip("\n"))
        lines.append("")
        lines.append("## 8. 输出图表")
    else:
        lines.append("## 7. 输出图表")
    lines.append("")
    for p in plot_files:
        lines.append(f"- `{p.name}`")
    lines.append("")
    return "\n".join(lines)


def _fetch_run_bundle(
    storage: RunStorage,
    run_id: str,
    cache_dir: Path,
    refresh: bool,
    max_ckpt_metas_if_no_csv: int = 12,
) -> dict[str, Any]:
    loc = resolve_run_location(storage, run_id)
    if loc.csv_rel is None and loc.ini_rel is None and loc.ckpt_dir_rel is None and loc.eval_dir_rel is None:
        raise RuntimeError(f"run '{run_id}' not found under logs, checkpoints, or evals ({storage.source}:{storage.drive_root})")

    cache_dir.mkdir(parents=True, exist_ok=True)
    csv_path: Path | None = None
    if loc.csv_rel:
        csv_path = storage.fetch_file(loc.csv_rel, cache_dir / f"{run_id}_metrics.csv", refresh=refresh)

    ini_data: dict[str, dict[str, str]] | None = None
    if loc.ini_rel:
        ini_path = storage.fetch_file(loc.ini_rel, cache_dir / f"{run_id}.ini", refresh=refresh)
        if ini_path and ini_path.is_file():
            ini_data = parse_ini_text(ini_path.read_text(encoding="utf-8", errors="replace"))

    latest_ckpt: str | None = None
    ckpt_count = 0
    ckpt_metas: list[dict[str, Any]] = []
    if loc.ckpt_dir_rel:
        entries = storage.list_dir(loc.ckpt_dir_rel, dirs_only=False)
        bins, metas = _scan_checkpoint_entries(entries)
        ckpt_count = len(bins)
        if bins:
            latest_ckpt = bins[-1][1]
        if metas:
            if csv_path is None and len(metas) > 1:
                step_indices = sorted(
                    {round(i * (len(metas) - 1) / (min(max_ckpt_metas_if_no_csv, len(metas)) - 1)) for i in range(min(max_ckpt_metas_if_no_csv, len(metas)))}
                )
                chosen_metas = [metas[i] for i in step_indices]
            else:
                chosen_metas = [metas[-1]]
            for _step, meta_name in chosen_metas:
                local_meta = storage.fetch_file(
                    f"{loc.ckpt_dir_rel}/{meta_name}",
                    cache_dir / "meta" / meta_name,
                    refresh=refresh,
                )
                if local_meta and local_meta.is_file():
                    try:
                        parsed = json.loads(local_meta.read_text(encoding="utf-8"))
                        if isinstance(parsed, dict):
                            ckpt_metas.append(parsed)
                    except json.JSONDecodeError:
                        pass

    cfg = extract_config_summary(ini_data, ckpt_metas[-1] if ckpt_metas else None)
    metrics = parse_metrics_csv(csv_path, ini_data, ckpt_metas) if (csv_path and csv_path.is_file()) else None

    return {
        "run_id": run_id,
        "location": loc,
        "csv_path": csv_path,
        "ini": ini_data,
        "latest_ckpt": latest_ckpt,
        "ckpt_count": ckpt_count,
        "ckpt_metas": ckpt_metas,
        "config": cfg,
        "metrics": metrics,
    }


def run_show(
    storage: RunStorage,
    run_id: str,
    reports_root: Path,
    sample_step: int,
    plateau_window_steps: int,
    plateau_min_windows: int,
    plateau_rel_tol: float,
    rolling_window: int | None,
    refresh: bool,
    chars: str | None = None,
) -> dict[str, Any]:
    out_dir = reports_root / run_id
    cache_dir = out_dir / "raw"
    bundle = _fetch_run_bundle(storage, run_id, cache_dir, refresh=refresh)
    metrics: ParsedMetrics | None = bundle["metrics"]

    samples = build_step_samples(metrics, sample_step) if metrics else []
    plateau = (
        detect_plateaus(
            metrics.perf,
            window_steps=plateau_window_steps,
            min_windows=plateau_min_windows,
            rel_tol=plateau_rel_tol,
            spread_tol=DEFAULT_PLATEAU_SPREAD_TOL,
        )
        if metrics
        else {
            "detected": False,
            "status": "no_metrics_csv",
            "reason": "缺少 metrics.csv",
            "window_steps": plateau_window_steps,
            "min_windows": plateau_min_windows,
            "segments": [],
        }
    )

    eval_info = fetch_eval_table(
        storage=storage,
        run_id=run_id,
        step="latest",
        cache_dir=cache_dir / "evals",
        refresh=refresh,
    )

    plot_files = plot_single_run(
        run_id=run_id,
        metrics=metrics,
        ckpt_metas=bundle["ckpt_metas"],
        plateau=plateau,
        out_dir=out_dir,
        rolling_window=rolling_window,
    )
    chars_rel = bundle["location"].chars_rel
    if chars and chars_rel:
        chars_path = storage.fetch_file(chars_rel, cache_dir / f"{run_id}_chars.csv", refresh=refresh)
        if chars_path and chars_path.is_file():
            plot_files.extend(plot_character_curves(
                chars_path, chars, out_dir, metrics.resume_points if metrics else []
            ))
    md = render_single_markdown(
        run_id=run_id,
        storage=storage,
        cfg=bundle["config"],
        latest_ckpt=bundle["latest_ckpt"],
        ckpt_count=bundle["ckpt_count"],
        ckpt_metas=bundle["ckpt_metas"],
        metrics=metrics,
        samples=samples,
        plateau=plateau,
        sample_step=sample_step,
        plot_files=plot_files,
        eval_info=eval_info,
    )
    summary_path = out_dir / "summary.md"
    summary_path.write_text(md, encoding="utf-8")

    perf_sorted = sorted(metrics.perf.values) if (metrics and metrics.perf.values) else []
    eval_summary_payload = None
    if eval_info is not None:
        ed = eval_info["data"]
        eval_summary_payload = {
            "step": eval_info["step"],
            "available_steps": eval_info["available_steps"],
            "rel_path": eval_info["rel_path"],
            "cached_path": eval_info["cached_path"],
            "backend": ed.get("backend"),
            "evaluated_at": ed.get("evaluated_at"),
            "config": ed.get("config"),
            "overall": ed.get("overall"),
            "timing": ed.get("timing"),
            "summary": ed.get("summary"),
        }
    report_payload = {
        "run_id": run_id,
        "out_dir": str(out_dir),
        "summary_path": str(summary_path),
        "plots": [str(p) for p in plot_files],
        "has_metrics": metrics is not None and metrics.row_count > 0,
        "latest_checkpoint": bundle["latest_ckpt"],
        "checkpoint_count": bundle["ckpt_count"],
        "config": bundle["config"],
        "eval_table": eval_summary_payload,
        "stats": {
            "rows": metrics.row_count if metrics else 0,
            "start_step": metrics.start_step if metrics else None,
            "end_step": (
                metrics.end_step
                if (metrics and metrics.end_step is not None)
                else (bundle["ckpt_metas"][-1].get("global_step") if bundle["ckpt_metas"] else None)
            ),
            "step_monotonic": metrics.step_monotonic if metrics else None,
            "nan_or_inf_count": metrics.nan_or_inf_count if metrics else 0,
            "perf_first": metrics.perf.values[0] if (metrics and metrics.perf.values) else None,
            "perf_last": metrics.perf.values[-1] if (metrics and metrics.perf.values) else None,
            "perf_p50": _quantile(perf_sorted, 0.50) if perf_sorted else None,
            "perf_p90": _quantile(perf_sorted, 0.90) if perf_sorted else None,
            "perf_max": perf_sorted[-1] if perf_sorted else None,
            "episode_return_last": (
                metrics.episode_return.values[-1]
                if (metrics and metrics.episode_return.values)
                else None
            ),
            "episode_return_wave1_last": (
                metrics.episode_return_wave1.values[-1]
                if (metrics and metrics.episode_return_wave1.values)
                else None
            ),
            "episode_return_snapshot_last": (
                metrics.episode_return_snapshot.values[-1]
                if (metrics and metrics.episode_return_snapshot.values)
                else None
            ),
            "start_wave_mean_last": (
                metrics.start_wave_mean.values[-1]
                if (metrics and metrics.start_wave_mean.values)
                else None
            ),
            "snapshot_starts_last": (
                metrics.snapshot_starts.values[-1]
                if (metrics and metrics.snapshot_starts.values)
                else None
            ),
            "shop_actions_last": (
                metrics.shop_actions.values[-1]
                if (metrics and metrics.shop_actions.values)
                else None
            ),
            "shop_budget_hit_rate_last": (
                metrics.shop_budget_hit_rate.values[-1]
                if (metrics and metrics.shop_budget_hit_rate.values)
                else None
            ),
            "rw_clamp_loss_last": (
                metrics.rw_clamp_loss.values[-1]
                if (metrics and metrics.rw_clamp_loss.values)
                else None
            ),
            "rw_clamp_frac_last": (
                metrics.rw_clamp_frac.values[-1]
                if (metrics and metrics.rw_clamp_frac.values)
                else None
            ),
            "reward_breakdown_last": {
                rk: (
                    metrics.reward_breakdown[rk].values[-1]
                    if (metrics and rk in metrics.reward_breakdown and metrics.reward_breakdown[rk].values)
                    else None
                )
                for rk in _REWARD_BREAKDOWN_KEYS
            },
            "sps_frames_mean": _mean(metrics.sps_frames.values) if metrics and metrics.sps_frames.values else None,
            "episode_length_decisions_last": metrics.length_decisions.values[-1] if metrics and metrics.length_decisions.values else None,
            "episode_length_frames_last": metrics.length_frames.values[-1] if metrics and metrics.length_frames.values else None,
            "sps_mean": _mean(metrics.sps.values) if (metrics and metrics.sps.values) else None,
            "lr_source": metrics.lr.source if metrics else "missing",
            "ent_coef_source": metrics.ent_coef.source if metrics else "missing",
            "breakdown_keys": (
                (["env/perf_wave1"] if metrics and metrics.perf_wave1.values else [])
                + (["env/perf_snapshot"] if metrics and metrics.perf_snapshot.values else [])
                + (["env/episode_return_wave1"] if metrics and metrics.episode_return_wave1.values else [])
                + (["env/episode_return_snapshot"] if metrics and metrics.episode_return_snapshot.values else [])
                + (["env/start_wave_mean"] if metrics and metrics.start_wave_mean.values else [])
                + (["env/snapshot_starts"] if metrics and metrics.snapshot_starts.values else [])
                + (["env/shop_actions"] if metrics and metrics.shop_actions.values else [])
                + (["env/shop_budget_hit_rate"] if metrics and metrics.shop_budget_hit_rate.values else [])
                + (["env/rw_clamp_loss"] if metrics and metrics.rw_clamp_loss.values else [])
                + (["env/rw_clamp_frac"] if metrics and metrics.rw_clamp_frac.values else [])
                + [
                    f"env/{rk}"
                    for rk in _REWARD_BREAKDOWN_KEYS
                    if metrics and rk in metrics.reward_breakdown and metrics.reward_breakdown[rk].values
                ]
                + [f"env/perf_{k}" for k in (metrics.perf_difficulties if metrics else {})]
                + [f"env/perf_{k}" for k in (metrics.perf_characters if metrics else {})]
            ),
        },
        "resume_points": metrics.resume_points if metrics else [],
        "samples": samples,
        "plateau": plateau,
    }
    json_path = out_dir / "report.json"
    json_path.write_text(json.dumps(report_payload, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return report_payload


def _compare_dir_name(run_ids: list[str], explicit_name: str) -> str:
    if explicit_name:
        return explicit_name
    joined = "compare_" + "_vs_".join(run_ids)
    if len(joined) <= 96:
        return joined
    digest = hashlib.sha256(",".join(run_ids).encode("utf-8")).hexdigest()[:8]
    return f"compare_{run_ids[0][:28]}_vs_{len(run_ids) - 1}runs_{digest}"


def _build_compare_steps(
    bundles_with_metrics: list[dict[str, Any]],
    sample_step: int,
) -> tuple[list[float], float | None, float | None]:
    if not bundles_with_metrics:
        return [], None, None
    starts = [b["metrics"].start_step for b in bundles_with_metrics if b["metrics"].start_step is not None]
    ends = [b["metrics"].end_step for b in bundles_with_metrics if b["metrics"].end_step is not None]
    if not starts or not ends:
        return [], None, None
    common_min = max(starts)
    common_max = min(ends)
    global_max = max(ends)

    grid: set[float] = set()
    if global_max >= sample_step:
        k = 1
        while k * sample_step <= global_max:
            grid.add(float(k * sample_step))
            k += 1
    if common_max >= common_min:
        if common_max < sample_step:
            for frac in (0.25, 0.50, 0.75, 1.0):
                pt = common_min + frac * (common_max - common_min)
                if pt > 0:
                    grid.add(round(pt))
        else:
            grid.add(common_max)
    grid.add(global_max)
    return sorted(grid), (common_min if common_max >= common_min else None), (common_max if common_max >= common_min else None)


def _smoothed_series(series: Series, rolling_window: int | None) -> Series:
    if not series.values:
        return Series(source=series.source)
    eff_win = rolling_window or max(3, min(30, max(1, len(series.values) // 15)))
    return Series(steps=list(series.steps), values=_rolling_mean(series.values, eff_win), source=series.source)


def plot_compare(
    bundles: list[dict[str, Any]],
    baseline_id: str,
    common_min: float | None,
    common_max: float | None,
    out_dir: Path,
    rolling_window: int | None,
) -> Path:
    plt = _import_matplotlib()
    out_dir.mkdir(parents=True, exist_ok=True)
    colors = ["#1f77b4", "#ff7f0e", "#2ca02c", "#d62728", "#9467bd", "#8c564b", "#e377c2", "#17becf"]

    fig, axes = plt.subplots(2, 2, figsize=(14, 9.5), dpi=140)
    fig.suptitle("Training Comparison: " + " vs ".join(b["run_id"] for b in bundles), fontsize=12)

    base_bundle = next(b for b in bundles if b["run_id"] == baseline_id)
    base_perf_smooth = (
        _smoothed_series(base_bundle["metrics"].perf, rolling_window)
        if base_bundle["metrics"] and base_bundle["metrics"].perf.values
        else Series()
    )

    # 1. episode_return overlay
    ax_ret = axes[0][0]
    has_ret = False
    for idx, b in enumerate(bundles):
        m: ParsedMetrics | None = b["metrics"]
        if not m or not m.episode_return.values:
            continue
        has_ret = True
        color = colors[idx % len(colors)]
        sm = _smoothed_series(m.episode_return, rolling_window)
        ax_ret.plot(_to_billions(m.episode_return.steps), m.episode_return.values, color=color, alpha=0.14, linewidth=0.7)
        ax_ret.plot(_to_billions(sm.steps), sm.values, color=color, linewidth=1.8, label=b["run_id"])
    if has_ret:
        ax_ret.legend(loc="best", fontsize=8)
    else:
        ax_ret.text(0.5, 0.5, "No episode_return data", ha="center", va="center", transform=ax_ret.transAxes)
    ax_ret.set_title("episode_return (Overlay)")
    ax_ret.set_xlabel("Steps (B)")
    ax_ret.set_ylabel("Return")
    ax_ret.grid(True, alpha=0.3)

    # 2. perf overlay (rolling p50 + p90 dashed)
    ax_perf = axes[0][1]
    has_perf = False
    for idx, b in enumerate(bundles):
        m = b["metrics"]
        if not m or not m.perf.values:
            continue
        has_perf = True
        color = colors[idx % len(colors)]
        eff_win = rolling_window or max(5, min(50, max(1, len(m.perf.values) // 10)))
        p50, p90, _ = _rolling_quantiles(m.perf.values, eff_win)
        xs = _to_billions(m.perf.steps)
        ax_perf.plot(xs, p50, color=color, linewidth=1.9, label=f"{b['run_id']} p50")
        ax_perf.plot(xs, p90, color=color, linewidth=1.1, linestyle="--", alpha=0.65, label=f"{b['run_id']} p90")
        for rp in m.resume_points:
            rp_step = rp.get("agent_steps")
            if isinstance(rp_step, (int, float)):
                ax_perf.axvline(float(rp_step) / 1e9, color=color, linestyle=":", linewidth=1.0, alpha=0.65)
    if has_perf:
        ax_perf.legend(loc="best", fontsize=8)
    else:
        ax_perf.text(0.5, 0.5, "No perf data", ha="center", va="center", transform=ax_perf.transAxes)
    ax_perf.set_title("perf (Wave Reached: p50 solid / p90 dashed)")
    ax_perf.set_xlabel("Steps (B)")
    ax_perf.set_ylabel("Wave")
    ax_perf.grid(True, alpha=0.3)

    # 3. perf delta vs baseline on overlapping steps
    ax_delta = axes[1][0]
    has_delta = False
    if base_perf_smooth.values and common_min is not None and common_max is not None and common_max > common_min:
        n_pts = 80
        grid = [common_min + i * (common_max - common_min) / (n_pts - 1) for i in range(n_pts)]
        for idx, b in enumerate(bundles):
            if b["run_id"] == baseline_id:
                continue
            m = b["metrics"]
            if not m or not m.perf.values:
                continue
            cur_sm = _smoothed_series(m.perf, rolling_window)
            dx: list[float] = []
            dy: list[float] = []
            for s in grid:
                vb = _interpolate_series(base_perf_smooth, s)
                vc = _interpolate_series(cur_sm, s)
                if vb is not None and vc is not None:
                    dx.append(s / 1e9)
                    dy.append(vc - vb)
            if dx:
                has_delta = True
                ax_delta.plot(dx, dy, color=colors[idx % len(colors)], linewidth=1.8, label=f"{b['run_id']} - {baseline_id}")
    if has_delta:
        ax_delta.axhline(0.0, color="#333333", linestyle="--", linewidth=1.0)
        ax_delta.legend(loc="best", fontsize=8)
    else:
        ax_delta.text(
            0.5,
            0.5,
            "No overlapping perf series vs baseline",
            ha="center",
            va="center",
            transform=ax_delta.transAxes,
        )
    ax_delta.set_title(f"perf Delta vs Baseline ({baseline_id})")
    ax_delta.set_xlabel("Steps (B)")
    ax_delta.set_ylabel("Delta Wave")
    ax_delta.grid(True, alpha=0.3)

    # 4. SPS overlay
    ax_sps = axes[1][1]
    has_sps = False
    for idx, b in enumerate(bundles):
        m = b["metrics"]
        if not m or not m.sps.values:
            continue
        has_sps = True
        color = colors[idx % len(colors)]
        sm = _smoothed_series(m.sps, rolling_window)
        ax_sps.plot(_to_billions(sm.steps), [v / 1e3 for v in sm.values], color=color, linewidth=1.8, label=b["run_id"])
    if has_sps:
        ax_sps.legend(loc="best", fontsize=8)
    else:
        ax_sps.text(0.5, 0.5, "No SPS data", ha="center", va="center", transform=ax_sps.transAxes)
    ax_sps.set_title("Throughput SPS (Overlay)")
    ax_sps.set_xlabel("Steps (B)")
    ax_sps.set_ylabel("SPS (K)")
    ax_sps.grid(True, alpha=0.3)

    fig.tight_layout()
    out_path = out_dir / "compare_curves.png"
    fig.savefig(out_path)
    plt.close(fig)
    return out_path


def run_compare(
    storage: RunStorage,
    run_ids: list[str],
    baseline_id: str | None,
    reports_root: Path,
    out_name: str,
    sample_step: int,
    rolling_window: int | None,
    refresh: bool,
) -> dict[str, Any]:
    if len(run_ids) < 2:
        raise ValueError("compare requires at least 2 run_ids")
    eff_baseline = baseline_id or run_ids[0]
    if eff_baseline not in run_ids:
        raise ValueError(f"baseline '{eff_baseline}' must be one of {run_ids}")

    dir_name = _compare_dir_name(run_ids, out_name)
    out_dir = reports_root / dir_name
    out_dir.mkdir(parents=True, exist_ok=True)

    bundles = [
        _fetch_run_bundle(storage, rid, reports_root / rid / "raw", refresh=refresh)
        for rid in run_ids
    ]

    bundles_with_metrics = [b for b in bundles if b["metrics"] is not None and b["metrics"].row_count > 0]
    aligned_steps, common_min, common_max = _build_compare_steps(bundles_with_metrics, sample_step)

    smoothed_perf = {
        b["run_id"]: _smoothed_series(b["metrics"].perf, rolling_window)
        for b in bundles_with_metrics
        if b["metrics"].perf.values
    }
    smoothed_ret = {
        b["run_id"]: _smoothed_series(b["metrics"].episode_return, rolling_window)
        for b in bundles_with_metrics
        if b["metrics"].episode_return.values
    }
    smoothed_sps = {
        b["run_id"]: _smoothed_series(b["metrics"].sps, rolling_window)
        for b in bundles_with_metrics
        if b["metrics"].sps.values
    }

    aligned_rows: list[dict[str, Any]] = []
    for step in aligned_steps:
        row_entry: dict[str, Any] = {"step": step, "runs": {}}
        base_perf = _interpolate_series(smoothed_perf[eff_baseline], step) if eff_baseline in smoothed_perf else None
        base_ret = _interpolate_series(smoothed_ret[eff_baseline], step) if eff_baseline in smoothed_ret else None
        base_sps = _interpolate_series(smoothed_sps[eff_baseline], step) if eff_baseline in smoothed_sps else None
        for b in bundles:
            rid = b["run_id"]
            p_val = _interpolate_series(smoothed_perf[rid], step) if rid in smoothed_perf else None
            r_val = _interpolate_series(smoothed_ret[rid], step) if rid in smoothed_ret else None
            s_val = _interpolate_series(smoothed_sps[rid], step) if rid in smoothed_sps else None
            row_entry["runs"][rid] = {
                "perf": p_val,
                "perf_delta": (p_val - base_perf) if (p_val is not None and base_perf is not None and rid != eff_baseline) else None,
                "episode_return": r_val,
                "episode_return_delta": (r_val - base_ret) if (r_val is not None and base_ret is not None and rid != eff_baseline) else None,
                "sps": s_val,
                "sps_delta": (s_val - base_sps) if (s_val is not None and base_sps is not None and rid != eff_baseline) else None,
            }
        aligned_rows.append(row_entry)

    plot_path = plot_compare(
        bundles=bundles,
        baseline_id=eff_baseline,
        common_min=common_min,
        common_max=common_max,
        out_dir=out_dir,
        rolling_window=rolling_window,
    )

    lines: list[str] = [
        "# 多次训练对比报告",
        "",
        f"- 对比列表：`{', '.join(run_ids)}`",
        f"- 基准 run：`{eff_baseline}`",
        (
            f"- 指标公共步数区间：`{format_steps(common_min)} ~ {format_steps(common_max)}`"
            if (common_min is not None and common_max is not None)
            else "- 指标公共步数区间：无重叠 `metrics.csv` 区间"
        ),
        "",
        "## 1. 配置与总览对比",
        "",
        "| run_id | commit | obs/act | 总步数 | 最新 ckpt | 角色 | 危险等级 | agents | action_repeat | rw_scale | 局面池 | 课程 | perf p50/p90/max | 末值 return | 平均决策步/秒 | 平均游戏帧/秒 | 续训次数 | 备注 |",
        "| --- | --- | --- | ---: | --- | --- | --- | ---: | ---: | --- | --- | --- | --- | ---: | ---: | ---: | ---: | --- |",
    ]
    overview_items: list[dict[str, Any]] = []
    for b in bundles:
        cfg = b["config"]
        m: ParsedMetrics | None = b["metrics"]
        last_meta = b["ckpt_metas"][-1] if b["ckpt_metas"] else None
        steps = (
            m.end_step
            if (m and m.end_step is not None)
            else (float(last_meta["global_step"]) if last_meta and last_meta.get("global_step") is not None else None)
        )
        perf_sorted = sorted(m.perf.values) if (m and m.perf.values) else []
        perf_cell = (
            f"{_quantile(perf_sorted, 0.50):.2f}/{_quantile(perf_sorted, 0.90):.2f}/{perf_sorted[-1]:.2f}"
            if perf_sorted
            else "-"
        )
        ret_last = m.episode_return.values[-1] if (m and m.episode_return.values) else None
        fps_avg = _mean(m.sps_frames.values) if m and m.sps_frames.values else None
        sps_avg = _mean(m.sps.values) if (m and m.sps.values) else None
        note = "正常"
        if m is None or m.row_count == 0:
            note = "缺 metrics.csv（仅 ckpt 元数据）"
            if last_meta and last_meta.get("global_step") and last_meta.get("elapsed_sec") and float(last_meta["elapsed_sec"]) > 0:
                sps_avg = float(last_meta["global_step"]) / float(last_meta["elapsed_sec"])
        obs_act = f"{cfg['obs_size']}/{cfg['actions']}" if cfg["obs_size"] is not None else "-"
        commit_short = cfg["base_commit"][:7] if cfg["base_commit"] != "-" else "-"
        resumes = len(m.resume_points) if m else 0
        lines.append(
            f"| {b['run_id']} | {commit_short} | {obs_act} | {format_steps(steps)} | "
            f"{b['latest_ckpt'] or '-'} | {cfg['character']} | {cfg['difficulty']} | "
            f"{cfg['total_agents'] if cfg['total_agents'] is not None else '-'} | {cfg['action_repeat']} | {cfg['rw_desc']} | "
            f"{cfg['snapshot_pool']} | {cfg['curriculum']} | {perf_cell} | {format_num(ret_last, 2)} | "
            f"{format_steps(sps_avg)} | {format_steps(fps_avg)} | {resumes} | {note} |"
        )
        overview_items.append(
            {
                "run_id": b["run_id"],
                "has_metrics": m is not None and m.row_count > 0,
                "steps": steps,
                "latest_checkpoint": b["latest_ckpt"],
                "config": cfg,
                "perf_p50": _quantile(perf_sorted, 0.50) if perf_sorted else None,
                "perf_p90": _quantile(perf_sorted, 0.90) if perf_sorted else None,
                "perf_max": perf_sorted[-1] if perf_sorted else None,
                "episode_return_last": ret_last,
                "sps_mean": sps_avg,
                "sps_frames_mean": fps_avg,
                "resume_count": resumes,
                "note": note,
            }
        )
    lines.append("")

    lines.append(f"## 2. 按步数对齐对比（基准：`{eff_baseline}`）")
    lines.append("")
    if aligned_rows:
        # Table A: perf aligned
        header_p = ["步数", f"{eff_baseline} perf"]
        for rid in run_ids:
            if rid == eff_baseline:
                continue
            header_p.extend([f"{rid} perf", f"Δ({rid} - base)"])
        lines.append("### 2.1 perf（波次）同步数对比")
        lines.append("")
        lines.append("| " + " | ".join(header_p) + " |")
        lines.append("| " + " | ".join(["---:"] * len(header_p)) + " |")
        for row in aligned_rows:
            base_p = row["runs"][eff_baseline]["perf"]
            cells = [format_steps(row["step"]), format_num(base_p)]
            for rid in run_ids:
                if rid == eff_baseline:
                    continue
                cur_p = row["runs"][rid]["perf"]
                cells.append(format_num(cur_p))
                cells.append(format_delta(cur_p, base_p))
            lines.append("| " + " | ".join(cells) + " |")
        lines.append("")

        # Table B: episode_return & SPS aligned
        header_r = ["步数", f"{eff_baseline} return", f"{eff_baseline} SPS"]
        for rid in run_ids:
            if rid == eff_baseline:
                continue
            header_r.extend([f"{rid} return", f"Δreturn", f"{rid} SPS"])
        lines.append("### 2.2 episode_return 与 SPS 同步数对比")
        lines.append("")
        lines.append("| " + " | ".join(header_r) + " |")
        lines.append("| " + " | ".join(["---:"] * len(header_r)) + " |")
        for row in aligned_rows:
            base_r = row["runs"][eff_baseline]["episode_return"]
            base_s = row["runs"][eff_baseline]["sps"]
            cells = [format_steps(row["step"]), format_num(base_r, 2), format_steps(base_s)]
            for rid in run_ids:
                if rid == eff_baseline:
                    continue
                cur_r = row["runs"][rid]["episode_return"]
                cur_s = row["runs"][rid]["sps"]
                cells.append(format_num(cur_r, 2))
                cells.append(format_delta(cur_r, base_r, digits=2))
                cells.append(format_steps(cur_s))
            lines.append("| " + " | ".join(cells) + " |")
        lines.append("")
    else:
        lines.append("没有包含有效 `metrics.csv` 的 run，无法生成同步数指标表。")
        lines.append("")

    missing_csv_runs = [b["run_id"] for b in bundles if b["metrics"] is None or b["metrics"].row_count == 0]
    if missing_csv_runs:
        lines.append(
            f"说明：`{', '.join(missing_csv_runs)}` 在数据源中缺少 `metrics.csv`，"
            "同步数差值表与叠加曲线仅包含具备 `metrics.csv` 的 run；总览表已保留其 checkpoint 元数据对比。"
        )
        lines.append("")

    lines.append("## 3. 输出图表")
    lines.append("")
    lines.append(f"- `{plot_path.name}`")
    lines.append("")

    md_path = out_dir / "compare.md"
    md_path.write_text("\n".join(lines), encoding="utf-8")

    payload = {
        "run_ids": run_ids,
        "baseline": eff_baseline,
        "out_dir": str(out_dir),
        "compare_md": str(md_path),
        "plot_path": str(plot_path),
        "common_step_range": [common_min, common_max] if (common_min is not None and common_max is not None) else None,
        "overview": overview_items,
        "aligned": aligned_rows,
    }
    json_path = out_dir / "compare.json"
    json_path.write_text(json.dumps(payload, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return payload


def _add_storage_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--source", choices=("rclone", "local"), default="rclone")
    parser.add_argument("--remote", default=os.environ.get("BROTATO_DRIVE_REMOTE", DEFAULT_RCLONE_REMOTE))
    parser.add_argument("--drive-root", default=DEFAULT_DRIVE_ROOT)
    parser.add_argument("--env-name", default=DEFAULT_ENV_NAME)
    parser.add_argument("--rclone-bin", default="rclone")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Brotato RL training report and multi-run comparison utility."
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_list = sub.add_parser("list", help="List all runs under logs and checkpoints with config summaries")
    _add_storage_args(p_list)
    p_list.add_argument("--format", choices=("markdown", "json"), default="markdown")
    p_list.add_argument("--workers", type=int, default=4)

    p_show = sub.add_parser("show", help="Generate PNG learning curves and Markdown summary for one run")
    p_show.add_argument("run_id")
    _add_storage_args(p_show)
    p_show.add_argument("--reports-dir", default=str(default_reports_dir()))
    p_show.add_argument("--sample-step", type=int, default=DEFAULT_SAMPLE_STEP)
    p_show.add_argument("--plateau-window-steps", type=int, default=DEFAULT_PLATEAU_WINDOW_STEPS)
    p_show.add_argument("--plateau-min-windows", type=int, default=DEFAULT_PLATEAU_MIN_WINDOWS)
    p_show.add_argument("--plateau-rel-tol", type=float, default=DEFAULT_PLATEAU_REL_TOL)
    p_show.add_argument("--chars", nargs="?", const="all", metavar="NAME,...",
                        help="绘制角色曲线，省略角色列表时绘制全部角色")
    p_show.add_argument("--rolling-window", type=int, default=None)
    p_show.add_argument("--refresh", action=argparse.BooleanOptionalAction, default=True)
    p_show.add_argument("--json", action="store_true", dest="print_json")

    p_cmp = sub.add_parser("compare", help="Compare multiple runs aligned by agent_steps")
    p_cmp.add_argument("run_ids", nargs="+")
    _add_storage_args(p_cmp)
    p_cmp.add_argument("--baseline", default=None)
    p_cmp.add_argument("--reports-dir", default=str(default_reports_dir()))
    p_cmp.add_argument("--out-name", default="")
    p_cmp.add_argument("--sample-step", type=int, default=DEFAULT_SAMPLE_STEP)
    p_cmp.add_argument("--rolling-window", type=int, default=None)
    p_cmp.add_argument("--refresh", action=argparse.BooleanOptionalAction, default=True)
    p_cmp.add_argument("--json", action="store_true", dest="print_json")

    p_eval = sub.add_parser("eval", help="Read and display GPU batch evaluation table under evals/<run_id>/<step>/")
    p_eval.add_argument("run_id")
    _add_storage_args(p_eval)
    p_eval.add_argument("--step", default="latest", help="Checkpoint step label or 'latest'")
    p_eval.add_argument("--list-steps", action="store_true", help="List available evaluation steps for this run")
    p_eval.add_argument("--format", choices=("markdown", "json"), default="markdown")
    p_eval.add_argument("--top", type=int, default=None, help="Show top N characters")
    p_eval.add_argument(
        "--sort-by",
        choices=("mean_wave", "median_wave", "p90_wave", "max_wave", "mean_survival_s", "character_name"),
        default=None,
    )

    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    storage = RunStorage(
        source=args.source,
        remote=args.remote,
        drive_root=args.drive_root,
        env_name=args.env_name,
        rclone_bin=args.rclone_bin,
    )

    if args.cmd == "list":
        rows = list_runs(storage, max_workers=args.workers)
        if args.format == "json":
            print(json.dumps(rows, indent=2, ensure_ascii=False))
        else:
            print(format_list_markdown(rows) if rows else "未找到任何训练记录。")
        return 0

    if args.cmd == "show":
        res = run_show(
            storage=storage,
            run_id=args.run_id,
            reports_root=Path(args.reports_dir),
            sample_step=args.sample_step,
            plateau_window_steps=args.plateau_window_steps,
            plateau_min_windows=args.plateau_min_windows,
            plateau_rel_tol=args.plateau_rel_tol,
            rolling_window=args.rolling_window,
            refresh=bool(args.refresh),
            chars=args.chars,
        )
        if args.print_json:
            print(json.dumps(res, indent=2, ensure_ascii=False))
        else:
            print(Path(res["summary_path"]).read_text(encoding="utf-8"))
        return 0

    if args.cmd == "compare":
        res = run_compare(
            storage=storage,
            run_ids=list(args.run_ids),
            baseline_id=args.baseline,
            reports_root=Path(args.reports_dir),
            out_name=args.out_name,
            sample_step=args.sample_step,
            rolling_window=args.rolling_window,
            refresh=bool(args.refresh),
        )
        if args.print_json:
            print(json.dumps(res, indent=2, ensure_ascii=False))
        else:
            print(Path(res["compare_md"]).read_text(encoding="utf-8"))
        return 0

    if args.cmd == "eval":
        if args.list_steps:
            steps = list_eval_steps(storage, args.run_id)
            if args.format == "json":
                print(json.dumps({"run_id": args.run_id, "steps": steps}, indent=2, ensure_ascii=False))
            else:
                print("\n".join(steps) if steps else f"未找到 {args.run_id} 的评估产物。")
            return 0
        eval_info = fetch_eval_table(storage=storage, run_id=args.run_id, step=args.step)
        if eval_info is None:
            raise RuntimeError(f"eval table not found for run '{args.run_id}' step '{args.step}' under evals/")
        if args.format == "json":
            print(json.dumps(eval_info, indent=2, ensure_ascii=False))
        else:
            print(format_eval_markdown(eval_info, top_n=args.top, sort_by=args.sort_by, heading_level=1))
        return 0

    return 2


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (RuntimeError, ValueError) as exc:
        print(f"brotato_run_report: {exc}", file=sys.stderr)
        raise SystemExit(1)
