"""SPV3.4 Goal 4 (Clean-Room PBD Ragdoll Physics + 9 Body Weights + SPV3 Video UI) tests."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import build, enum_with, function, read, run, structure


def _generated():
    rd_h = read("port/linux/game/spv3_ragdolls.h")
    rd_c = read("port/linux/game/spv3_ragdolls.c")
    parts = [
        enum_with(rd_h, "SPV3_RAGDOLL_FACTION_FLOOD"),
        enum_with(rd_h, "SPV3_RAGDOLL_MAX_ACTIVE"),
        structure(rd_h, "spv3_ragdoll_brace"),
        structure(rd_h, "spv3_ragdoll_body"),
        "typedef boolean (*spv3_ragdoll_collide_fn)(\n"
        "\tvoid *ctx,\n"
        "\tlong ignore_object_index,\n"
        "\treal_point3d const *start,\n"
        "\treal_vector3d const *delta,\n"
        "\treal_point3d *hit_point,\n"
        "\treal_vector3d *hit_normal);",
        enum_with(rd_c, "SPV3_RAGDOLL_SOLVER_ITERS"),
        function(rd_c, "spv3_ragdoll_contains_ci"),
        function(rd_c, "spv3_ragdoll_classify_faction"),
        function(rd_c, "spv3_ragdoll_tag_is_excluded"),
        function(rd_c, "spv3_ragdoll_node_is_simulated"),
        function(rd_c, "spv3_ragdoll_weight_scale"),
        function(rd_c, "spv3_ragdoll_impulse_multiplier"),
        function(rd_c, "spv3_rd_finite_float"),
        function(rd_c, "spv3_rd_finite_matrix4x3"),
        function(rd_c, "spv3_rd_vec_len"),
        function(rd_c, "spv3_rd_vec_norm"),
        function(rd_c, "spv3_rd_cross"),
        function(rd_c, "spv3_rd_dot"),
        function(rd_c, "spv3_rd_rot3_vec"),
        function(rd_c, "spv3_rd_rot4_vec"),
        function(rd_c, "spv3_rd_orthonormalize"),
        function(rd_c, "spv3_rd_rot_between_vectors"),
        function(rd_c, "spv3_rd_mul_rot3"),
        function(rd_c, "spv3_rd_basis_from_two_axes"),
        function(rd_c, "spv3_rd_transpose3"),
        function(rd_c, "spv3_rd_mul4x3"),
        function(rd_c, "spv3_rd_solve_distance"),
        function(rd_c, "spv3_rd_enforce_cone"),
        function(rd_c, "spv3_ragdoll_rebuild_matrices"),
        function(rd_c, "spv3_ragdoll_solve_body"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    [
        "faction-classify-and-exclude",
        "pbd-drop-skinning-weight-and-sleep",
    ],
)
def test_spv3_goal4_ragdoll_solver(case):
    status, output = run(build("spv3_goal4_ragdolls", _generated()), case)
    assert status == 0, output


def test_spv3_goal4_config_docs_ui_and_engine_wiring():
    cfg = read("port/linux/src/port_config.c")
    readme = read("port/linux/README.md")
    menu_inl = read("port/linux/game/custom_edition_menu_settings.inl")
    art_c = read("port/linux/src/launchpad_art.c")
    tags_c = read("port/linux/game/menu_tags.c")

    for key, env_name in (
        ("spv3.ragdolls", "HALO_SPV3_RAGDOLLS"),
        ("spv3.bw_flood", "HALO_SPV3_BW_FLOOD"),
        ("spv3.bw_marines", "HALO_SPV3_BW_MARINES"),
        ("spv3.bw_crewmen", "HALO_SPV3_BW_CREWMEN"),
        ("spv3.bw_elites", "HALO_SPV3_BW_ELITES"),
        ("spv3.bw_brutes", "HALO_SPV3_BW_BRUTES"),
        ("spv3.bw_jackals", "HALO_SPV3_BW_JACKALS"),
        ("spv3.bw_grunts", "HALO_SPV3_BW_GRUNTS"),
        ("spv3.bw_hunters", "HALO_SPV3_BW_HUNTERS"),
        ("spv3.bw_other", "HALO_SPV3_BW_OTHER"),
    ):
        assert f'"{key}"' in cfg, f"missing {key} in port_config.c"
        assert env_name in cfg and env_name in readme, f"missing {env_name} in cfg/readme"

    assert "#define VIDEO_CHOICES 67" in menu_inl
    assert "#define VIDEO_ENTRIES 6" in menu_inl
    for label in (
        'L"RAGDOLL PHYSICS:"',
        'L"FLOOD:"',
        'L"MARINES / ODSTS:"',
        'L"CREWMEN:"',
        'L"ELITES:"',
        'L"BRUTES:"',
        'L"JACKALS / SKIRMISHERS:"',
        'L"GRUNTS:"',
        'L"HUNTERS:"',
        'L"EVERYONE ELSE:"',
    ):
        assert label in menu_inl, f"missing {label} in custom_edition_menu_settings.inl"

    assert '"spv3_video_bg_"' in art_c
    for i in range(7):
        assert f"launchpad:spv3_video_bg_{i}" in tags_c

    assert r"spv3\\video_settings\\spv3_video_bg" in tags_c
    assert "spv3_ragdoll_node_matrices" in read("source/objects/objects.c")
    assert "spv3_ragdoll_object_deleted" in read("source/objects/objects.c")
    assert "spv3_ragdoll_adjust_bounding_sphere" in read("source/objects/objects.h")
    assert "spv3_ragdoll_adjust_bounding_sphere" in read("source/render/render_objects.c")
    assert "spv3_ragdoll_on_unit_died" in read("source/units/units.c")
    assert "spv3_ragdoll_note_damage" in read("source/objects/damage.c")
    assert "spv3_ragdoll_step" in read("source/render/render.c")
    assert "spv3_ragdoll_reset" in read("port/linux/game/cache_subengine.c")
    assert "cache_subengine_on_map_initialize" in read("source/game/game.c")
