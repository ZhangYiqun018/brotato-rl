#!/usr/bin/env python3
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import uuid
from typing import Any

PUFFER_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = PUFFER_ROOT / "tools"
POLICY_DIR = PUFFER_ROOT / "ocean" / "brotato" / "policy"

for _p in (str(TOOLS_DIR), str(POLICY_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import brotato_train_meta  # noqa: E402
import export_policy  # noqa: E402

POLICY_META_SCHEMA_VERSION = 1
DEFAULT_RCLONE_REMOTE = "gdrive"
DEFAULT_DRIVE_ROOT = "brotato-rl"
DEFAULT_POLICIES_SUBDIR = "policies"


def default_local_policies_dir() -> Path:
    if sys.platform.startswith("linux"):
        return Path("/mnt/e/brotato-work/tmp/policies")
    return Path(r"E:\brotato-work\tmp\policies")


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _atomic_write_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.parent / f".{path.name}.tmp.{os.getpid()}.{uuid.uuid4().hex[:8]}"
    try:
        tmp.write_bytes(data)
        os.replace(tmp, path)
    except BaseException:
        tmp.unlink(missing_ok=True)
        raise


def _atomic_write_json(path: Path, payload: dict[str, Any]) -> None:
    raw = (json.dumps(payload, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    _atomic_write_bytes(path, raw)


def _atomic_copy(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.parent / f".{dst.name}.tmp.{os.getpid()}.{uuid.uuid4().hex[:8]}"
    try:
        shutil.copy2(src, tmp)
        os.replace(tmp, dst)
    except BaseException:
        tmp.unlink(missing_ok=True)
        raise


def read_binary_layout(bin_path: Path, puffer_dir: Path) -> dict[str, int]:
    # Support both trainer binary (`puffer_brotato layout`) and sim eval driver (`eval_sim_step --max-steps 0`).
    res = subprocess.run(
        [str(bin_path), "layout"],
        cwd=str(puffer_dir),
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        timeout=15,
        check=False,
    )
    if res.returncode == 0:
        kv = dict(re.findall(r"(\w+)=(\S+)", res.stdout))
        if "obs_size" in kv and "act_n" in kv:
            return {"obs_size": int(kv["obs_size"]), "actions": int(kv["act_n"])}

    # DEVNULL forces EOF on stdin so eval_sim_step exits immediately after printing its hello header.
    probe = subprocess.run(
        [str(bin_path), "--max-steps", "0"],
        cwd=str(puffer_dir),
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        timeout=15,
        check=False,
    )
    if probe.returncode == 0:
        for line in probe.stdout.splitlines():
            line = line.strip()
            if not line.startswith("{"):
                continue
            row = json.loads(line)
            if "obs" in row and "actions" in row:
                return {"obs_size": int(row["obs"]), "actions": int(row["actions"])}

    raise RuntimeError(
        f"cannot read compiled layout from {bin_path}: layout_rc={res.returncode}, probe_rc={probe.returncode}"
    )


def _verify_against_binary(layout: dict[str, Any], bin_path: Path | None, puffer_dir: Path) -> dict[str, int] | None:
    if bin_path is None:
        return None
    if not bin_path.is_file():
        raise RuntimeError(f"compiled binary not found: {bin_path}")
    bin_layout = read_binary_layout(bin_path, puffer_dir)
    if bin_layout["obs_size"] != int(layout["obs_size"]):
        raise RuntimeError(
            f"compiled binary obs_size mismatch: binary={bin_layout['obs_size']} != schema={layout['obs_size']}"
        )
    if bin_layout["actions"] != int(layout["actions"]):
        raise RuntimeError(
            f"compiled binary actions mismatch: binary={bin_layout['actions']} != schema={layout['actions']}"
        )
    return bin_layout


def _resolve_step_label(ckpt_path: Path, ckpt_meta: dict[str, Any], explicit_step: str) -> str:
    if explicit_step:
        return explicit_step
    if ckpt_meta.get("global_step") is not None:
        return str(int(ckpt_meta["global_step"]))
    stem = ckpt_path.stem
    if stem.isdigit():
        return str(int(stem))
    return stem


def export_checkpoint_bundle(
    puffer_dir: Path,
    ckpt_path: Path,
    policies_root: Path,
    run_id: str,
    step_label: str,
    hidden: int | None,
    layers: int | None,
    actions: int | None,
    compress: bool,
    update_latest: bool,
    bin_path: Path | None,
    config_path: Path | None = None,
) -> dict[str, Any]:
    layout = brotato_train_meta.read_layout(puffer_dir)
    _verify_against_binary(layout, bin_path, puffer_dir)
    verified = brotato_train_meta.verify_checkpoint(puffer_dir, ckpt_path)
    ckpt_meta = verified["meta"]

    eff_run_id = run_id or str(ckpt_meta.get("run_id") or ckpt_path.parent.name)
    if not eff_run_id:
        raise RuntimeError("run_id is empty and missing in checkpoint metadata")
    eff_step = _resolve_step_label(ckpt_path, ckpt_meta, step_label)

    eff_hidden = hidden if hidden is not None else int(ckpt_meta.get("hidden_size", 0))
    eff_layers = layers if layers is not None else int(ckpt_meta.get("num_layers", 0))
    eff_actions = actions if actions is not None else int(ckpt_meta.get("actions", layout["actions"]))
    eff_obs = int(ckpt_meta.get("obs_size", layout["obs_size"]))

    if eff_hidden <= 0 or eff_layers <= 0:
        raise RuntimeError(
            f"missing hidden_size/num_layers in {ckpt_path}.meta.json and CLI flags "
            f"(hidden={eff_hidden}, layers={eff_layers})"
        )
    if eff_obs != int(layout["obs_size"]):
        raise RuntimeError(f"obs_size mismatch before export: ckpt={eff_obs} != live={layout['obs_size']}")
    if eff_actions != int(layout["actions"]):
        raise RuntimeError(f"actions mismatch before export: ckpt={eff_actions} != live={layout['actions']}")

    out_dir = policies_root / eff_run_id / eff_step
    out_dir.mkdir(parents=True, exist_ok=True)
    policy_path = out_dir / "policy.json"

    repeat = ckpt_meta.get("action_repeat", 1)
    if type(repeat) is not int or repeat < 1:
        raise ValueError("action_repeat 必须是正整数")
    artifact = export_policy.export(
        checkpoint_path=str(ckpt_path),
        output_path=str(policy_path),
        obs_size=eff_obs,
        hidden=eff_hidden,
        layers=eff_layers,
        actions=eff_actions,
        continuous=False,
        overwrite=True,
        core_dir=puffer_dir / "ocean" / "brotato",
        train_revision=str(ckpt_meta.get("base_commit") or layout["base_commit"]),
        combat_frame_skip=repeat,
        config_path=config_path or puffer_dir / "config/brotato.ini",
    )

    policy_bytes = policy_path.stat().st_size
    policy_sha256 = _sha256_file(policy_path)

    gz_file = None
    gz_sha256 = None
    gz_bytes = None
    if compress:
        gz_path = out_dir / "policy.json.gz"
        gz_data = gzip.compress(policy_path.read_bytes(), compresslevel=6, mtime=0)
        _atomic_write_bytes(gz_path, gz_data)
        gz_file = gz_path.name
        gz_sha256 = _sha256_file(gz_path)
        gz_bytes = gz_path.stat().st_size

    exported_at = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    meta_out: dict[str, Any] = dict(ckpt_meta)
    meta_out.update(
        {
            "schema_version": POLICY_META_SCHEMA_VERSION,
            "run_id": eff_run_id,
            "step": eff_step,
            "base_commit": str(ckpt_meta.get("base_commit") or layout["base_commit"]),
            "export_commit": layout["base_commit"],
            "layout_hash": layout["layout_hash"],
            "obs_size": int(artifact["layout"]["obs_size"]),
            "shop_lock_toggle_cap": artifact["layout"]["shop_lock_toggle_cap"],
            "shop_action_budget": artifact["layout"]["shop_action_budget"],
            "actions": int(artifact["layout"]["actions"]),
            "hidden_size": int(artifact["layout"]["hidden"]),
            "num_layers": int(artifact["layout"]["layers"]),
            "state_contract_version": layout["state_contract_version"],
            "state_contract_sha256": layout["state_contract_sha256"],
            "source_checkpoint": ckpt_path.name,
            "source_checkpoint_sha256": artifact["source_checkpoint"]["sha256"],
            "policy_file": policy_path.name,
            "policy_sha256": policy_sha256,
            "policy_bytes": policy_bytes,
            "compressed": bool(compress),
            "policy_gz_file": gz_file,
            "policy_gz_sha256": gz_sha256,
            "policy_gz_bytes": gz_bytes,
            "exported_at": exported_at,
        }
    )
    meta_path = out_dir / "policy.meta.json"
    _atomic_write_json(meta_path, meta_out)

    latest_path = None
    if update_latest:
        latest_path = policies_root / eff_run_id / "latest.json"
        latest_payload = {
            "schema_version": POLICY_META_SCHEMA_VERSION,
            "run_id": eff_run_id,
            "step": eff_step,
            "layout_hash": layout["layout_hash"],
            "obs_size": meta_out["obs_size"],
            "actions": meta_out["actions"],
            "hidden_size": meta_out["hidden_size"],
            "num_layers": meta_out["num_layers"],
            "policy_rel": f"{eff_step}/{policy_path.name}",
            "policy_gz_rel": f"{eff_step}/{gz_file}" if gz_file else None,
            "meta_rel": f"{eff_step}/{meta_path.name}",
            "exported_at": exported_at,
        }
        _atomic_write_json(latest_path, latest_payload)

    return {
        "ok": True,
        "run_id": eff_run_id,
        "step": eff_step,
        "out_dir": str(out_dir),
        "policy_path": str(policy_path),
        "policy_gz_path": str(out_dir / gz_file) if gz_file else None,
        "meta_path": str(meta_path),
        "latest_path": str(latest_path) if latest_path else None,
        "layout_hash": layout["layout_hash"],
        "obs_size": meta_out["obs_size"],
        "actions": meta_out["actions"],
        "policy_bytes": policy_bytes,
        "policy_gz_bytes": gz_bytes,
    }


def _finalized_checkpoints(ckpt_dir: Path) -> list[Path]:
    found: list[Path] = []
    if not ckpt_dir.is_dir():
        return found
    for entry in sorted(ckpt_dir.glob("*.bin")):
        name = entry.name
        if name.startswith(".") or ".tmp." in name or name.endswith(".tmp"):
            continue
        meta = Path(str(entry) + ".meta.json")
        if meta.is_file():
            found.append(entry)
    return found


def export_checkpoint_dir(
    puffer_dir: Path,
    ckpt_dir: Path,
    policies_root: Path,
    run_id: str,
    mode: str,
    hidden: int | None,
    layers: int | None,
    actions: int | None,
    compress: bool,
    bin_path: Path | None,
    skip_existing: bool,
    config_path: Path | None = None,
) -> dict[str, Any]:
    ckpts = _finalized_checkpoints(ckpt_dir)
    if not ckpts:
        return {"ok": True, "exported": [], "skipped": [], "total_checkpoints": 0}

    targets = [ckpts[-1]] if mode == "latest" else ckpts
    exported: list[dict[str, Any]] = []
    skipped: list[str] = []

    for ckpt in targets:
        ckpt_meta = json.loads(Path(str(ckpt) + ".meta.json").read_text(encoding="utf-8"))
        eff_run_id = run_id or str(ckpt_meta.get("run_id") or ckpt.parent.name)
        step = _resolve_step_label(ckpt, ckpt_meta, "")
        existing_meta = policies_root / eff_run_id / step / "policy.meta.json"
        if skip_existing and existing_meta.is_file():
            skipped.append(step)
            continue
        res = export_checkpoint_bundle(
            puffer_dir=puffer_dir,
            ckpt_path=ckpt,
            policies_root=policies_root,
            run_id=eff_run_id,
            step_label=step,
            hidden=hidden,
            layers=layers,
            actions=actions,
            compress=compress,
            update_latest=(ckpt == targets[-1]),
            bin_path=bin_path,
            config_path=config_path,
        )
        exported.append(res)

    return {
        "ok": True,
        "exported": exported,
        "skipped": skipped,
        "total_checkpoints": len(ckpts),
    }


def resolve_policy_paths(policy_or_dir: Path, meta_override: Path | None) -> tuple[Path, Path]:
    if policy_or_dir.is_dir():
        policy_path = policy_or_dir / "policy.json"
        if not policy_path.is_file():
            gz_path = policy_or_dir / "policy.json.gz"
            if gz_path.is_file():
                _atomic_write_bytes(policy_path, gzip.decompress(gz_path.read_bytes()))
        meta_path = meta_override or (policy_or_dir / "policy.meta.json")
        return policy_path, meta_path

    if policy_or_dir.suffix == ".gz":
        out_json = policy_or_dir.with_suffix("")
        if not out_json.is_file():
            _atomic_write_bytes(out_json, gzip.decompress(policy_or_dir.read_bytes()))
        meta_path = meta_override or (policy_or_dir.parent / "policy.meta.json")
        return out_json, meta_path

    meta_path = meta_override or (policy_or_dir.parent / "policy.meta.json")
    return policy_or_dir, meta_path


def verify_policy_bundle(
    puffer_dir: Path,
    policy_or_dir: Path,
    meta_override: Path | None,
    bin_path: Path | None,
    require_meta: bool,
) -> dict[str, Any]:
    policy_path, meta_path = resolve_policy_paths(policy_or_dir, meta_override)
    if not policy_path.is_file():
        raise RuntimeError(f"policy artifact not found: {policy_path}")

    layout = brotato_train_meta.read_layout(puffer_dir)
    bin_layout = _verify_against_binary(layout, bin_path, puffer_dir)

    artifact = json.loads(policy_path.read_text(encoding="utf-8"))
    art_layout = artifact.get("layout") or {}
    art_obs = int(art_layout.get("obs_size", -1))
    art_actions = int(art_layout.get("actions", -1))
    errors: list[str] = []

    if art_obs != int(layout["obs_size"]):
        errors.append(f"artifact obs_size={art_obs} != local={layout['obs_size']}")
    if art_actions != int(layout["actions"]):
        errors.append(f"artifact actions={art_actions} != local={layout['actions']}")

    meta: dict[str, Any] | None = None
    if meta_path.is_file():
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
        meta_obs = int(meta.get("obs_size", -1))
        meta_actions = int(meta.get("actions", -1))
        hash_ok, _ = brotato_train_meta.check_layout_hash_compatible(
            meta.get("layout_hash"),
            meta_obs,
            meta_actions,
            str(layout["layout_hash"]),
            int(layout["obs_size"]),
            int(layout["actions"]),
        )
        if not hash_ok:
            errors.append(
                f"meta layout_hash={meta.get('layout_hash')} != local={layout['layout_hash']}"
            )
        if meta_obs != int(layout["obs_size"]):
            errors.append(f"meta obs_size={meta.get('obs_size')} != local={layout['obs_size']}")
        if meta_actions != int(layout["actions"]):
            errors.append(f"meta actions={meta.get('actions')} != local={layout['actions']}")
        expected_sha = meta.get("policy_sha256")
        if expected_sha:
            actual_sha = _sha256_file(policy_path)
            if actual_sha != expected_sha:
                errors.append(f"policy.json sha256 mismatch: actual={actual_sha} != meta={expected_sha}")
    elif require_meta:
        errors.append(f"policy metadata missing: {meta_path}")

    if errors:
        raise RuntimeError("policy verification failed: " + "; ".join(errors))

    return {
        "ok": True,
        "policy_path": str(policy_path),
        "meta_path": str(meta_path) if meta is not None else None,
        "layout_hash": layout["layout_hash"],
        "obs_size": art_obs,
        "actions": art_actions,
        "hidden_size": int(art_layout.get("hidden", 0)),
        "num_layers": int(art_layout.get("layers", 0)),
        "binary_verified": bin_layout is not None,
    }


def _rclone_remote_spec(remote: str, drive_root: str, rel_path: str) -> str:
    clean_root = drive_root.strip("/")
    clean_rel = rel_path.strip("/")
    joined = f"{clean_root}/{clean_rel}" if clean_root else clean_rel
    return f"{remote}:{joined}"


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


def _run_rclone(rclone_bin: str, args: list[str], check: bool) -> subprocess.CompletedProcess[str]:
    resolved = _resolve_rclone_bin(rclone_bin)
    try:
        return subprocess.run(
            [resolved, *args],
            capture_output=True,
            text=True,
            check=check,
        )
    except FileNotFoundError as exc:
        raise RuntimeError(
            f"rclone binary not found: {resolved} "
            f"(install rclone and configure remote '{DEFAULT_RCLONE_REMOTE}' via `rclone config`)"
        ) from exc


def list_remote_policies(
    source: str,
    remote: str,
    drive_root: str,
    run_id: str,
    rclone_bin: str,
) -> dict[str, Any]:
    subpath = f"{DEFAULT_POLICIES_SUBDIR}/{run_id}" if run_id else DEFAULT_POLICIES_SUBDIR
    if source == "local":
        target = Path(drive_root) / subpath
        if not target.is_dir():
            return {"ok": True, "source": "local", "target": str(target), "exists": False, "entries": []}
        entries = sorted(p.name for p in target.iterdir() if p.is_dir())
        return {"ok": True, "source": "local", "target": str(target), "exists": True, "entries": entries}

    if source != "rclone":
        raise ValueError(f"unsupported source '{source}'; expected rclone|local")

    spec = _rclone_remote_spec(remote, drive_root, subpath)
    res = _run_rclone(rclone_bin, ["lsf", "--dirs-only", spec], check=False)
    if res.returncode != 0:
        err = res.stderr.strip()
        if "directory not found" in err.lower():
            return {"ok": True, "source": "rclone", "target": spec, "exists": False, "entries": []}
        raise RuntimeError(f"failed to list {spec}: {err}")
    entries = sorted(line.strip().rstrip("/") for line in res.stdout.splitlines() if line.strip())
    return {"ok": True, "source": "rclone", "target": spec, "exists": True, "entries": entries}


def _fetch_from_rclone(
    rclone_bin: str,
    remote: str,
    drive_root: str,
    run_id: str,
    step: str,
    dest_dir: Path,
) -> tuple[str, Path]:
    eff_step = step
    if eff_step == "latest":
        latest_spec = _rclone_remote_spec(remote, drive_root, f"{DEFAULT_POLICIES_SUBDIR}/{run_id}/latest.json")
        res = _run_rclone(rclone_bin, ["cat", latest_spec], check=False)
        if res.returncode != 0:
            raise RuntimeError(f"failed to read {latest_spec}: {res.stderr.strip()}")
        latest_doc = json.loads(res.stdout)
        eff_step = str(latest_doc["step"])

    step_dest = dest_dir / run_id / eff_step
    step_dest.mkdir(parents=True, exist_ok=True)
    remote_dir = _rclone_remote_spec(remote, drive_root, f"{DEFAULT_POLICIES_SUBDIR}/{run_id}/{eff_step}")

    meta_spec = f"{remote_dir}/policy.meta.json"
    res_meta = _run_rclone(rclone_bin, ["copyto", meta_spec, str(step_dest / "policy.meta.json")], check=False)
    if res_meta.returncode != 0:
        raise RuntimeError(f"failed to download {meta_spec}: {res_meta.stderr.strip()}")

    meta = json.loads((step_dest / "policy.meta.json").read_text(encoding="utf-8"))
    gz_name = meta.get("policy_gz_file")
    if gz_name:
        gz_spec = f"{remote_dir}/{gz_name}"
        gz_dst = step_dest / gz_name
        res_gz = _run_rclone(rclone_bin, ["copyto", gz_spec, str(gz_dst)], check=False)
        if res_gz.returncode == 0:
            return eff_step, step_dest

    policy_name = str(meta.get("policy_file") or "policy.json")
    pol_spec = f"{remote_dir}/{policy_name}"
    res_pol = _run_rclone(rclone_bin, ["copyto", pol_spec, str(step_dest / policy_name)], check=False)
    if res_pol.returncode != 0:
        raise RuntimeError(f"failed to download {pol_spec}: {res_pol.stderr.strip()}")
    return eff_step, step_dest


def _fetch_from_local(
    drive_root: Path,
    run_id: str,
    step: str,
    dest_dir: Path,
) -> tuple[str, Path]:
    run_src = drive_root / DEFAULT_POLICIES_SUBDIR / run_id
    if not run_src.is_dir():
        raise RuntimeError(f"local policies directory not found: {run_src}")

    eff_step = step
    if eff_step == "latest":
        latest_file = run_src / "latest.json"
        if not latest_file.is_file():
            raise RuntimeError(f"latest.json not found under {run_src}")
        eff_step = str(json.loads(latest_file.read_text(encoding="utf-8"))["step"])

    step_src = run_src / eff_step
    if not step_src.is_dir():
        raise RuntimeError(f"step directory not found: {step_src}")

    meta_src = step_src / "policy.meta.json"
    if not meta_src.is_file():
        raise RuntimeError(f"policy.meta.json not found: {meta_src}")

    step_dest = dest_dir / run_id / eff_step
    step_dest.mkdir(parents=True, exist_ok=True)
    _atomic_copy(meta_src, step_dest / "policy.meta.json")

    meta = json.loads(meta_src.read_text(encoding="utf-8"))
    gz_name = meta.get("policy_gz_file")
    if gz_name and (step_src / gz_name).is_file():
        _atomic_copy(step_src / gz_name, step_dest / gz_name)
    else:
        policy_name = str(meta.get("policy_file") or "policy.json")
        pol_src = step_src / policy_name
        if not pol_src.is_file():
            raise RuntimeError(f"policy artifact not found: {pol_src}")
        _atomic_copy(pol_src, step_dest / policy_name)
    return eff_step, step_dest


def fetch_and_verify_policy(
    puffer_dir: Path,
    source: str,
    remote: str,
    drive_root: str,
    run_id: str,
    step: str,
    dest_dir: Path,
    rclone_bin: str,
    bin_path: Path | None,
) -> dict[str, Any]:
    if source == "rclone":
        eff_step, step_dest = _fetch_from_rclone(
            rclone_bin=rclone_bin,
            remote=remote,
            drive_root=drive_root,
            run_id=run_id,
            step=step,
            dest_dir=dest_dir,
        )
    elif source == "local":
        eff_step, step_dest = _fetch_from_local(
            drive_root=Path(drive_root),
            run_id=run_id,
            step=step,
            dest_dir=dest_dir,
        )
    else:
        raise ValueError(f"unsupported source '{source}'; expected rclone|local")

    meta_path = step_dest / "policy.meta.json"
    meta = json.loads(meta_path.read_text(encoding="utf-8"))
    policy_name = str(meta.get("policy_file") or "policy.json")
    policy_path = step_dest / policy_name
    gz_name = meta.get("policy_gz_file")

    if gz_name and (step_dest / gz_name).is_file():
        gz_path = step_dest / gz_name
        expected_gz_sha = meta.get("policy_gz_sha256")
        if expected_gz_sha:
            actual_gz_sha = _sha256_file(gz_path)
            if actual_gz_sha != expected_gz_sha:
                raise RuntimeError(
                    f"compressed policy sha256 mismatch: actual={actual_gz_sha} != meta={expected_gz_sha}"
                )
        _atomic_write_bytes(policy_path, gzip.decompress(gz_path.read_bytes()))

    verified = verify_policy_bundle(
        puffer_dir=puffer_dir,
        policy_or_dir=policy_path,
        meta_override=meta_path,
        bin_path=bin_path,
        require_meta=True,
    )
    verified.update(
        {
            "source": source,
            "run_id": run_id,
            "step": eff_step,
            "step_dir": str(step_dest),
        }
    )
    return verified


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Export, fetch, and verify Brotato RL policy artifacts between Colab/Drive and local WSL."
    )
    parser.add_argument("--puffer-dir", default=str(PUFFER_ROOT))
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_exp = sub.add_parser("export", help="Validate and export one checkpoint to policies/<run_id>/<step>/")
    p_exp.add_argument("--checkpoint", required=True)
    p_exp.add_argument("--config", type=Path)
    p_exp.add_argument("--policies-root", required=True)
    p_exp.add_argument("--run-id", default="")
    p_exp.add_argument("--step", default="")
    p_exp.add_argument("--hidden", type=int, default=None)
    p_exp.add_argument("--layers", type=int, default=None)
    p_exp.add_argument("--actions", type=int, default=None)
    p_exp.add_argument("--bin-path", default="")
    p_exp.add_argument("--compress", action=argparse.BooleanOptionalAction, default=True)
    p_exp.add_argument("--update-latest", action=argparse.BooleanOptionalAction, default=True)

    p_dir = sub.add_parser("export-dir", help="Export latest or all finalized checkpoints in a directory")
    p_dir.add_argument("--ckpt-dir", required=True)
    p_dir.add_argument("--config", type=Path)
    p_dir.add_argument("--policies-root", required=True)
    p_dir.add_argument("--run-id", default="")
    p_dir.add_argument("--mode", choices=("latest", "all"), default="latest")
    p_dir.add_argument("--hidden", type=int, default=None)
    p_dir.add_argument("--layers", type=int, default=None)
    p_dir.add_argument("--actions", type=int, default=None)
    p_dir.add_argument("--bin-path", default="")
    p_dir.add_argument("--compress", action=argparse.BooleanOptionalAction, default=True)
    p_dir.add_argument("--skip-existing", action=argparse.BooleanOptionalAction, default=True)

    p_fetch = sub.add_parser("fetch", help="Download policy artifact from Drive (rclone/local) and verify layout_hash")
    p_fetch.add_argument("--run-id", required=True)
    p_fetch.add_argument("--step", default="latest")
    p_fetch.add_argument("--source", choices=("rclone", "local"), default="rclone")
    p_fetch.add_argument("--remote", default=os.environ.get("BROTATO_DRIVE_REMOTE", DEFAULT_RCLONE_REMOTE))
    p_fetch.add_argument("--drive-root", default=DEFAULT_DRIVE_ROOT)
    p_fetch.add_argument("--dest-dir", default=str(default_local_policies_dir()))
    p_fetch.add_argument("--rclone-bin", default="rclone")
    p_fetch.add_argument("--bin-path", default="")

    p_ver = sub.add_parser("verify", help="Verify local policy.json and policy.meta.json against live/compiled layout")
    p_ver.add_argument("--policy", required=True)
    p_ver.add_argument("--meta", default="")
    p_ver.add_argument("--bin-path", default="")
    p_ver.add_argument("--require-meta", action=argparse.BooleanOptionalAction, default=True)

    p_ls = sub.add_parser("list", help="List available policy runs or steps on Drive (rclone/local)")
    p_ls.add_argument("--run-id", default="")
    p_ls.add_argument("--source", choices=("rclone", "local"), default="rclone")
    p_ls.add_argument("--remote", default=os.environ.get("BROTATO_DRIVE_REMOTE", DEFAULT_RCLONE_REMOTE))
    p_ls.add_argument("--drive-root", default=DEFAULT_DRIVE_ROOT)
    p_ls.add_argument("--rclone-bin", default="rclone")

    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    puffer_dir = Path(args.puffer_dir).resolve()
    bin_path = Path(args.bin_path).resolve() if getattr(args, "bin_path", "") else None

    if args.cmd == "export":
        res = export_checkpoint_bundle(
            puffer_dir=puffer_dir,
            ckpt_path=Path(args.checkpoint).resolve(),
            policies_root=Path(args.policies_root).resolve(),
            run_id=args.run_id,
            step_label=args.step,
            hidden=args.hidden,
            layers=args.layers,
            actions=args.actions,
            compress=bool(args.compress),
            update_latest=bool(args.update_latest),
            bin_path=bin_path,
            config_path=args.config,
        )
        print(json.dumps(res, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "export-dir":
        res = export_checkpoint_dir(
            puffer_dir=puffer_dir,
            ckpt_dir=Path(args.ckpt_dir).resolve(),
            policies_root=Path(args.policies_root).resolve(),
            run_id=args.run_id,
            mode=args.mode,
            hidden=args.hidden,
            layers=args.layers,
            actions=args.actions,
            compress=bool(args.compress),
            bin_path=bin_path,
            skip_existing=bool(args.skip_existing),
            config_path=args.config,
        )
        print(json.dumps(res, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "fetch":
        res = fetch_and_verify_policy(
            puffer_dir=puffer_dir,
            source=args.source,
            remote=args.remote,
            drive_root=args.drive_root,
            run_id=args.run_id,
            step=args.step,
            dest_dir=Path(args.dest_dir).resolve(),
            rclone_bin=args.rclone_bin,
            bin_path=bin_path,
        )
        print(json.dumps(res, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "verify":
        res = verify_policy_bundle(
            puffer_dir=puffer_dir,
            policy_or_dir=Path(args.policy).resolve(),
            meta_override=Path(args.meta).resolve() if args.meta else None,
            bin_path=bin_path,
            require_meta=bool(args.require_meta),
        )
        print(json.dumps(res, indent=2, ensure_ascii=False))
        return 0

    if args.cmd == "list":
        res = list_remote_policies(
            source=args.source,
            remote=args.remote,
            drive_root=args.drive_root,
            run_id=args.run_id,
            rclone_bin=args.rclone_bin,
        )
        print(json.dumps(res, indent=2, ensure_ascii=False))
        return 0

    return 2


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (RuntimeError, ValueError, export_policy.ExportError) as exc:
        print(f"brotato_policy_io: {exc}", file=sys.stderr)
        raise SystemExit(1)
