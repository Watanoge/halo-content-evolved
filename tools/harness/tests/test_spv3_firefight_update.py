"""SPV3.4 Dec 15 Firefight update regression tests (map detection, Skull-less persistence, Co-op Firefight Options)."""
import json
import struct
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import CHECK_FAILED, ROOT, build, function, mutated, read, run  # noqa: E402


def _spv3_ends_with_ci(maps_src):
    return function(maps_src, "spv3_ends_with_ci")


def _generated(fault=False, fault_scan=False):
    maps_c = read("port/linux/game/spv3_maps.c")
    coop_c = read("port/linux/game/spv3_coop.c")
    os_hs_c = read("port/linux/game/opensauce_hs.c")

    reset_fn = function(os_hs_c, "opensauce_reset_runtime_state")
    if fault:
        reset_fn = mutated(
            reset_fn,
            "opensauce_error_suppress_all = FALSE;",
            "opensauce_error_suppress_all = FALSE;\n\topensauce_rasterizer_effects_level = 4;",
        )

    is_ff_level_fn = function(maps_c, "spv3_maps_is_firefight_level")
    if fault_scan:
        is_ff_level_fn = mutated(
            is_ff_level_fn,
            "if (!level_name || !level_name[0] || spv3_maps.scanning)",
            "if (!level_name || !level_name[0])",
        )

    parts = [
        _spv3_ends_with_ci(maps_c),
        function(maps_c, "spv3_format_unknown_firefight_title"),
        function(maps_c, "spv3_yelo_scnr_path_is_firefight"),
        is_ff_level_fn,
        function(coop_c, "spv3_has_prefix_ci"),
        function(coop_c, "spv3_has_suffix_ci"),
        function(coop_c, "spv3_contains_ci"),
        function(coop_c, "spv3_bare_name_looks_firefight"),
        function(coop_c, "spv3_coop_firefight_gametype_value"),
        function(coop_c, "spv3_coop_firefight_effects_level"),
        reset_fn,
        function(os_hs_c, "opensauce_reset_spv3_session_globals"),
        function(os_hs_c, "opensauce_map_on_load"),
        function(os_hs_c, "opensauce_map_dispose"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    ["map-detect", "gametype-and-mode-mapping", "globals-persist-across-load", "scan-no-recursion"],
)
def test_spv3_firefight_update_c(case):
    status, output = run(build("spv3_firefight_update", _generated()), case)
    assert status == 0, output


def test_spv3_firefight_update_negative_control():
    status, output = run(build("spv3_firefight_update", _generated(fault=True)), "globals-persist-across-load")
    assert status == CHECK_FAILED, output


def test_spv3_firefight_update_scan_recursion_negative_control():
    status, output = run(build("spv3_firefight_update", _generated(fault_scan=True)), "scan-no-recursion")
    assert status == CHECK_FAILED, output


def test_firefight_options_menus_and_assets():
    server_xml = ET.fromstring(read("port/assets/menus/ce/main_menu.multiplayer_type_select.server_settings.xml"))
    widgets = {w.get("name"): w for w in server_xml.findall("widget")}

    base = "main_menu/multiplayer_type_select/server_settings/"
    options_menu = widgets[base + "options_menu"]
    row_widgets = [c.get("widget") for c in options_menu.findall("child")]
    assert base + "op_firefight_options" in row_widgets

    ff_screen = widgets.get(base + "firefight_options/firefight_options_screen")
    assert ff_screen is not None
    ff_menu = widgets.get(base + "firefight_options/firefight_options_menu")
    assert ff_menu is not None
    ff_rows = [c.get("widget") for c in ff_menu.findall("child")]
    for expected in (
        base + "firefight_options/op_ff_gametype",
        base + "firefight_options/op_ff_mode",
        base + "firefight_options/op_ff_skulls",
        base + "firefight_options/op_ff_lives",
    ):
        assert expected in ff_rows

    bitmaps_xml = read("port/assets/menus/ce/bitmaps.xml")
    assert "main_menu/multiplayer_type_select/server_settings/firefight_options/header_firefight_options" in bitmaps_xml

    rel_png = "ce/port/main_menu/multiplayer_type_select/server_settings/firefight_options/header_firefight_options.png"
    menus_json = json.loads(read("port/assets/menus/menus.json"))
    assert rel_png in menus_json["files"]
    assert (ROOT / "port/assets/menus" / rel_png).is_file()

    assert "header_firefight_options" in read("port/linux/src/launchpad_art.c")
    port_cfg = read("port/linux/src/port_config.c")
    for key in ("spv3.firefight_gametype", "spv3.firefight_mode", "spv3.firefight_skulls"):
        assert key in port_cfg


def test_installed_spv34_yelo_scnr_classification():
    spv34_dir = ROOT / "build/windows/spv34_maps"
    if not spv34_dir.is_dir():
        pytest.skip("local build/windows/spv34_maps not present")

    yelo_files = sorted(p for p in spv34_dir.glob("*.yelo") if p.name.lower() != "ui.yelo")
    if not yelo_files:
        pytest.skip("no gameplay .yelo files present")

    ff_count = 0
    camp_count = 0
    for p in yelo_files:
        with p.open("rb") as f:
            hdr = f.read(0x800)
            assert hdr[:4] == b"daeh", f"bad header in {p.name}"
            tag_idx_off, _ = struct.unpack_from("<II", hdr, 0x10)
            f.seek(tag_idx_off)
            tag_arr_va, scnr_datum, _, tag_count = struct.unpack_from("<IIII", f.read(0x28), 0)
            scnr_idx = scnr_datum & 0xFFFF
            assert scnr_idx < tag_count
            f.seek(tag_idx_off + (tag_arr_va - 0x40440000) + scnr_idx * 0x20)
            entry = f.read(0x20)
            assert entry[:4] == b"rncs"
            name_va = struct.unpack_from("<I", entry, 0x10)[0]
            f.seek(tag_idx_off + (name_va - 0x40440000))
            scnr_name = f.read(256).split(b"\x00", 1)[0].decode("latin1", "replace").lower()
        assert len("spv34\\" + p.stem) <= 63, f"level path too long: {p.name}"
        if "\\firefight\\" in scnr_name:
            ff_count += 1
        elif "\\singleplayer\\" in scnr_name:
            camp_count += 1
        else:
            pytest.fail(f"unexpected scnr path in {p.name}: {scnr_name}")

    assert ff_count >= 17, f"expected >= 17 Firefight .yelo maps, got {ff_count}"
    assert camp_count >= 18, f"expected >= 18 Campaign .yelo maps, got {camp_count}"
