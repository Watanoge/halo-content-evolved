"""SPV3.4 Goal 2 (Visor 13-bitmap, DOOM/Photo Mode, Presets, Volumetrics, SSR) regression tests."""
import re
import sys
import xml.etree.ElementTree as ET
import zlib
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import ROOT, build, enum_with, function, read, run, structure


def _extract_decl(source, pattern):
    m = re.search(pattern, source, re.M | re.S)
    if not m:
        raise LookupError(f"declaration not found: {pattern}")
    return m.group(0)


def _generated():
    vm_h = read("port/linux/game/spv3_viewmodels.h")
    vm_c = read("port/linux/game/spv3_viewmodels.c")
    menu_inl = read("port/linux/game/custom_edition_menu_settings.inl")
    parts = [
        enum_with(vm_h, "SPV3_VIEWMODEL_MAX_ENTRIES"),
        structure(vm_h, "spv3_viewmodel_entry"),
        structure(vm_h, "spv3_viewmodel_table"),
        structure(vm_c, "spv3_vm_mem_stream"),
        function(vm_c, "spv3_vm_stricmp"),
        function(vm_c, "spv3_vm_find_tag_ci"),
        function(vm_c, "spv3_vm_decode_entities"),
        function(vm_c, "spv3_vm_parse_real_element"),
        function(vm_c, "spv3_vm_read_cb"),
        function(vm_c, "spv3_vm_write_cb"),
        function(vm_c, "spv3_viewmodels_parse_xml"),
        function(vm_c, "spv3_viewmodels_parse_compressed"),
        function(vm_c, "spv3_viewmodels_lookup"),
        function(vm_c, "spv3_vm_is_spv3_context"),
        function(vm_c, "spv3_vm_refresh_flags"),
        function(vm_c, "spv3_photo_mode_active"),
        function(vm_c, "spv3_doom_mode_active"),
        function(vm_c, "spv3_cinematic_bars_hidden"),
        enum_with(menu_inl, "V_SPV3_PRESET"),
        structure(menu_inl, "spv3_preset_tier"),
        _extract_decl(menu_inl, r"static struct spv3_preset_tier const spv3_preset_tiers\[6\]\s*=\s*\{.*?\};"),
        function(menu_inl, "spv3_preset_apply_choices"),
        function(menu_inl, "video_spv3_is_quality_choice"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    [
        "viewmodel-xml-parse-and-lookup",
        "viewmodel-utf16-and-inflate-errors",
        "spv3-mode-isolation-and-precedence",
        "spv3-quality-presets",
    ],
)
def test_spv3_goal2_unit_logic(case):
    status, output = run(build("spv3_goal2", _generated()), case)
    assert status == 0, output


def test_real_doom_and_photo_bin_archives_if_present():
    maps_dir = ROOT / "build" / "windows" / "spv34_maps"
    doom_bin = maps_dir / "doom.bin"
    photo_bin = maps_dir / "photo.bin"
    if not doom_bin.exists():
        pytest.skip("build/windows/spv34_maps/doom.bin not staged in workspace")

    for bin_path in (doom_bin, photo_bin):
        assert bin_path.exists(), f"missing {bin_path}"
        raw = zlib.decompress(bin_path.read_bytes(), -15)
        text = raw.decode("utf-16")
        root = ET.fromstring(text)
        weapons = root.findall("Weapon")
        assert len(weapons) >= 30, f"expected >= 30 weapon entries in {bin_path.name}"
        if bin_path.name == "doom.bin":
            gl = next((w for w in weapons if (w.findtext("Name") or "") == "Picked up a M310 Grenade Launcher"), None)
            assert gl is not None and float(gl.findtext("Position/J")) < 0.0


def test_spv3_goal2_config_docs_extractor_wiring():
    cfg = read("port/linux/src/port_config.c")
    readme = read("port/linux/README.md")
    for key in (
        "spv3.preset",
        "spv3.adaptive_hdr",
        "spv3.deband",
        "spv3.visr_thermal",
        "spv3.cinematic_bars",
        "spv3.doom_mode",
        "spv3.photo_mode",
        "spv3.volumetric",
        "spv3.ssr",
    ):
        assert key in cfg, f"missing config definition: {key}"
        assert key in readme, f"missing README documentation: {key}"

    ext = read("port/linux/src/spv3_extractor.c")
    assert "doom.bin" in ext and "photo.bin" in ext
    assert "SPV3_ENTRY_DATA" in ext


def test_spv3_goal2_render_hud_shader_and_isolation_wiring():
    os_hs = read("port/linux/game/opensauce_hs.c")
    assert "cmt\\\\postprocess\\\\gameplay\\\\spv3_2_hud_visor_fx\\\\" in os_hs
    assert "opensauce_visor_bitmap_names[OPENSAUCE_VISOR_LAYER_COUNT]" in os_hs
    assert "visr_thermal_enabled" in os_hs

    xgpu_post = read("port/linux/src/xgpu_post.c")
    assert "spv3_volumetric_source" in xgpu_post
    assert "spv3_ssr_source" in xgpu_post
    assert "spv3_visor_source" in xgpu_post
    assert "params->visor_alert <= 0.01f" in xgpu_post
    assert "GL_ONE, GL_ONE" in xgpu_post

    fp = read("source/interface/first_person_weapons.c")
    assert "spv3_viewmodels_get_offset" in fp

    fov = read("port/linux/game/view_fov.c")
    assert "spv3_photo_mode_active()" in fov

    hud = read("source/interface/hud.c")
    assert "boolean photo_mode = spv3_photo_mode_active();" in hud

    cin = read("source/cutscene/cinematics.c")
    assert "!spv3_cinematic_bars_hidden()" in cin

    ren = read("source/render/render.c")
    assert "spv3_photo_mode_active()" in ren
    assert "_director_perspective_first_person" in ren
    assert "opensauce_hs_has_visor_bitmaps()" in ren
