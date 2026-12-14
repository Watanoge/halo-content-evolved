"""Custom Edition scenarios above stock placement limits keep object_names and reject dangling ones cleanly."""
import re
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import build, function, read, run


@pytest.mark.parametrize("field", [
    "scenery", "bipeds", "vehicles", "equipment",
    "weapons", "machines", "controls", "light_fixtures", "sound_scenery",
])
def test_dynamic_scenario_blocks_allow_tool_counts(field):
    schema = read("port/linux/game/tag_schema_scenario.c")
    pattern = rf"TAG_SCHEMA_TOOL_BLOCK\(\s*struct\s+scenario\s*,\s*{re.escape(field)}\b"
    assert re.search(pattern, schema), f"scenario.{field} must use TAG_SCHEMA_TOOL_BLOCK"


@pytest.mark.parametrize("case", ["scenery-over-2000", "dangling-object-name"])
def test_object_name_beyond_stock_scenery_and_none_guard(case):
    code = function(read("port/linux/game/tag_schema_scenario.c"), "scenario_check_object_names")
    code += "\n" + function(read("source/hs/hs_compile.c"), "hs_parse_object_name")
    status, output = run(build("scenario_scenery_tool_limit", (("under_test.inc", code),)), case)
    assert status == 0, output


def test_cutscene_flag_name_holds_31_chars_plus_nul():
    defs = read("source/scenario/scenario_definitions.h")
    m = re.search(r"struct\s+scenario_cutscene_flag\s*\{([^}]*)\}", defs, re.S)
    assert m, "struct scenario_cutscene_flag not found"
    body = m.group(1)
    assert re.search(r"char\s+name\[\s*TAG_STRING_LENGTH\s*\+\s*1\s*\]", body), (
        "scenario_cutscene_flag.name must be 32 bytes (TAG_STRING_LENGTH + 1) so 31-char flag names are not truncated by tag_validate"
    )


def test_opensauce_bit_toggle_and_runtime_vector_set_signatures():
    hs = read("source/hs/hs.c")
    m_bit = re.search(r"os_bit_toggle_definition\s*=\s*\{(.*?)\};", hs, re.S)
    assert m_bit, "os_bit_toggle_definition not found"
    assert '"bit_toggle"' in m_bit.group(1)
    assert re.search(r",\s*3,\s*\{\s*_hs_type_long_integer\s*\}", m_bit.group(1))
    assert re.search(r"\{\s*_hs_type_short_integer\s*,\s*_hs_type_boolean\s*\}", m_bit.group(1))

    m_vec = re.search(r"os_runtime_vector_set_definition\s*=\s*\{(.*?)\};", hs, re.S)
    assert m_vec, "os_runtime_vector_set_definition not found"
    assert '"runtime_vector_set"' in m_vec.group(1)
    assert re.search(r",\s*5,\s*\{\s*_hs_type_short_integer\s*\}", m_vec.group(1))
    assert re.search(r"\{\s*_hs_type_string\s*,\s*_hs_type_real\s*,\s*_hs_type_real\s*,\s*_hs_type_real\s*\}", m_vec.group(1))
