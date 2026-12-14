"""SPV3.4 Goal 6 (In-Game HUD SHB1 + AA/CTN/Sway + Sharp Glow Text + Pause Align) tests."""
import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import ROOT, build, function, read, run


def _generated():
    hud_c = read("port/linux/src/hud_hires.c")
    text_c = read("port/linux/src/text_hires.c")
    parts = [
        function(hud_c, "shb_read_u32"),
        function(text_c, "names_differ"),
        function(text_c, "is_spv3_hires_font_tag"),
        function(text_c, "spv3_font_tag_rule"),
        function(text_c, "text_hires_spv3_tag_scale"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    [
        "shb1-header-validation",
        "spv3-sharp-text-tag-rules",
    ],
)
def test_spv3_goal6_unit_logic(case):
    status, output = run(build("spv3_goal6_hud", _generated()), case)
    assert status == 0, output


def test_real_counter_number_schematics_shb_if_present():
    shb_path = (
        ROOT
        / "build"
        / "windows"
        / "spv34_maps"
        / "controls"
        / "spv3_hires"
        / "counter_number_schematics.shb"
    )
    if not shb_path.exists():
        pytest.skip("counter_number_schematics.shb not staged in build/windows/spv34_maps")
    data = shb_path.read_bytes()
    assert len(data) == 4194592
    assert data[:4] == b"SHB1"
    ver, = struct.unpack_from("<I", data, 4)
    ow, oh, sc = struct.unpack_from("<III", data, 268)
    assert ver == 1
    assert (ow, oh, sc) == (128, 128, 8)


def test_spv3_goal6_wiring_and_isolation():
    hud_c = read("port/linux/src/hud_hires.c")
    assert "HUD_HIRES_SPV3_SHB_ASSET" in hud_c
    assert "launchpad_is_spv3_theme_active()" in hud_c

    os_hs = read("port/linux/game/opensauce_hs.c")
    assert "_opensauce_pp_kind_aa_icons" in os_hs
    assert "_opensauce_pp_kind_ctn" in os_hs
    assert "pp_set_effect_shader_variable_integer" in os_hs
    assert "pp_set_effect_shader_variable_real" in os_hs
    assert "efpc_loaded" in os_hs

    xgpu_post = read("port/linux/src/xgpu_post.c")
    assert "_post_program_spv3_ctn" in xgpu_post
    assert "aa_icon_texture" in xgpu_post
    assert "has_aa_icon" in xgpu_post
    assert "8.0f * aspect" in xgpu_post

    menu_c = read("port/linux/game/menu_tags.c")
    assert "!(game_map && launchpad_is_spv3_theme_active())" in menu_c

    text_c = read("port/linux/src/text_hires.c")
    assert "TEXT_HIRES_GLOW_FLAG" in text_c
    assert "blur_alpha_2d" in text_c

    r_text = read("source/rasterizer/rasterizer_text.c")
    assert "rasterizer_draw_hires_glyph_quad" in r_text
    assert "text_hires_font_spv3_style" in r_text

    hud_tags = read("port/linux/game/hud_hires_tags.c")
    assert "spv3_seq" in hud_tags
    assert "style = controller_glyph_style();" in hud_tags
    assert "style >= 3" in hud_tags

    msg_c = read("source/interface/hud_messaging.c")
    assert "spv3_button_sprite" in msg_c

    art_c = read("port/linux/src/launchpad_art.c")
    assert "lp_render_spv3_pause_button_rgba" in art_c
