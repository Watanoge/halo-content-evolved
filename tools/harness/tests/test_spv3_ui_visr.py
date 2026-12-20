"""SPV3.4 UI overhaul, 15-skull decimal encoding, 8-arena Firefight previews, and MRT VISR regression tests."""
import json
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import CHECK_FAILED, ROOT, build, function, mutated, read, run  # noqa: E402


def _generated(fault_skulls=False, fault_visr=False):
    os_hs_c = read("port/linux/game/opensauce_hs.c")
    maps_c = read("port/linux/game/spv3_maps.c")
    coop_c = read("port/linux/game/spv3_coop.c")

    pack_fn = function(os_hs_c, "opensauce_spv3_skulls_pack")
    if fault_skulls:
        pack_fn = mutated(
            pack_fn,
            "return mask;",
            "return (mask & 0L) + (opensauce_speed_hack_log_level & 0x7FFFL);",
        )

    visr_fn = function(coop_c, "spv3_visr_classify_raw")
    if fault_visr:
        visr_fn = mutated(
            visr_fn,
            "if (is_dead)\n\t\t\treturn 0;",
            "if (0 && is_dead)\n\t\t\treturn 0;",
        )

    parts = [
        function(os_hs_c, "opensauce_pow10"),
        pack_fn,
        function(os_hs_c, "opensauce_spv3_skulls_unpack"),
        function(os_hs_c, "opensauce_spv3_get_skulls_mask"),
        function(os_hs_c, "opensauce_spv3_set_skulls_mask"),
        function(maps_c, "spv3_level_stem"),
        function(maps_c, "spv3_maps_campaign_group_for_level"),
        function(maps_c, "spv3_maps_firefight_arena_for_level"),
        function(maps_c, "spv3_maps_preview_frame"),
        visr_fn,
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    ["skulls-decimal-roundtrip", "map-groups-and-arenas", "visr-classification"],
)
def test_spv3_ui_visr_c(case):
    status, output = run(build("spv3_ui_visr", _generated()), case)
    assert status == 0, output


def test_spv3_skulls_decimal_negative_control():
    status, output = run(build("spv3_ui_visr", _generated(fault_skulls=True)), "skulls-decimal-roundtrip")
    assert status == CHECK_FAILED, output


def test_spv3_visr_dead_biped_negative_control():
    status, output = run(build("spv3_ui_visr", _generated(fault_visr=True)), "visr-classification")
    assert status == CHECK_FAILED, output


