#!/usr/bin/env python3
"""Generate dedicated SPV3 menu XML files under port/assets/menus/spv3/.

Keeping SPV3-specific hosting, Firefight, Skulls, lobby, difficulty, and quit
screens in port/assets/menus/spv3/ isolates OpenCE 1.1.0 (port/assets/menus/ce/)
and Original Xbox menus from any SPV3 UI customization.
"""

from pathlib import Path

import port_settings
from port_settings import (
    FIELD_BACK,
    MAXIMUM_PLAYERS,
    MAP_SHARE_SETUP,
    MT,
    SCREEN_BACK,
    SETUP_OPTIONS_PLACE,
    SETUP_OPTION_SCREENS,
    TEAMPLAY_ROWS,
    _button,
    _header,
    _setup_option_rows,
    _strings,
    _value_row,
    _widget,
)

ROOT = Path(__file__).resolve().parents[1]
OUT_DIR = ROOT / "port/assets/menus/spv3"

SPV3 = "main_menu/spv3"
SPV3_LOBBY = f"{SPV3}/lobby"
SPV3_SS = f"{SPV3}/server_settings"
SPV3_MAP = f"{SPV3}/mp_map_select"
SPV3_DIFF = f"{SPV3}/difficulty_select"
SPV3_QUIT = f"{SPV3}/quit_select"

HEAD = [
    '<?xml version="1.0" encoding="UTF-8"?>',
    "<!-- Dedicated SPV3 menus (tools/spv3_menus.py), isolated from OpenCE ce/ and Xbox menus -->",
    "<menus>",
]

# co-op's option screens are Server Setup's own (tools/port_settings.py), with
# SPV3's FIREFIGHT OPTIONS last, so that the rows' settings and helps are the
# same on both screens
COOP_SETUP_SCREENS = [*port_settings.COOP_SETUP_SCREENS, port_settings.SPV3_FIREFIGHT_SETUP]


