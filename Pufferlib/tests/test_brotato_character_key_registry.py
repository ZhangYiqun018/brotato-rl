from pathlib import Path
import re

from ocean.brotato import extract_characters


ROOT = Path(__file__).resolve().parents[1]


def test_character_key_registry_points_to_core_functions():
    source = "\n".join(p.read_text(encoding="utf-8") for p in (ROOT / "ocean" / "brotato").glob("*.h"))
    entries = dict(extract_characters.IMPLEMENTED_EFFECT_KEYS)
    entries.update(extract_characters.IMPLEMENTED_CUSTOM_KEYS)
    missing = sorted({fn for fn, _test in entries.values()
                      if not re.search(r"\b%s\s*\(" % re.escape(fn), source)})
    assert not missing, "character key registry references missing core functions: %s" % missing