def test_spv3_skulls_and_lobby_menus_exist():
    server_xml = ET.fromstring(read("port/assets/menus/spv3/server_settings.xml"))
    server_widgets = {w.get("name"): w for w in server_xml.findall("widget")}
    base = "main_menu/spv3/server_settings/"

    options_menu = server_widgets[base + "options_menu"]
    row_widgets = [c.get("widget") for c in options_menu.findall("child")]
    assert base + "op_spv3_skulls" in row_widgets
    assert base + "op_firefight_options" in row_widgets
    assert base + "spv3_skulls/spv3_skulls_screen" in server_widgets
    assert base + "spv3_skulls/spv3_skulls_list" in server_widgets
    assert base + "spv3_skulls/spv3_skulls_pic" in server_widgets
    assert base + "spv3_skulls/spv3_skulls_bar" in server_widgets
    assert base + "spv3_skulls/spv3_skulls_count" in server_widgets
    skulls_screen_children = [c.get("widget") for c in server_widgets[base + "spv3_skulls/spv3_skulls_screen"].findall("child")]
    assert "main_menu/new_select/sel_list_desc_bkd" not in skulls_screen_children
    skulls_list_children = [c.get("widget") for c in server_widgets[base + "spv3_skulls/spv3_skulls_list"].findall("child")]
    assert all(f"{base}spv3_skulls/list_item_{i}" in skulls_list_children for i in range(16))
    skulls_desc_children = [c.get("widget") for c in server_widgets[base + "spv3_skulls/spv3_skulls_desc"].findall("child")]
    assert all(f"{base}spv3_skulls/spv3_skull_chk_{i}" in skulls_desc_children for i in range(16))

    lobby_xml = ET.fromstring(read("port/assets/menus/spv3/lobby.xml"))
    lobby_widgets = {w.get("name"): w for w in lobby_xml.findall("widget")}
    lbase = "main_menu/spv3/lobby/"
    bar_children = list(lobby_widgets[lbase + "lobby_button_bar"].findall("child"))
    bar_names = [c.get("widget") for c in bar_children]
    assert lbase + "lobby_button_change_map" in bar_names
    assert lbase + "lobby_button_server_settings" in bar_names
    assert lbase + "lobby_button_skulls" not in bar_names

    # Check non-overlapping lobby button spacing (>= 10px)
    coords = {c.get("widget"): (int(c.get("x")), int(lobby_widgets[c.get("widget")].get("width"))) for c in bar_children}
    for left_name, right_name in (
        (lbase + "lobby_button_change_map", lbase + "lobby_button_server_settings"),
        (lbase + "lobby_button_server_settings", lbase + "lobby_button_start"),
        (lbase + "lobby_button_team", lbase + "lobby_button_start"),
        (lbase + "lobby_button_start", lbase + "lobby_button_add"),
        (lbase + "lobby_button_add", lbase + "lobby_button_leave"),
    ):
        lx, lw = coords[left_name]
        rx, rw = coords[right_name]
        assert rx - (lx + lw) >= 10, f"Gap between {left_name} and {right_name} too small"
        assert rx + rw <= 636

    # Check >= 14px gap on dedicated SPV3 Setup / Skulls / Map / Difficulty bottom bars
    for rel, bar_name in (
        ("port/assets/menus/spv3/server_settings.xml", base + "button_bar"),
        ("port/assets/menus/spv3/server_settings.xml", base + "spv3_skulls/spv3_skulls_button_bar"),
        ("port/assets/menus/spv3/mp_map_select.xml", "main_menu/spv3/mp_map_select/mp_map_select_button_bar"),
        ("port/assets/menus/spv3/difficulty_select.xml", "main_menu/spv3/difficulty_select/difficulty_select_button_bar"),
    ):
        tree = ET.parse(ROOT / rel)
        wmap = {w.get("name"): w for w in tree.findall("widget")}
        kids = [c for c in wmap[bar_name].findall("child") if c.get("x") is not None]
        if len(kids) >= 2:
            assert int(kids[-1].get("x")) - (int(kids[-2].get("x")) + 128) >= 14, bar_name

    # Stock OpenCE 1.1.0 menus must remain free of SPV3-only controls and screens
    ce_server = read("port/assets/menus/ce/main_menu.multiplayer_type_select.server_settings.xml")
    ce_lobby = read("port/assets/menus/ce/main_menu.multiplayer_type_select.lobby.xml")
    assert "op_spv3_skulls" not in ce_server
    assert "op_firefight_options" not in ce_server
    assert "lobby_button_change_map" not in ce_lobby
    assert "lobby_button_server_settings" not in ce_lobby

    menu_funcs = read("port/linux/game/menu_functions.c")
    assert "SERVER_SETTINGS_VISIBLE_ROWS = 10" in menu_funcs
    assert "SPV3_SKULL_UI_ROWS = 16" in menu_funcs
    assert "server_settings_from_lobby" in menu_funcs
    assert "lobby_open_server_settings" in menu_funcs
    assert '"port lobby server settings"' in menu_funcs
    assert '"port spv3 lobby update"' in menu_funcs
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(menu_funcs, "pc_menu_map_selection_active")
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(menu_funcs, "pc_menu_lobby_scroll")
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(menu_funcs, "gametype_selection_list")
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(menu_funcs, "gametype_editor_page")
    rows_fn = function(menu_funcs, "map_kind_rows_update")
    assert "pc_menu_map_selection_active" in rows_fn
    assert "list_item_arrows" in rows_fn
    assert "scroll_up_button" in rows_fn
    desc_fn = function(menu_funcs, "map_description_show")
    assert "replay_level_right_name" in desc_fn
    assert "replay_level_right_data" in desc_fn
    assert "mcc_folder_name" in desc_fn
    map_sel_c = read("port/linux/game/menu_map_selection.c")
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(map_sel_c, "menu_map_selection_rows")
    menu_tags = read("port/linux/game/menu_tags.c")
    assert '"port lobby server settings"' in menu_tags
    assert '"port spv3 lobby update"' in menu_tags
    ui_widget_c = read("source/interface/ui_widget.c")
    assert '!strcmp(widget->name, "spv3_skulls_list")' in ui_widget_c
    assert "ui_widget_spv3_draw_unicode_shadow" in ui_widget_c
    assert "pc_menu_widget_is_spv3_pill_button" in ui_widget_c
    lp_art_c = read("port/linux/src/launchpad_art.c")
    assert "3_2_pp_based_background" in lp_art_c
    assert "lp_draw_spv3_focus_bar" in lp_art_c
    assert "lp_draw_spv3_quit_dialog" in lp_art_c
    assert "lp_clean_quitdialog" not in lp_art_c

    bitmaps_xml = read("port/assets/menus/ce/bitmaps.xml")
    assert "main_menu/multiplayer_type_select/server_settings/spv3_skulls/header_spv3_skulls" in bitmaps_xml
    rel_png = "ce/port/main_menu/multiplayer_type_select/server_settings/spv3_skulls/header_spv3_skulls.png"
    menus_json = json.loads(read("port/assets/menus/menus.json"))
    assert rel_png in menus_json["files"]
    for spv3_rel in (
        "spv3/difficulty_select.xml",
        "spv3/lobby.xml",
        "spv3/mp_map_select.xml",
        "spv3/quit_select.xml",
        "spv3/server_settings.xml",
    ):
        assert spv3_rel in menus_json["files"]
    assert (ROOT / "port/assets/menus" / rel_png).is_file()
