from pathlib import Path
import re

import pytest

from tests.accept.effect_consumers import check_consumers, effect_rows, registry, runtime


ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / "ocean/brotato"
DOC = ROOT.parent / "docs/brotato_effect_consumers.md"


def test_effect_audit():
    table = (CORE / "brotato_item_effects.h").read_text(encoding="utf-8")
    rows = list(effect_rows(table))
    assert rows
    with pytest.raises(ValueError):
        list(effect_rows(table.replace("/* [0] ", "/* [missing] ", 1)))
    symbols, functions = runtime(CORE)
    assert "BT_ITEMEFF_EFFECT" not in symbols
    assert "BT_ISTR_NONE" not in symbols
    assert "bt_character_starting_apply" in functions
    document = DOC.read_text(encoding="utf-8")
    tests = {p.name for p in (ROOT / "tests").glob("test_brotato_*")}
    with pytest.raises(ValueError):
        registry(document, functions - {"bt_character_starting_apply"}, tests)
    with pytest.raises(ValueError):
        registry(document, functions, tests - {"test_brotato_characters.cpp"})
    with pytest.raises(ValueError):
        registry(document.replace("fog_viewport.gd:60", ""), functions, tests)
    gaps = check_consumers(ROOT)
    pending = {line.split(" | ")[1] for line in document.splitlines() if " | 未实现 | " in line}
    actual = {re.search(r"res://(\S+) #", gap)[1] for gap in gaps}
    assert actual <= pending
    assert all("/characters/" in path for path in pending - actual)
