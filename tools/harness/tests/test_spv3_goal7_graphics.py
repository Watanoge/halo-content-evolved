"""SPV3.4 Goal 7 (Shader Parity, 16x AF, 12 initc.txt Globals, Exact 6x18 Presets) tests."""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import build, enum_with, function, read, run, structure


def _extract_decl(source, pattern):
    m = re.search(pattern, source, re.M | re.S)
    if not m:
        raise LookupError(f"declaration not found: {pattern}")
    return m.group(0)


def _generated():
    menu_inl = read("port/linux/game/custom_edition_menu_settings.inl")
    parts = [
        enum_with(menu_inl, "V_SPV3_PRESET"),
        structure(menu_inl, "spv3_preset_tier"),
        _extract_decl(menu_inl, r"static struct spv3_preset_tier const spv3_preset_tiers\[6\]\s*=\s*\{.*?\};"),
        function(menu_inl, "spv3_preset_apply_choices"),
        function(menu_inl, "video_spv3_is_quality_choice"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


def test_spv3_goal7_unit_presets():
    status, output = run(build("spv3_goal7_graphics", _generated()), "all-six-game-cs-presets")
    assert status == 0, output


def test_spv3_goal7_shaders_and_isolation():
    xgpu_post = read("port/linux/src/xgpu_post.c")
    for sym in (
        "spv3_luma_source",
        "aces_hill_fitted",
        "dirt_texture",
        "noise_texture",
        "spv3_view_pos",
        "rain_amt",
        "vig_d",
        "spv3_ign",
        "spv3_repeat_sampler",
        "smoothstep(0.15, 0.50, spv3_sun.z)",
    ):
        assert sym in xgpu_post, f"missing {sym} in xgpu_post.c"

    d3d8_gl = read("port/linux/src/d3d8_gl.c")
    assert 'config_boolean("spv3.anisotropic")' in d3d8_gl
    assert "anisotropic_spv3_last" in d3d8_gl
    assert "dirt_gl" in d3d8_gl
    assert "noise_gl" in d3d8_gl

    render_c = read("source/render/render.c")
    assert "opensauce_hs_get_lens_dirt_bitmap_tag" in render_c
    assert "opensauce_hs_get_noise_bitmap_tag" in render_c

    port_cfg = read("port/linux/src/port_config.c")
    assert '"spv3.anisotropic"' in port_cfg
    assert "HALO_SPV3_ANISOTROPIC" in port_cfg

    os_hs = read("port/linux/game/opensauce_hs.c")
    for sym in (
        "_opensauce_pp_kind_rain",
        "_opensauce_pp_kind_vignette",
        "opensauce_sync_initc_globals",
        "lensdirttex_a10",
        "rgb_noise",
        "opensauce_map_dispose",
    ):
        assert sym in os_hs, f"missing {sym} in opensauce_hs.c"
    assert "BUILT-IN:mid" in read("port/linux/game/custom_edition_menu_settings.inl")