def _spv3_setup_option_screen(base: str, key: str, header_bitmap: str, rows: list, fit: bool = False) -> list:
    coop = key == "coop_options"
    help_top = 356 if coop else 341
    lines = _widget(
        f"{base}/{key}_screen",
        [("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/gradient")],
        [f'<child widget="{base}/header_{key}"/>', f'<child widget="{base}/{key}_menu"/>'],
    )
    lines += _header(f"{base}/header_{key}", header_bitmap)
    lines += _widget(
        f"{base}/{key}_help",
        [
            ("type", "text"),
            ("controller", 1),
            ("left", 68),
            ("top", help_top),
            ("width", 482),
            ("height", 414 - help_top if coop else 79),
            ("string_list", f"{base}/cap_{key}"),
            ("font", "ui\\small_ui" if coop else "ui\\large_ui"),
            ("color", "#FFFFFFFF"),
        ],
        [],
    )
    children = [
        '<data input="game settings lists text update"/>',
        '<on event="created" run="port setup options init"/>',
    ]
    spacing = min(30, (help_top - 1 - 73 - 28) // max(1, len(rows) - 1)) if fit else 30
    for place, (row_key, *_) in enumerate(rows):
        children.append(f'<child widget="{base}/op_{row_key}" x="54" y="{73 + spacing * place}"/>')
    children.append(f'<child widget="{base}/{key}_button_bar" y="414"/>')
    lines += _widget(
        f"{base}/{key}_menu",
        [
            ("type", "column_list"),
            ("width", 640),
            ("height", 480),
            ("flags", "pass_unhandled_to_focused_child up_down_tabs_children"),
            ("description", f"{base}/{key}_help"),
        ],
        children,
    )
    lines += _widget(
        f"{base}/{key}_button_bar",
        [
            ("type", "column_list"),
            ("width", 640),
            ("height", 28),
            ("flags", "pass_unhandled_to_focused_child left_right_tabs_items"),
        ],
        [
            '<data input="common button bar update"/>',
            f'<child widget="{base}/{key}_button_ok" x="362" y="1"/>',
            '<child widget="common_button_cancel" x="504" y="1"/>',
        ],
    )
    lines += _button(
        f"{base}/{key}_button_ok",
        1,
        [
            '<on event="a" run="port setup options save" back="true"/>',
            '<on event="start" run="port setup options save" back="true"/>',
        ],
    )
    lines += _setup_option_rows(base, key, rows, spacing)
    lines += _strings(f"{base}/cap_{key}", [text for *_, helps in rows for text in helps])
    return lines


def _spv3_skulls_screen(base: str) -> list:
    lines = _widget(
        f"{base}/spv3_skulls_screen",
        [("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/gradient")],
        [
            '<on event="created" run="port spv3 skulls open"/>',
            '<on event="b" back="true"/>',
            '<on event="back" back="true"/>',
            f'<child widget="{base}/spv3_skulls_list"/>',
            f'<child widget="{base}/header_spv3_skulls"/>',
        ],
    )
    lines += _header(f"{base}/header_spv3_skulls", f"{MT}/server_settings/spv3_skulls/header_spv3_skulls")
    rows = [f'<child widget="{base}/list_item_{index}" x="42" y="{84 + 20 * index}"/>' for index in range(16)]
    lines += _widget(
        f"{base}/spv3_skulls_list",
        [
            ("type", "column_list"),
            ("width", 640),
            ("height", 480),
            ("flags", "pass_unhandled_to_focused_child up_down_tabs_children"),
            ("description", f"{base}/spv3_skulls_desc"),
        ],
        [
            '<data input="port spv3 skulls update"/>',
            '<on event="custom_activation" run="port spv3 skulls toggle"/>',
            *rows,
            f'<child widget="{base}/spv3_skulls_button_bar" y="416"/>',
        ],
    )
    lines += _widget(
        f"{base}/row_text",
        [
            ("type", "text"),
            ("controller", 1),
            ("width", 240),
            ("height", 17),
            ("font", "ui\\small_ui"),
            ("color", "#FFFFFFFF"),
            ("text_x", 12),
            ("text_y", 1),
            ("text_flags", "no_focus_test"),
        ],
        [],
    )
    for index in range(16):
        lines += _widget(
            f"{base}/list_item_{index}",
            [
                ("width", 258),
                ("height", 19),
                ("bitmap", "bitmaps/sel_list_item_bkd_top" if index == 0 else "bitmaps/sel_list_item_bkd"),
                ("font", "ui\\small_ui"),
                ("color", "#FFFFFFFF"),
                ("text_y", 1),
            ],
            [
                '<on event="a" run="single prev cl item activated"/>',
                '<on event="start" run="single prev cl item activated"/>',
                '<on event="left_mouse" run="mouse emit accept event"/>',
                f'<child widget="{base}/row_text"/>',
            ],
        )
    chk_children = [f'<child widget="{base}/spv3_skull_chk_{index}"/>' for index in range(16)]
    lines += _widget(
        f"{base}/spv3_skulls_desc",
        [("width", 640), ("height", 480)],
        [
            '<child widget="main_menu/current_profile_name"/>',
            *chk_children,
            f'<child widget="{base}/spv3_skulls_right_item"/>',
        ],
    )
    for index in range(16):
        lines += _widget(
            f"{base}/spv3_skull_chk_{index}",
            [("controller", 1), ("left", 308), ("top", 84 + 20 * index), ("width", 19), ("height", 19)],
            [],
        )
    lines += _widget(
        f"{base}/spv3_skulls_right_item",
        [("controller", 1), ("left", 356), ("top", 84), ("width", 268), ("height", 280)],
        [
            f'<child widget="{base}/spv3_skulls_name"/>',
            f'<child widget="{base}/spv3_skulls_text"/>',
            f'<child widget="{base}/spv3_skulls_pic"/>',
            f'<child widget="{base}/spv3_skulls_bar"/>',
            f'<child widget="{base}/spv3_skulls_count"/>',
        ],
    )
    lines += _widget(
        f"{base}/spv3_skulls_name",
        [("type", "text"), ("controller", 1), ("left", 356), ("top", 92), ("width", 260), ("height", 32), ("font", "ui\\large_ui"), ("color", "#FFFFFFFF")],
        [],
    )
    lines += _widget(
        f"{base}/spv3_skulls_text",
        [("type", "text"), ("controller", 1), ("left", 356), ("top", 126), ("width", 260), ("height", 60), ("font", "ui\\small_ui"), ("color", "#FFEEF4FA")],
        [],
    )
    lines += _widget(
        f"{base}/spv3_skulls_pic",
        [("controller", 1), ("left", 356), ("top", 192), ("width", 112), ("height", 104)],
        [],
    )
    lines += _widget(
        f"{base}/spv3_skulls_bar",
        [("controller", 1), ("left", 356), ("top", 306), ("width", 212), ("height", 14)],
        [],
    )
    lines += _widget(
        f"{base}/spv3_skulls_count",
        [("type", "text"), ("controller", 1), ("left", 356), ("top", 326), ("width", 212), ("height", 22), ("font", "ui\\small_ui"), ("color", "#FFE2EDF6")],
        [],
    )
    lines += _widget(
        f"{base}/spv3_skulls_button_bar",
        [
            ("type", "column_list"),
            ("width", 640),
            ("height", 28),
            ("flags", "pass_unhandled_to_focused_child left_right_tabs_items"),
        ],
        [
            f'<child widget="{base}/button_toggle" x="362" y="1"/>',
            f'<child widget="{base}/button_back" x="504" y="1"/>',
        ],
    )
    lines += _widget(
        f"{base}/button_toggle",
        [
            ("type", "text"),
            ("width", 128),
            ("height", 24),
            ("bitmap", "bitmaps/text_button_background"),
            ("text", "TOGGLE"),
            ("font", "ui\\small_ui"),
            ("color", "#FFFFFFFF"),
            ("align", "center"),
            ("text_y", 2),
        ],
        [
            '<on event="a" run="port spv3 skulls toggle"/>',
            '<on event="start" run="port spv3 skulls toggle"/>',
            '<on event="left_mouse" run="mouse emit accept event"/>',
        ],
    )
    lines += _widget(
        f"{base}/button_back",
        [
            ("type", "text"),
            ("width", 128),
            ("height", 24),
            ("bitmap", "bitmaps/text_button_background"),
            ("text", "BACK"),
            ("font", "ui\\small_ui"),
            ("color", "#FFFFFFFF"),
            ("align", "center"),
            ("text_y", 2),
        ],
        [
            '<on event="a" run="mouse emit back event"/>',
            '<on event="start" run="mouse emit back event"/>',
            '<on event="left_mouse" run="mouse emit accept event"/>',
        ],
    )
    return lines


def spv3_server_settings() -> list:
    base = SPV3_SS
    # (the labels and helps are Server Setup's own lists, as menu_functions.c
    # numbers its helps: each row's label found in them by its text)
    if not port_settings.SERVER_SETTINGS_STRINGS:
        port_settings._server_settings()
    labels = port_settings.SERVER_SETTINGS_STRINGS["labels"]
    helps = port_settings.SERVER_SETTINGS_STRINGS["helps"]

    def label(text: str) -> int:
        return labels.index(text)

    rows, extra = [], []
    extra += _value_row(base, "server_name", label("GAME NAME:"), "ss edit server name")
    rows.append((f"{base}/op_server_name", None))
    extra += _widget(
        f"{base}/op_max_players",
        [("width", 512), ("height", 28), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/option_bkds"), ("color", "#FF2896FF")],
        [f'<child widget="{base}/max_players_label"/>', f'<child widget="{base}/max_players_spinner" x="320" y="1"/>'],
    )
    extra += _widget(
        f"{base}/max_players_label",
        [("type", "text"), ("controller", 1), ("width", 300), ("height", 22), ("string_list", f"{base}/labels"), ("string_index", label("MAXIMUM PLAYERS:")), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("text_x", 13), ("text_y", 4)],
        [],
    )
    extra += _widget(
        f"{base}/max_players_spinner",
        [
            ("type", "spinner"),
            ("left", 3),
            ("top", 2),
            ("width", 147),
            ("height", 20),
            ("flags", "pass_unhandled_to_focused_child left_right_tabs_items"),
            ("strings", "|".join(str(count) for count in MAXIMUM_PLAYERS)),
            ("font", "ui\\large_ui"),
            ("color", "#FF2896FF"),
            ("align", "center"),
            ("text_y", 1),
            ("header_bitmap", "bitmaps/arrow_sm_left"),
            ("footer_bitmap", "bitmaps/arrow_sm_right"),
            ("header_bounds", "7 -6 19 0"),
            ("footer_bounds", "7 150 19 156"),
        ],
        [],
    )
    rows.append((f"{base}/op_max_players", None))
    extra += _value_row(base, "invite", label("INVITE LINK:"), "ss copy invite")
    rows.append((f"{base}/op_invite", None))
    extra += _widget(
        f"{base}/op_listing",
        [("width", 512), ("height", 28), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/option_bkds"), ("color", "#FF2896FF")],
        [f'<child widget="{base}/listing_label"/>', f'<child widget="{base}/listing_spinner" x="320" y="1"/>'],
    )
    extra += _widget(
        f"{base}/listing_label",
        [("type", "text"), ("controller", 1), ("width", 300), ("height", 22), ("string_list", f"{base}/labels"), ("string_index", label("LISTING:")), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("text_x", 13), ("text_y", 4)],
        [],
    )
    extra += _widget(
        f"{base}/listing_spinner",
        [
            ("type", "spinner"),
            ("left", 3),
            ("top", 2),
            ("width", 147),
            ("height", 20),
            ("flags", "pass_unhandled_to_focused_child left_right_tabs_items"),
            ("strings", "PUBLIC|PRIVATE"),
            ("font", "ui\\large_ui"),
            ("color", "#FF2896FF"),
            ("align", "center"),
            ("text_y", 1),
            ("header_bitmap", "bitmaps/arrow_sm_left"),
            ("footer_bitmap", "bitmaps/arrow_sm_right"),
            ("header_bounds", "7 -6 19 0"),
            ("footer_bounds", "7 150 19 156"),
        ],
        ['<on event="left_mouse" run="mouse spinner 1wide click"/>'],
    )
    rows.append((f"{base}/op_listing", None))
    extra += _value_row(base, "password", label("PASSWORD:"), "ss edit server password")
    rows.append((f"{base}/op_password", None))

    key, _, _, _ = MAP_SHARE_SETUP
    target = f"{base}/{key}/{key}_screen"
    extra += _widget(
        f"{base}/op_{key}",
        [("width", 512), ("height", 28), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/option_bkds"), ("color", "#FF2896FF")],
        [f'<on event="a" open="{target}"/>', f'<on event="start" open="{target}"/>', '<on event="left_mouse" run="mouse emit accept event"/>', f'<child widget="{base}/{key}_label"/>'],
    )
    extra += _widget(
        f"{base}/{key}_label",
        [("type", "text"), ("controller", 1), ("width", 300), ("height", 22), ("string_list", f"{base}/labels"), ("string_index", label(f"{MAP_SHARE_SETUP[1]}:")), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("text_x", 13), ("text_y", 4)],
        [],
    )
    rows.append((f"{base}/op_{key}", None, SETUP_OPTIONS_PLACE - 1))

    coop_place = SETUP_OPTIONS_PLACE
    skulls_target = f"{base}/spv3_skulls/spv3_skulls_screen"
    skulls_label_idx = label("SKULLS:")
    extra += _widget(
        f"{base}/op_spv3_skulls",
        [("width", 512), ("height", 28), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/option_bkds"), ("color", "#FF2896FF")],
        [
            f'<on event="a" open="{skulls_target}"/>',
            f'<on event="start" open="{skulls_target}"/>',
            '<on event="left_mouse" run="mouse emit accept event"/>',
            f'<child widget="{base}/spv3_skulls_label"/>',
            f'<child widget="{base}/spv3_skulls_value" x="230" y="1"/>',
        ],
    )
    extra += _widget(
        f"{base}/spv3_skulls_label",
        [("type", "text"), ("controller", 1), ("width", 230), ("height", 22), ("string_list", f"{base}/labels"), ("string_index", skulls_label_idx), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("text_x", 13), ("text_y", 4)],
        [],
    )
    extra += _widget(
        f"{base}/spv3_skulls_value",
        [("type", "text"), ("controller", 1), ("width", 280), ("height", 22), ("font", "ui\\small_ui"), ("color", "#FF2896FF"), ("align", "center"), ("text_y", 5), ("text_flags", "no_focus_test")],
        [],
    )
    for key, title, _, _ in COOP_SETUP_SCREENS:
        if key == "firefight_options":
            rows.append((f"{base}/op_spv3_skulls", None, coop_place))
            coop_place += 1
        target = f"{base}/{key}/{key}_screen"
        extra += _widget(
            f"{base}/op_{key}",
            [("width", 512), ("height", 28), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/option_bkds"), ("color", "#FF2896FF")],
            [f'<on event="a" open="{target}"/>', f'<on event="start" open="{target}"/>', '<on event="left_mouse" run="mouse emit accept event"/>', f'<child widget="{base}/{key}_label"/>'],
        )
        extra += _widget(
            f"{base}/{key}_label",
            [("type", "text"), ("controller", 1), ("width", 300), ("height", 22), ("string_list", f"{base}/labels"), ("string_index", label(f"{title}:")), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("text_x", 13), ("text_y", 4)],
            [],
        )
        rows.append((f"{base}/op_{key}", None, coop_place))
        coop_place += 1

    for index, (key, screen) in enumerate(SETUP_OPTION_SCREENS):
        target = f"main_menu/settings_select/multiplayer_setup/{screen}"
        extra += _widget(
            f"{base}/op_{key}",
            [("width", 512), ("height", 28), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/option_bkds"), ("color", "#FF2896FF")],
            [
                f'<on event="a" run="port setup edit" open="{target}"/>',
                f'<on event="start" run="port setup edit" open="{target}"/>',
                '<on event="left_mouse" run="mouse emit accept event"/>',
                f'<child widget="{base}/{key}_label"/>',
                f'<child widget="{base}/{key}_value" x="230" y="1"/>',
            ],
        )
        extra += _widget(
            f"{base}/{key}_label",
            [("type", "text"), ("controller", 1), ("width", 230), ("height", 22), ("string_list", f"{base}/labels"), ("string_index", label(("GAME TYPE:", "PLAYER OPTIONS:", "ITEM OPTIONS:", "VEHICLE OPTIONS:", "INDICATOR OPTIONS:", "TEAMPLAY OPTIONS:")[index])), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("text_x", 13), ("text_y", 4)],
            [],
        )
        extra += _widget(
            f"{base}/{key}_value",
            [("type", "text"), ("controller", 1), ("width", 280), ("height", 22), ("font", "ui\\small_ui"), ("color", "#FF2896FF"), ("align", "center"), ("text_y", 5), ("text_flags", "no_focus_test")],
            [],
        )
        rows.append((f"{base}/op_{key}", None, SETUP_OPTIONS_PLACE + index))

    extra += _widget(
        f"{base}/button_ok",
        [("type", "text"), ("width", 128), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "START GAME"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        [
            f'<on event="a" run="ss start game" open="{SPV3_LOBBY}/lobby_screen"/>',
            f'<on event="start" run="ss start game" open="{SPV3_LOBBY}/lobby_screen"/>',
            '<on event="left_mouse" run="mouse emit accept event"/>',
        ],
    )
    extra += _strings(f"{base}/labels", labels)
    extra += _strings(f"{base}/help_strings", helps)

    lines = _widget(
        f"{base}/server_settings_screen",
        [("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child pause_game"), ("bitmap", "bitmaps/gradient")],
        [
            SCREEN_BACK[0],
            SCREEN_BACK[1],
            f'<child widget="{base}/header_server_settings"/>',
            f'<child widget="{base}/options_menu"/>',
        ],
    )
    lines += _widget(
        f"{base}/header_server_settings",
        [("controller", 1), ("left", 35), ("top", 11), ("width", 605), ("height", 59), ("bitmap", f"{MT}/server_settings/header_server_settings")],
        [],
    )
    lines += _widget(
        f"{base}/help",
        [("type", "text"), ("controller", 1), ("left", 68), ("top", 368), ("width", 482), ("height", 44), ("string_list", f"{base}/help_strings"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF")],
        [],
    )
    children = ['<data input="server settings update"/>', '<on event="created" run="server settings init"/>']
    for index, (row, platform, *place) in enumerate(rows):
        y = 73 + (place[0] if place else index) * 29
        children.append(f'<child widget="{row}" x="54" y="{y}"/>')
    children.append(f'<child widget="{base}/button_bar" y="414"/>')
    lines += _widget(
        f"{base}/options_menu",
        [("type", "column_list"), ("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child up_down_tabs_children"), ("description", f"{base}/help")],
        children,
    )
    lines += _widget(
        f"{base}/button_bar",
        [("type", "column_list"), ("width", 640), ("height", 28), ("flags", "pass_unhandled_to_focused_child left_right_tabs_items")],
        [f'<child widget="{base}/button_ok" x="362" y="1"/>', '<child widget="common_button_cancel" x="504" y="1"/>'],
    )
    lines += extra
    for key, _, _, screen_rows in [*COOP_SETUP_SCREENS, MAP_SHARE_SETUP]:
        lines += _spv3_setup_option_screen(
            f"{base}/{key}",
            key,
            f"{MT}/server_settings/{key}/header_{key}",
            screen_rows,
            fit=True,
        )
    lines += _spv3_skulls_screen(f"{base}/spv3_skulls")
    return lines


def spv3_lobby() -> list:
    base = SPV3_LOBBY
    lines = _widget(
        f"{base}/lobby_screen",
        [("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child main_menu_if_no_history"), ("bitmap", "bitmaps/gradient")],
        [
            '<on event="created" run="port lobby open"/>',
            '<on event="created" run="net server accept conx"/>',
            '<on event="created" run="net server allow start"/>',
            '<on event="b" run="port lobby leave" back="true"/>',
            '<on event="back" run="port lobby leave" back="true"/>',
            '<on event="start" run="port lobby join"/>',
            f'<on event="y" run="port lobby add player" open="{MT}/lobby/join4_screen"/>',
            f'<on event="x" run="port map vote open" open="{MT}/lobby/map_vote/map_vote_screen" branch="true"/>',
            '<child widget="main_menu/new_select/sel_list_desc_bkd"/>',
            f'<child widget="{base}/lobby_list"/>',
            f'<child widget="{base}/header_lobby"/>',
            f'<child widget="{base}/lobby_join_help"/>',
        ],
    )
    lines += _header(f"{base}/header_lobby", f"{MT}/lobby/header_lobby")
    lines += _widget(
        f"{base}/lobby_join_help",
        [("type", "text"), ("controller", 1), ("left", 355), ("top", 446), ("width", 275), ("height", 24), ("font", "ui\\small_ui"), ("color", "#FF2896FF"), ("align", "right"), ("text_y", 5), ("text_flags", "no_focus_test")],
        [],
    )
    rows = [f'<child widget="{base}/list_item_{index}" x="20" y="{73 + 30 * index}"/>' for index in range(11)]
    lines += _widget(
        f"{base}/lobby_list",
        [("type", "column_list"), ("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child up_down_tabs_children"), ("description", f"{base}/lobby_desc")],
        ['<data input="net splitscreen prejoin players"/>', '<data input="port spv3 lobby update"/>', *rows, f'<child widget="{base}/lobby_button_bar" y="414"/>'],
    )
    for index in range(11):
        lines += _widget(
            f"{base}/list_item_{index}",
            [("width", 390), ("height", 28), ("bitmap", "bitmaps/sel_list_item_bkd_top" if index == 0 else "bitmaps/sel_list_item_bkd"), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("align", "center"), ("text_y", 3)],
            ['<on event="left right" run="swap player team"/>', '<child widget="main_menu/new_select/list_item_text" x="25"/>', '<child widget="main_menu/new_select/list_item_arrows"/>'],
        )
    lines += _widget(
        f"{base}/lobby_desc",
        [("width", 640), ("height", 480)],
        ['<child widget="main_menu/current_profile_name"/>', f'<child widget="{base}/lobby_right_item" x="22" y="2"/>'],
    )
    lines += _widget(
        f"{base}/lobby_right_item",
        [("controller", 1), ("left", 406), ("top", 75), ("width", 162), ("height", 326)],
        [
            f'<child widget="{base}/lobby_map_pic"/>',
            f'<child widget="{base}/lobby_map_name"/>',
            '<child widget="main_menu/solo_level_select/replay_level_right_pic"/>',
            '<child widget="main_menu/solo_level_select/replay_level_right_name"/>',
            f'<child widget="{base}/lobby_game_data"/>',
        ],
    )
    lines += _widget(
        f"{base}/lobby_map_pic",
        [("controller", 1), ("left", 419), ("top", 87), ("width", 140), ("height", 114), ("bitmap", "ui\\shell\\bitmaps\\mp_map_grafix")],
        [],
    )
    lines += _widget(
        f"{base}/lobby_map_name",
        [("type", "text"), ("controller", 1), ("left", 417), ("top", 204), ("width", 146), ("height", 43), ("string_list", "main_menu/mp_map_list"), ("font", "ui\\large_ui"), ("color", "#FF2896FF")],
        [],
    )
    lines += _widget(
        f"{base}/lobby_game_data",
        [("type", "text"), ("controller", 1), ("left", 417), ("top", 250), ("width", 146), ("height", 144), ("font", "ui\\small_ui"), ("color", "#FF2896FF")],
        [],
    )
    lines += _strings(f"{base}/lobby_words", ["dedicated"])
    lines += _widget(
        f"{base}/lobby_button_bar",
        [("type", "column_list"), ("width", 640), ("height", 28), ("flags", "pass_unhandled_to_focused_child left_right_tabs_items")],
        [
            f'<child widget="{base}/lobby_button_change_map" x="8" y="1"/>',
            f'<child widget="{base}/lobby_button_server_settings" x="132" y="1"/>',
            f'<child widget="{base}/lobby_button_team" x="152" y="1"/>',
            f'<child widget="{base}/lobby_button_start" x="290" y="1"/>',
            f'<child widget="{base}/lobby_button_add" x="412" y="1"/>',
            f'<child widget="{base}/lobby_button_leave" x="538" y="1"/>',
        ],
    )
    lines += _widget(
        f"{base}/lobby_button_change_map",
        [("type", "text"), ("width", 114), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "CHANGE MAP"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        [f'<on event="a" run="port lobby change map" open="{SPV3_MAP}/mp_map_select_screen"/>', f'<on event="start" run="port lobby change map" open="{SPV3_MAP}/mp_map_select_screen"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    lines += _widget(
        f"{base}/lobby_button_server_settings",
        [("type", "text"), ("width", 148), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "SERVER SETTINGS"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        [f'<on event="a" run="port lobby server settings" open="{SPV3_SS}/server_settings_screen"/>', f'<on event="start" run="port lobby server settings" open="{SPV3_SS}/server_settings_screen"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    lines += _widget(
        f"{base}/lobby_button_add",
        [("type", "text"), ("width", 116), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "ADD PLAYER"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        [f'<on event="a" run="port lobby add player" open="{MT}/lobby/join4_screen"/>', f'<on event="start" run="port lobby add player" open="{MT}/lobby/join4_screen"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    lines += _widget(
        f"{base}/lobby_button_team",
        [("type", "text"), ("width", 128), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "SWITCH TEAM"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        ['<on event="a" run="swap player team"/>', '<on event="start" run="swap player team"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    lines += _widget(
        f"{base}/lobby_button_start",
        [("type", "text"), ("width", 112), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "START NOW"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        ['<on event="a" run="net game speed start"/>', '<on event="start" run="net game speed start"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    lines += _widget(
        f"{base}/lobby_button_leave",
        [("type", "text"), ("width", 94), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "LEAVE"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        ['<on event="a" run="mouse emit back event"/>', '<on event="start" run="mouse emit back event"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    return lines


def spv3_mp_map_select() -> list:
    base = SPV3_MAP
    lines = _widget(
        f"{base}/connected_map_select_wrapper",
        [("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child pause_game"), ("bitmap", "bitmaps/gradient")],
        ['<on event="b" run="port mcc host folder back"/>', '<on event="back" run="port mcc host folder back"/>', f'<child widget="{base}/mp_map_select_screen"/>'],
    )
    lines += _widget(
        f"{base}/header_select_map",
        [("controller", 1), ("left", 35), ("top", 11), ("width", 605), ("height", 59), ("bitmap", f"{MT}/mp_map_select/header_select_map")],
        [],
    )
    lines += _widget(
        f"{base}/mp_map_extended_desc",
        [("width", 640), ("height", 480)],
        ['<child widget="main_menu/current_profile_name"/>', f'<child widget="{base}/mp_map_right_item" x="22" y="2"/>'],
    )
    lines += _widget(
        f"{base}/mp_map_right_data",
        [("type", "text"), ("controller", 1), ("left", 417), ("top", 258), ("width", 146), ("height", 136), ("string_list", f"{MT}/mp_map_select/map_data"), ("string_index", 2), ("font", "ui\\small_ui"), ("color", "#FF2896FF")],
        [],
    )
    lines += _widget(
        f"{base}/mp_map_right_item",
        [("controller", 1), ("left", 406), ("top", 75), ("width", 162), ("height", 326)],
        [
            f'<child widget="{base}/mp_map_right_name"/>',
            f'<child widget="{base}/mp_map_right_pic"/>',
            f'<child widget="{base}/mp_map_right_data"/>',
            '<child widget="main_menu/solo_level_select/replay_level_right_name"/>',
            '<child widget="main_menu/solo_level_select/replay_level_right_pic"/>',
            '<child widget="main_menu/solo_level_select/replay_level_right_data"/>',
            '<child widget="main_menu/new_select/mcc_folder_name"/>',
            '<child widget="main_menu/new_select/mcc_folder_help"/>',
        ],
    )
    lines += _widget(
        f"{base}/mp_map_right_name",
        [("type", "text"), ("controller", 1), ("left", 417), ("top", 204), ("width", 146), ("height", 43), ("string_list", "main_menu/mp_map_list"), ("string_index", 2), ("font", "ui\\large_ui"), ("color", "#FF2896FF")],
        [],
    )
    lines += _widget(
        f"{base}/mp_map_right_pic",
        [("controller", 1), ("left", 419), ("top", 87), ("width", 140), ("height", 114), ("bitmap", "ui\\shell\\bitmaps\\mp_map_grafix")],
        [],
    )
    lines += _widget(
        f"{base}/mp_map_select_button_bar",
        [("type", "column_list"), ("width", 640), ("height", 28), ("flags", "pass_unhandled_to_focused_child left_right_tabs_items")],
        ['<data input="common button bar update"/>', f'<child widget="{base}/mp_map_select_button_ok" x="362" y="1"/>', '<child widget="common_button_back" x="504" y="1"/>'],
    )
    lines += _widget(
        f"{base}/mp_map_select_button_ok",
        [("type", "text"), ("width", 128), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("string_list", "strings/common_button_captions"), ("string_index", 1), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        ['<on event="a" run="emit custom activation event"/>', '<on event="start" run="emit custom activation event"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    rows = [f'<child widget="main_menu/new_select/list_item_{index}" x="20" y="{73 + 30 * index}"/>' for index in range(1, 11)]
    lines += _widget(
        f"{base}/mp_map_select_list_2",
        [("type", "column_list"), ("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child up_down_tabs_children"), ("description", f"{base}/mp_map_extended_desc")],
        [
            '<on event="created" run="mp level list initialize"/>',
            '<on event="deleted" run="mp level list dispose"/>',
            f'<on event="custom_activation" run="mp level select" open="{MT}/connected/gametype_select_screen_wrapper"/>',
            '<on event="b" run="port map list back"/>',
            '<on event="back" run="port map list back"/>',
            '<data input="mp map list update"/>',
            '<child widget="main_menu/new_select/list_item_0_map_kind" x="82" y="73"/>',
            *rows,
            f'<child widget="{base}/mp_map_select_button_bar" y="414"/>',
        ],
    )
    lines += _widget(
        f"{base}/mp_map_select_screen",
        [("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child pause_game"), ("bitmap", "bitmaps/gradient")],
        [
            '<on event="created" run="net server defer start"/>',
            '<on event="b" run="port mcc host folder back"/>',
            '<on event="back" run="port mcc host folder back"/>',
            '<child widget="main_menu/new_select/sel_list_desc_bkd"/>',
            f'<child widget="{base}/mp_map_select_list_2"/>',
            f'<child widget="{base}/header_select_map"/>',
        ],
    )
    return lines


def spv3_difficulty_select() -> list:
    base = SPV3_DIFF
    lines = _widget(
        f"{base}/difficulty_ext_desc",
        [("controller", 1), ("left", 275), ("top", 78), ("width", 320), ("height", 322), ("bitmap", "bitmaps/list_field"), ("color", "#FF0080FF")],
        [f'<child widget="{base}/difficulty_options" x="333" y="88"/>', f'<child widget="{base}/difficulty_extended_description"/>', '<child widget="main_menu/current_profile_name"/>'],
    )
    lines += _widget(
        f"{base}/difficulty_extended_description",
        [("type", "text"), ("controller", 1), ("left", 275), ("top", 78), ("width", 305), ("height", 322), ("string_list", "main_menu/difficulty_select/difficulty_descriptions"), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("text_x", 12), ("text_y", 220)],
        [],
    )
    lines += _widget(
        f"{base}/difficulty_options",
        [("controller", 1), ("width", 200), ("height", 211), ("bitmap", "ui\\shell\\main_menu\\difficulty_select\\difficulty_options")],
        [],
    )
    lines += _widget(
        f"{base}/difficulty_select_button_bar",
        [("type", "column_list"), ("width", 640), ("height", 28), ("flags", "pass_unhandled_to_focused_child left_right_tabs_items")],
        ['<data input="common button bar update"/>', f'<child widget="{base}/difficulty_select_button_ok" x="362" y="1"/>', '<child widget="common_button_back" x="504" y="1"/>'],
    )
    lines += _widget(
        f"{base}/difficulty_select_button_ok",
        [("type", "text"), ("width", 128), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("string_list", "strings/common_button_captions"), ("string_index", 1), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        [
            '<on event="a" run="set difficulty"/>',
            '<on event="start" run="set difficulty"/>',
            '<on event="a" run="main menu switch to solo game" branch="true"/>',
            '<on event="start" run="main menu switch to solo game" branch="true"/>',
            '<on event="left_mouse" run="mouse emit accept event"/>',
            f'<conditional widget="{SPV3_SS}/server_settings_screen" if_failed="true"/>',
        ],
    )
    lines += _widget(
        f"{base}/difficulty_select_list",
        [("type", "column_list"), ("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child up_down_tabs_items pass_handled_to_all_children"), ("description", f"{base}/difficulty_ext_desc")],
        [
            '<data input="difficulty menu update desc"/>',
            '<on event="created" run="difficulty menu init"/>',
            f'<child widget="{base}/kindergarten_difficulty_item"/>',
            f'<child widget="{base}/normal_difficulty_item"/>',
            f'<child widget="{base}/hard_difficulty_item"/>',
            f'<child widget="{base}/impossible_difficulty_item"/>',
            f'<child widget="{base}/difficulty_select_button_bar" y="414"/>',
        ],
    )
    lines += _widget(
        f"{base}/difficulty_select_list_screen",
        [("width", 640), ("height", 480), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/gradient")],
        [
            '<data input="warn if diff will nuke saved game"/>',
            f'<child widget="{base}/difficulty_select_list"/>',
            f'<child widget="{base}/warning_message" x="65" y="215"/>',
            f'<child widget="{base}/header_choose_difficulty"/>',
        ],
    )
    lines += _widget(
        f"{base}/header_choose_difficulty",
        [("controller", 1), ("left", 35), ("top", 11), ("width", 605), ("height", 59), ("bitmap", "main_menu/difficulty_select/header_choose_difficulty")],
        [],
    )
    diff_items = [
        ("kindergarten_difficulty_item", 78, "bitmaps/list_item_bkd_top", None),
        ("normal_difficulty_item", 111, "bitmaps/list_item_bkd", 1),
        ("hard_difficulty_item", 144, "bitmaps/list_item_bkd", 2),
        ("impossible_difficulty_item", 177, "bitmaps/list_item_bkd", 3),
    ]
    for item_name, top, bitmap, string_index in diff_items:
        lines += _widget(
            f"{base}/{item_name}",
            [("type", "text"), ("controller", 1), ("left", 51), ("top", top), ("width", 232), ("height", 32), ("bitmap", bitmap), ("string_list", "main_menu/difficulty_select/difficulty_options"), ("string_index", string_index), ("font", "ui\\large_ui"), ("color", "#FF0080FF"), ("text_x", 13), ("text_y", 5)],
            ['<on event="left_mouse" run="mouse emit accept event"/>', '<on event="a" run="difficulty item select"/>', '<on event="start" run="difficulty item select"/>'],
        )
    lines += _widget(
        f"{base}/warning_message",
        [("type", "text"), ("width", 210), ("height", 185), ("string_list", "main_menu/difficulty_select/warning_message"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF")],
        [],
    )
    return lines


def spv3_quit_select() -> list:
    base = SPV3_QUIT
    lines = _widget(
        f"{base}/quit_button_bar",
        [("type", "column_list"), ("width", 420), ("height", 24), ("flags", "pass_unhandled_to_focused_child up_down_tabs_items left_right_tabs_items")],
        [f'<child widget="{base}/quit_button_ok" x="0"/>', f'<child widget="{base}/quit_button_launchpad" x="146"/>', '<child widget="common_button_back" x="292"/>'],
    )
    lines += _widget(
        f"{base}/quit_button_ok",
        [("type", "text"), ("width", 128), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "QUIT"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        ['<on event="a" run="main menu quit game"/>', '<on event="start" run="main menu quit game"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    lines += _widget(
        f"{base}/quit_button_launchpad",
        [("type", "text"), ("width", 128), ("height", 24), ("bitmap", "bitmaps/text_button_background"), ("text", "LAUNCHPAD"), ("font", "ui\\small_ui"), ("color", "#FFFFFFFF"), ("align", "center"), ("text_y", 2)],
        ['<on event="a" run="port return to launchpad"/>', '<on event="start" run="port return to launchpad"/>', '<on event="left_mouse" run="mouse emit accept event"/>'],
    )
    lines += _widget(
        f"{base}/quit_screen",
        [("type", "text"), ("controller", 1), ("left", 78), ("top", 146), ("width", 518), ("height", 304), ("flags", "pass_unhandled_to_focused_child"), ("bitmap", "bitmaps/alert_bkd"), ("string_list", "main_menu/quit_select/header_quit_game_prompt"), ("font", "ui\\large_ui"), ("color", "#FF2896FF"), ("align", "center"), ("text_x", -17), ("text_y", 64)],
        ['<on event="b" back="true"/>', '<on event="back" back="true"/>', f'<child widget="{base}/quit_button_bar" x="110" y="305"/>', '<child widget="error/header_are_you_sure" x="246" y="155"/>'],
    )
    return lines


def spv3_files() -> dict:
    return {
        "lobby.xml": HEAD + spv3_lobby() + ["</menus>", ""],
        "server_settings.xml": HEAD + spv3_server_settings() + ["</menus>", ""],
        "mp_map_select.xml": HEAD + spv3_mp_map_select() + ["</menus>", ""],
        "difficulty_select.xml": HEAD + spv3_difficulty_select() + ["</menus>", ""],
        "quit_select.xml": HEAD + spv3_quit_select() + ["</menus>", ""],
    }


def main() -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for name, lines in spv3_files().items():
        (OUT_DIR / name).write_text("\n".join(lines), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
