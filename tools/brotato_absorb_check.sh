#!/usr/bin/env bash
set -euo pipefail
export BROTATO_GAME_ROOT="${BROTATO_GAME_ROOT:-$HOME/game/v1.2.0.7/recovered}"
export BROTATO_GODOT="${BROTATO_GODOT:-${BROTATO_TEST_ENGINE:-$HOME/tools/bin/godot-3.7-dev1}}"
BROTATO_GAME_ROOT=$(realpath -m "$BROTATO_GAME_ROOT")
BROTATO_GODOT=$(realpath -m "$BROTATO_GODOT")
cd "$(dirname "$0")/../Pufferlib"
export BROTATO_TEST_ENGINE="$BROTATO_GODOT" BROTATO_GODOT3="$BROTATO_GODOT"
export BROTATO_TEST_NO_CUDA=1 PYTHONDONTWRITEBYTECODE=1
unset BROTATO_TEST_NO_ENGINE
exec python3 -u - <<'PY'
import os
import re
import shutil
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, "tests/accept")
import accept

root = Path(os.environ["BROTATO_GAME_ROOT"]).resolve()
engine = Path(os.environ["BROTATO_GODOT"]).resolve()
if not (root / "project.godot").is_file():
    sys.exit(f"缺少 Godot 工程 {root}")
if not engine.is_file() or not os.access(engine, os.X_OK) or not shutil.which("uv"):
    sys.exit(f"请检查 uv 和 Godot 可执行文件 {engine}")

out = Path("build/absorb").resolve()
out.mkdir(parents=True, exist_ok=True)
accept.OUT = str(out)
report = []
print(f"工程 {root}\n日志 {out}\n运行 {len(accept.EXTRACTORS)} 个提取器并重新生成状态字段表")
gaps = accept.check_regen(str(root), report)
try:
    consumers = accept.check_consumers(accept.REPO)
    gaps.update(consumers)
    new = consumers - set(accept.read_lines("gaps.txt"))
    report.append(("consumers", not new, f"{len(consumers)} 条记录，新增 {len(new)} 条"))
except (OSError, ValueError) as error:
    report.append(("consumers", False, str(error)))
accept.check_gaps(gaps, report)
accept.check_rng(str(root), report)

tests = {p.stem for p in Path("tests").glob("test_brotato_*oracle*.py")}
required = ("character", "combat", "economy", "enemy", "enemy_motion", "item", "player_frames", "schedule", "summons")
tests.update(f"test_brotato_{name}_oracle" for name in required)
tests.add("test_brotato_weapon_godot_oracles")
tests.update(f"test_brotato_{name}" for name in ("rng", "player_visual", "bridge_obs_parity"))
targets = [f"tests/{name}.py" for name in sorted(tests)]
targets.append("tests/test_brotato_policy_export.py::test_godot_forward_matches_the_reference")
xml = out / "oracle.xml"
xml.unlink(missing_ok=True)
characters = Path("build/oracle/character_start_report.md")
characters.unlink(missing_ok=True)
prefix = ["xvfb-run", "-a"] if not os.getenv("DISPLAY") and shutil.which("xvfb-run") else []
print(f"运行 {len(targets)} 组 Godot 差分与桥接测试")
rc = accept.run([*prefix, "uv", "run", "--no-project", "--with", "pytest", "--with", "numpy",
                 "python", "-m", "pytest", "-q", "-rfs", f"--junitxml={xml}", *targets], out / "oracle.log")
cases = ET.parse(xml).findall(".//testcase") if xml.exists() else []
for target in targets:
    name = Path(target.split("::")[0]).stem
    rows = [r for r in cases if name in r.get("classname", "").split(".")]
    passed = sum(all(r.find(tag) is None for tag in ("error", "failure", "skipped")) for r in rows)
    label = "rng_oracle" if name == "test_brotato_rng" else name.removeprefix("test_brotato_")
    report.append((label, bool(rows) and passed == len(rows), f"{passed}/{len(rows)} 通过"))
report.append(("pytest", rc == 0, f"退出码 {rc}，详见 {out / 'oracle.log'}"))
match = re.search(r"supported (\d+) / (\d+), mismatching (\d+)", characters.read_text()) if characters.exists() else None
floor = accept.read_int("oracle_characters.txt")
matched = int(match[1]) - int(match[3]) if match else 0
report.append(("characters", bool(match) and matched == int(match[2]) and matched >= floor,
               f"{matched} 名角色开局一致，基线 {floor}"))
print("\n检查项目                        结果  范围")
for name, ok, detail in report:
    print(f"{name:28}  {'PASS' if ok else 'FAIL'}  {detail}")
passed = all(ok for _, ok, _ in report)
print("result:", "PASS" if passed else "FAIL")
sys.exit(0 if passed else 1)
PY
