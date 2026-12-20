"""Regression tests for SPV3 theme isolation in OpenCE and .yelo resource map isolation / graceful load failure."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import build, function, read, run


def _generated():
    lp_c = read("port/linux/game/launchpad_mode.c")
    ce_c = read("port/linux/game/custom_edition_cache.c")
    parts = [
        function(lp_c, "launchpad_is_spv3_theme_active"),
        function(ce_c, "maps_folder"),
        "#define NUMBER_OF_MAPS_FOLDERS 4",
        function(ce_c, "maps_folder_has_exact"),
        function(ce_c, "maps_folder_has"),
        function(ce_c, "custom_edition_parent_dir"),
        function(ce_c, "map_path_is_spv3_dir"),
        function(ce_c, "custom_edition_resource_map_path_for_map_mod"),
        function(ce_c, "custom_edition_resource_map_file_path"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    [
        "spv3-theme-menu-isolation",
        "yelo-resource-isolation",
    ],
)
def test_spv3_isolation_and_yelo_resources_unit(case):
    status, output = run(build("spv3_isolation_and_yelo_resources", _generated()), case)
    assert status == 0, output


def test_graceful_load_failure_and_menu_isolation_wiring():
    main_c = read("source/main/main.c")
    assert "custom_edition_main_load_failed(options->map_name)" in main_c

    ngm_c = read("source/networking/network_game_manager.c")
    assert "custom_edition_main_network_load_failed(options.map_name)" in ngm_c

    mcc_main_c = read("port/linux/game/mcc_main.c")
    assert "custom_edition_main_load_failed" in mcc_main_c
    assert "custom_edition_main_network_load_failed" in mcc_main_c
    assert "custom_edition_cache_last_error()" in mcc_main_c

    ce_c = read("port/linux/game/custom_edition_cache.c")
    assert "custom_edition_cache_last_error" in ce_c
    loc_fn = function(ce_c, "custom_edition_locale_open")
    assert "SPV3_MAP_DIRECTORY" in loc_fn
    load_read_fn = function(ce_c, "custom_edition_loading_read")
    assert "uint64_t offset" in load_read_fn

    nsm_c = read("source/networking/network_server_manager.c")
    assert "never inherit an SPV3 staged map while in OpenCE or Xbox mode" in nsm_c

    mf_c = read("port/linux/game/menu_functions.c")
    reset_fn = function(mf_c, "spv3_menu_reset_for_mode_switch")
    assert "game_engine_override_map_name" in reset_fn
    assert "main_set_multiplayer_map_name" in reset_fn

    menu_files_c = read("port/linux/src/menu_files.c")
    assert "menu_art_last_spv3_theme" in menu_files_c

    r_text_c = read("source/rasterizer/rasterizer_text.c")
    assert "hires_text_fonts_spv3_theme" in r_text_c

    settings_inl = read("port/linux/game/custom_edition_menu_settings.inl")
    vis_fn = function(settings_inl, "video_spv3_visible")
    assert "opensauce_map_active" not in vis_fn

    vk_c = read("source/interface/virtual_keyboard.c")
    assert "launchpad_spv3_full_ui_active() && custom_edition_cache_spv3_loaded()" in vk_c
