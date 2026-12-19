"""SPV3.4 symmetrical top-corner HUD layout and scoping unit tests."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
from harness import build, function, read, run  # noqa: E402


def test_spv3_hud_top_corner_offset_math():
    coop_c = read("port/linux/game/spv3_coop.c")
    code = function(coop_c, "spv3_hud_top_corner_offset_compute")
    exe = build("spv3_hud_layout", (("under_test.inc", code),))
    status, output = run(exe, "offsets")
    assert status == 0, output


def test_spv3_hud_scope_wiring_and_isolation():
    hud_draw = read("source/interface/hud_draw.c")
    hud_unit = read("source/interface/hud_unit.c")
    hud_weapon = read("source/interface/hud_weapon.c")
    hud_nav = read("source/interface/hud_nav_points.c")
    hud_msg = read("source/interface/hud_messaging.c")
    coop_c = read("port/linux/game/spv3_coop.c")

    assert "spv3_hud_top_corner_adjust" in function(hud_draw, "hud_calculate_point")
    assert "spv3_hud_zoomed_scope_begin" in function(hud_draw, "hud_zoomed_layout_begin")
    assert "spv3_hud_zoomed_scope_end" in function(hud_draw, "hud_zoomed_layout_end")

    unit_fn = function(hud_unit, "hud_render_unit_interface")
    assert unit_fn.count("spv3_hud_top_corner_scope_begin()") == 1
    assert unit_fn.count("spv3_hud_top_corner_scope_end()") == 1

    grenade_fn = function(hud_weapon, "render_grenade_hud")
    assert grenade_fn.count("spv3_hud_top_corner_scope_begin()") == 2
    assert grenade_fn.count("spv3_hud_top_corner_scope_end()") == 2
    assert "mcc_grenades_hud" in grenade_fn

    weapon_fn = function(hud_weapon, "hud_render_weapon_interface")
    assert weapon_fn.count("spv3_hud_top_corner_scope_begin()") == 1
    assert weapon_fn.count("spv3_hud_top_corner_scope_end()") == 1

    # Navpoints and HUD messages must never be wrapped by top-corner HUD lift
    assert "spv3_hud_top_corner_scope" not in hud_nav
    assert "spv3_hud_top_corner_scope" not in hud_msg

    # Mode isolation: requires active SPV3 theme + SPV3 cache and !MCC
    adj_fn = function(coop_c, "spv3_hud_top_corner_adjust")
    assert "launchpad_is_spv3_theme_active()" in adj_fn
    assert "custom_edition_cache_spv3_loaded()" in adj_fn
    assert "mcc_cache_tags_loaded()" in adj_fn


def test_nv2a_meter_mux_threshold_preserves_full_mag():
    nv2a_psh = read("port/linux/src/nv2a_psh.c")
    assert "r0.a >= (128.0 / 255.0) ? %sCD : %sAB" in nv2a_psh
    assert "r0.a >= 0.5 ? %sCD : %sAB" not in nv2a_psh

    # Emulate NV2A Stage 2 (r0.a = 0.5 + (t0_b - c1_a)) and Stage 3 mux_msb across SPV3 clips
    def is_filled(t0_b_u8: int, c1_a_u8: int) -> bool:
        r0_a = 0.5 + (t0_b_u8 - c1_a_u8) / 255.0
        return not (r0_a >= (128.0 / 255.0))

    # Sniper 4-round clip (amul=60 -> rounds at 60, 120, 180, 240)
    assert all(is_filled(thr, 240) for thr in (60, 120, 180, 240))
    assert not is_filled(240, 180)
    assert not any(is_filled(thr, 0) for thr in (60, 120, 180, 240))

    # Pistol 8-round clip (amul=30 -> rounds at 30..240)
    assert all(is_filled(30 * k, 240) for k in range(1, 9))
    assert not is_filled(240, 210)
    assert not any(is_filled(30 * k, 0) for k in range(1, 9))

    # DMR 15-round clip (amul=16 -> 16..240) and BR 36-round clip (amul=6 -> 6..216)
    assert all(is_filled(16 * k, 240) for k in range(1, 16))
    assert all(is_filled(6 * k, 216) for k in range(1, 37))
    assert not is_filled(216, 210)

    # Continuous meter extremes
    assert is_filled(255, 255)
    assert not is_filled(255, 0)
