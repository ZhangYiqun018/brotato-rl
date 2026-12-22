from collections import Counter
from pathlib import Path
import re


def effect_rows(table):
    count = int(re.search(r"#define BT_NITEM_EFF_ROWS\s+(\d+)", table)[1])
    classes = {int(i): name for name, i in re.findall(r"#define BT_ITEMEFF_(\w+)\s+(\d+)\b", table)}
    keys = {int(i): name for name, i in re.findall(r"#define BT_ISTR_(\w+)\s+(\d+)\b", table)}
    pattern = r"/\* \[(\d+)\] (\w+)\s+<- res://(\S+) \*/\s*\{\s*(\d+),[^\n]*\n\s*(\d+),"
    rows = re.findall(pattern, table)
    if [int(row[0]) for row in rows] != list(range(count)):
        raise ValueError("BT_ITEM_EFF_ROWS 行号不连续或表格式已改变")
    for index, name, path, opcode, key in rows:
        yield index, path, name, classes[int(opcode)], keys[int(key)]


def runtime(core):
    symbols = set()
    functions = set()
    tokens = re.compile(r"[{}]|\bBT_(?:ITEMEFF|ISTR)_\w+\b")
    for source in core.iterdir():
        if source.suffix not in {".h", ".cu", ".cuh", ".c", ".cpp"}:
            continue
        code = source.read_text(encoding="utf-8")
        code = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"', ' ', code, flags=re.S)
        code = re.sub(r"^\s*#.*$", "", code, flags=re.M)
        for match in re.finditer(r"^\s*(?:BT_HOST_ONLY\()?[ \w*]+\b(bt_\w+)\s*\([^;{}]*\)\s*\{", code, re.M):
            functions.add(match[1])
            depth = 1
            for token in tokens.finditer(code, match.end()):
                if token[0] == "{":
                    depth += 1
                elif token[0] == "}":
                    depth -= 1
                    if not depth:
                        break
                else:
                    symbols.add(token[0])
    symbols.difference_update({"BT_ITEMEFF_EFFECT", "BT_ISTR_NONE"})
    return symbols, functions


def registry(document, functions, tests):
    registered = Counter()
    for line in document.splitlines():
        if not re.match(r"^\| \d+ \|", line):
            continue
        _, path, name, key, source, status, function, test = map(str.strip, line.strip("|").split("|"))
        if status == "未实现":
            continue
        if status == "无运行时读取":
            if not re.search(r"\.gd:\d+ .+", source):
                raise ValueError(f"{path} 缺少读取范围及依据")
        elif status in {"已有", "本次实现"}:
            if function not in functions or test not in tests:
                raise ValueError(f"{path} 未找到函数 {function} 或测试文件 {test}")
        else:
            raise ValueError(f"{path} 登记状态异常 {status}")
        registered[path, name, key] += 1
    return registered


def check_consumers(repo):
    root = Path(repo).resolve()
    core = root / "ocean/brotato"
    symbols, functions = runtime(core)
    tests = {p.name for p in (root / "tests").glob("test_brotato_*") if p.suffix in {".cpp", ".py"}}
    document = (root.parent / "docs/brotato_effect_consumers.md").read_text(encoding="utf-8")
    registered = registry(document, functions, tests)
    table = (core / "brotato_item_effects.h").read_text(encoding="utf-8")
    gaps = set()
    occurrences = Counter()
    for _, path, name, opcode, key in effect_rows(table):
        if f"BT_ITEMEFF_{opcode}" in symbols or f"BT_ISTR_{key}" in symbols:
            continue
        row = path, name, key
        occurrences[row] += 1
        if occurrences[row] > registered[row]:
            gaps.add(f"effect_consumers: gap: unmodeled {name} key={key} (res://{path} #{occurrences[row]})")
    return gaps
