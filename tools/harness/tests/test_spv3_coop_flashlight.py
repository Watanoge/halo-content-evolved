"""SPV3 co-op flashlight toggle, arming, and OpenSauce unit_data HS regression tests."""
import re
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import build, function, read, run


def _generated():
    os_hs = read("port/linux/game/opensauce_hs.c")
    coop = read("port/linux/game/spv3_coop.c")
    parts = [
        function(os_hs, "opensauce_hs_object_data_set_real_evaluate"),
        function(os_hs, "opensauce_hs_unit_data_get_real_evaluate"),
        function(os_hs, "opensauce_hs_unit_data_set_real_evaluate"),
        function(coop, "spv3_primary_ability_bit"),
        function(coop, "spv3_mask_uses_flashlight_toggle"),
        function(coop, "spv3_arm_script_flashlight_toggle"),
        function(coop, "spv3_flood_auto_light_active"),
        function(coop, "spv3_coop_handle_request"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize("case", ["opensauce-real-keys", "coop-light-toggle-and-arm"])
def test_spv3_coop_flashlight_logic(case):
    status, output = run(build("spv3_coop_flashlight", _generated()), case)
    assert status == 0, output


def test_modern_spots_and_coop_client_flashlight_wiring():
    spots = read("port/linux/game/modern_spots.inl")
    assert re.search(
        r"unit->unit\.integrated_light_power\s*<=\s*0\.f\s*&&\s*unit->unit\.seat_power\[0\]\s*<=\s*0\.f",
        spots,
    ), "modern_flashlight_include must recognize driver_seat_power (seat_power[0]) flashlights"

    coop = read("port/linux/game/spv3_coop.c")
    assert "unit->object.parent_object_index == NONE" in coop
    assert "SET_FLAG(u->unit.flags, _unit_integrated_light_on_bit, on)" in coop
    assert "u->unit.integrated_light_power = on ? 1.0f : 0.0f;" in coop
    assert "memcmp(spv3_coop.last_sent_flashlight_on, spv3_coop.flashlight_on" in coop
