"""Phase 1 regression tests for cache_subengine lifecycle isolation and opensauce_cache policy."""
import re
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import build, enum_with, function, read, run, structure


def _extract_regex(source, pattern):
    m = re.search(pattern, source, re.M | re.S)
    if not m:
        raise LookupError(f"declaration not found: {pattern}")
    return m.group(0)


def _generated():
    sub_h = read("port/linux/game/cache_subengine.h")
    sub_c = read("port/linux/game/cache_subengine.c")
    os_c = read("port/linux/game/opensauce_cache.c")

    parts = [
        enum_with(sub_h, "_cache_subengine_none"),
        structure(sub_h, "cache_subengine_ops"),
        enum_with(os_c, "OPENSAUCE_MARKER_YELO"),
        function(os_c, "os_cache_stricmp"),
        function(os_c, "os_cache_strnicmp"),
        function(os_c, "opensauce_path_is_yelo"),
        function(os_c, "opensauce_path_is_spv3"),
        function(os_c, "opensauce_cache_commit_bytes"),
        function(os_c, "opensauce_tag_cache_has_markers"),
        function(os_c, "opensauce_cache_classify_loaded"),
        function(os_c, "opensauce_cache_route_scenario"),
        "void cache_subengine_deactivate(void);",
        _extract_regex(sub_c, r"static struct\s*\{.*?\}\s*g_cache_subengine;"),
        function(sub_c, "subengine_opensauce_on_tags_loaded"),
        function(sub_c, "subengine_opensauce_on_tags_unloaded"),
        function(sub_c, "subengine_opensauce_on_map_dispose"),
        function(sub_c, "subengine_opensauce_on_post_hs_tick"),
        function(sub_c, "subengine_spv3_on_tags_unloaded"),
        function(sub_c, "subengine_spv3_on_map_initialize"),
        function(sub_c, "subengine_spv3_on_map_dispose"),
        function(sub_c, "subengine_spv3_on_post_hs_tick"),
        _extract_regex(
            sub_c,
            r"static struct cache_subengine_ops const cache_subengine_table\[NUMBER_OF_CACHE_SUBENGINES\]\s*=\s*\{.*?\n\};",
        ),
        function(sub_c, "active_ops"),
        function(sub_c, "cache_subengine_active"),
        function(sub_c, "cache_subengine_is_custom_edition_family"),
        function(sub_c, "cache_subengine_is_opensauce"),
        function(sub_c, "cache_subengine_is_spv3"),
        function(sub_c, "cache_subengine_initialize"),
        function(sub_c, "cache_subengine_dispose"),
        function(sub_c, "cache_subengine_activate"),
        function(sub_c, "cache_subengine_deactivate"),
        function(sub_c, "cache_subengine_on_map_initialize"),
        function(sub_c, "cache_subengine_on_map_started"),
        function(sub_c, "cache_subengine_on_map_dispose"),
        function(sub_c, "cache_subengine_on_pre_tick"),
        function(sub_c, "cache_subengine_on_post_hs_tick"),
        function(sub_c, "cache_subengine_on_pre_frame"),
        function(sub_c, "cache_subengine_on_post_frame"),
        function(sub_c, "cache_subengine_on_mode_switch"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    [
        "classify-ce-opensauce-spv3",
        "subengine-lifecycle-isolation",
        "spv3-scenario-routing",
    ],
)
def test_cache_subengine_isolation_unit(case):
    status, output = run(build("cache_subengine_isolation", _generated()), case)
    assert status == 0, output


def test_phase1_core_isolation_wiring():
    game_c = read("source/game/game.c")
    assert '#include "cache_subengine.h"' in game_c
    for removed_inc in (
        '#include "opensauce_hs.h"',
        '#include "spv3_coop.h"',
        '#include "spv3_ragdolls.h"',
        '#include "ce_lua.h"',
    ):
        assert removed_inc not in game_c
    for hook in (
        "cache_subengine_initialize()",
        "cache_subengine_dispose()",
        "cache_subengine_on_pre_tick()",
        "cache_subengine_on_post_hs_tick()",
        "cache_subengine_on_map_started(",
        "cache_subengine_on_map_initialize()",
        "cache_subengine_on_map_dispose()",
        "cache_subengine_on_pre_frame(",
        "cache_subengine_on_post_frame(",
    ):
        assert hook in game_c

    cache_c = read("source/cache/cache_files.c")
    assert "opensauce_cache_route_scenario(" in cache_c
    assert "cache_subengine_activate(_cache_subengine_mcc" in cache_c
    assert "cache_subengine_activate(\n\t\t\t\t_cache_subengine_xbox" in cache_c
    assert "cache_subengine_deactivate()" in cache_c

    tex_c = read("source/cache/xbox_texture_cache.c")
    assert "opensauce_cache_loaded()" in tex_c

    ce_c = read("port/linux/game/custom_edition_cache.c")
    assert "opensauce_cache_classify_loaded(" in ce_c
    assert "cache_subengine_activate(" in ce_c
    assert "cache_subengine_deactivate()" in ce_c
    assert "opensauce_cache_spv3_loaded()" in ce_c

    os_hs = read("port/linux/game/opensauce_hs.c")
    on_load = function(os_hs, "opensauce_map_on_load")
    assert "if (cache_subengine_is_spv3())" in on_load
    pp_cfg = function(os_hs, "opensauce_hs_get_postprocess_config")
    assert "spv3_active && (!opensauce_spv3_cfg_initialized" in pp_cfg
