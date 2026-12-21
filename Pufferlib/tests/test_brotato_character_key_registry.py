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


def test_descriptive_character_key_registry_records_source_evidence():
    evidence, _test_name = extract_characters.DESCRIPTIVE_EFFECT_KEYS["burn_weapon"]
    assert "player_run_data.gd:568" in evidence
    assert "run_data.gd:2044-2048" in evidence
    assert "item_popup.gd:213-217" in evidence
