"""SPV3.4 Evolved guards: missing SPV3 map refusal and active_camouflage clamping."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import build, function, read, run


def _generated():
    main_c = read("source/main/main.c")
    parts = [
        function(main_c, "main_spv3_clean_map_leaf"),
        function(main_c, "main_resolve_spv3_bare_map_name"),
        function(main_c, "main_spv3_reject_missing_map"),
        function(main_c, "main_set_map_name"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    [
        "missing-spv3-map-menu",
        "missing-spv3-map-ingame",
        "present-spv3-map-routes",
        "non-spv3-mode-untouched",
    ],
)
def test_main_set_map_name_spv3_guards(case):
    status, output = run(build("spv3_evolved_guards", _generated()), case)
    assert status == 0, output


def test_active_camouflage_render_and_light_clamps():
    render_objects = read("source/render/render_objects.c")
    assert "model_effect.intensity = MIN(unit->unit.active_camouflage, 1.0f);" in render_objects
    assert "shadow_intensity = (1.f - MIN(unit->unit.active_camouflage, 1.f)) * level_of_detail;" in render_objects

    fp_weapons = read("source/interface/first_person_weapons.c")
    assert "model_effect.intensity= MIN(unit->unit.active_camouflage, 1.0f);" in fp_weapons

    object_lights = read("source/objects/object_lights.c")
    assert "lens_flare_scale = 1.0f - MIN(parent_unit->unit.active_camouflage, 1.0f);" in object_lights

    opensauce_hs = read("port/linux/game/opensauce_hs.c")
    assert "unit->unit.active_camouflage = val < 0.0f ? 0.0f : val;" in opensauce_hs
