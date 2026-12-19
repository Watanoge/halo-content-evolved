from __future__ import annotations

import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
from harness import build, enum_with, function, read, run, structure  # noqa: E402


def _extract_rigs_array(src: str) -> str:
    match = re.search(
        r"static\s+struct\s+spv3_ragdoll_rig_desc\s+const\s+spv3_ragdoll_rigs\s*\[\s*SPV3_RAGDOLL_RIG_COUNT\s*\]\s*=\s*\{.*?\};",
        src,
        flags=re.DOTALL,
    )
    assert match, "spv3_ragdoll_rigs[SPV3_RAGDOLL_RIG_COUNT] table not found in spv3_ragdolls.c"
    return match.group(0)


def _extract_types() -> str:
    ragdoll_h = read("port/linux/game/spv3_ragdolls.h")
    ragdoll_c = read("port/linux/game/spv3_ragdolls.c")

    parts = [
        enum_with(ragdoll_h, "SPV3_RAGDOLL_FACTION_FLOOD"),
        enum_with(ragdoll_h, "SPV3_RAGDOLL_MAX_ACTIVE"),
        structure(ragdoll_h, "spv3_ragdoll_brace"),
        structure(ragdoll_h, "spv3_ragdoll_body"),
        structure(ragdoll_h, "spv3_loose_prop"),
        structure(ragdoll_h, "spv3_swaying_plant"),
        "typedef boolean (*spv3_ragdoll_collide_fn)(\n"
        "\tvoid *ctx,\n"
        "\tlong ignore_object_index,\n"
        "\treal_point3d const *start,\n"
        "\treal_vector3d const *delta,\n"
        "\treal_point3d *hit_point,\n"
        "\treal_vector3d *hit_normal);",
        enum_with(ragdoll_c, "SPV3_RAGDOLL_SOLVER_ITERS"),
        structure(ragdoll_c, "spv3_ragdoll_rig_desc"),
        _extract_rigs_array(ragdoll_c),
    ]
    return "\n\n".join(parts) + "\n"


def _extract_under_test() -> str:
    ragdoll_c = read("port/linux/game/spv3_ragdolls.c")
    tr_c = read("port/linux/game/opensauce_transforms.c")

    parts = [
        function(ragdoll_c, "spv3_ragdoll_contains_ci"),
        function(ragdoll_c, "spv3_ragdoll_path_equal_ci"),
        function(ragdoll_c, "spv3_ragdoll_find_rig"),
        function(ragdoll_c, "spv3_ragdoll_rig_name"),
        function(ragdoll_c, "spv3_ragdoll_node_is_simulated"),
        function(ragdoll_c, "spv3_ragdoll_weight_scale"),
        function(ragdoll_c, "spv3_ragdoll_impulse_multiplier"),
        function(ragdoll_c, "spv3_ragdoll_explosion_strength_multiplier"),
        function(ragdoll_c, "spv3_ragdoll_should_take_over"),
        function(ragdoll_c, "spv3_scenery_is_plant"),
        function(ragdoll_c, "spv3_scenery_is_loose"),
        function(ragdoll_c, "spv3_scenery_mass_kg"),
        function(ragdoll_c, "spv3_rd_finite_float"),
        function(ragdoll_c, "spv3_rd_finite_matrix4x3"),
        function(ragdoll_c, "spv3_rd_vec_len"),
        function(ragdoll_c, "spv3_rd_vec_norm"),
        function(ragdoll_c, "spv3_rd_cross"),
        function(ragdoll_c, "spv3_rd_dot"),
        function(ragdoll_c, "spv3_rd_rot3_vec"),
        function(ragdoll_c, "spv3_rd_rot4_vec"),
        function(ragdoll_c, "spv3_rd_rot4_transpose_vec"),
        function(ragdoll_c, "spv3_rd_orthonormalize"),
        function(ragdoll_c, "spv3_rd_rot_between_vectors"),
        function(ragdoll_c, "spv3_rd_mul_rot3"),
        function(ragdoll_c, "spv3_rd_basis_from_two_axes"),
        function(ragdoll_c, "spv3_rd_transpose3"),
        function(ragdoll_c, "spv3_rd_invert_rigid4x3"),
        function(ragdoll_c, "spv3_rd_mul4x3"),
        function(ragdoll_c, "spv3_rd_solve_distance"),
        function(ragdoll_c, "spv3_rd_enforce_cone"),
        function(ragdoll_c, "spv3_rd_rot_from_axis_angle"),
        function(ragdoll_c, "spv3_explosion_falloff"),
        function(ragdoll_c, "spv3_plant_apply_blast"),
        function(ragdoll_c, "spv3_plant_step_spring"),
        function(ragdoll_c, "spv3_prop_support_distance"),
        function(ragdoll_c, "spv3_prop_world_aabb"),
        function(ragdoll_c, "spv3_prop_is_stacked_above"),
        function(ragdoll_c, "spv3_prop_rebuild_matrices"),
        function(ragdoll_c, "spv3_prop_apply_blast"),
        function(ragdoll_c, "spv3_prop_solve_step_ex"),
        function(ragdoll_c, "spv3_prop_solve_step"),
        function(ragdoll_c, "spv3_prop_check_static_ground"),
        function(ragdoll_c, "spv3_loose_prop_select_eviction_slot"),
        function(ragdoll_c, "spv3_scenery_physics_authoritative"),
        function(ragdoll_c, "spv3_ragdoll_find_slot"),
        function(ragdoll_c, "spv3_loose_prop_find_slot"),
        function(ragdoll_c, "spv3_plant_find_slot"),
        function(ragdoll_c, "spv3_prop_commit_scenery_transform"),
        function(ragdoll_c, "spv3_prop_wake_supported_above"),
        function(ragdoll_c, "spv3_ragdoll_scenery_tick"),
        function(ragdoll_c, "spv3_ragdoll_node_matrices"),
        function(ragdoll_c, "spv3_ragdoll_adjust_bounding_sphere"),
        function(ragdoll_c, "spv3_ragdoll_include_rendered_objects"),
        function(ragdoll_c, "spv3_ragdoll_rebuild_matrices"),
        function(ragdoll_c, "spv3_ragdoll_solve_body"),
        function(tr_c, "opensauce_transform_fix_should_release"),
    ]
    return "\n\n".join(parts) + "\n"


def _build_binary() -> pathlib.Path:
    return build(
        "spv3_goal8_physics",
        (("types.inc", _extract_types()), ("under_test.inc", _extract_under_test())),
    )


def _assert_case(case: str) -> None:
    binary = _build_binary()
    status, output = run(binary, case)
    assert status == 0, output


def test_goal8_c_rigs_and_bones() -> None:
    _assert_case("canonical-rigs-and-bones")


def test_goal8_c_looseness_and_sleep() -> None:
    _assert_case("looseness-and-sleep")


def test_goal8_c_death_anim_and_explosion_mult() -> None:
    _assert_case("death-anim-and-explosion-mult")


def test_goal8_c_loose_scenery_and_prop_solver() -> None:
    _assert_case("loose-scenery-and-prop-solver")


def test_goal8_c_plant_spring_and_transform_fix() -> None:
    _assert_case("plant-spring-and-transform-fix")


def test_goal8_c_freefall_antipop_antiworm() -> None:
    _assert_case("freefall-antipop-antiworm")


def test_goal8_c_nan_safety() -> None:
    _assert_case("nan-safety")


def test_goal8_c_scenery_flush_and_airborne_nosleep() -> None:
    _assert_case("scenery-flush-and-airborne-nosleep")


def test_goal8_c_scenery_tick_sync_and_rollback() -> None:
    _assert_case("scenery-tick-sync-and-rollback")


def test_goal8_c_scenery_coop_client_and_stack_wake() -> None:
    _assert_case("scenery-coop-client-and-stack-wake")


def test_goal8_c_scenery_antifreeze_and_eviction() -> None:
    _assert_case("scenery-antifreeze-and-eviction")


def test_goal8_c_ragdoll_cross_cluster_visibility() -> None:
    _assert_case("ragdoll-cross-cluster-visibility")


def test_goal8_wiring_and_isolation_guards() -> None:
    ragdoll_c = read("port/linux/game/spv3_ragdolls.c")
    subengine_c = read("port/linux/game/cache_subengine.c")
    damage_c = read("source/objects/damage.c")
    tr_c = read("port/linux/game/opensauce_transforms.c")
    config_c = read("port/linux/src/port_config.c")
    readme = read("port/linux/README.md")
    art_c = read("port/linux/src/launchpad_art.c")

    assert "spv3.world_physics" in config_c
    assert "spv3.ragdoll_death_anim" in config_c
    assert "HALO_SPV3_WORLD_PHYSICS" in config_c
    assert "HALO_SPV3_RAGDOLL_DEATH_ANIM" in config_c
    assert "spv3.world_physics" in readme
    assert "spv3.ragdoll_death_anim" in readme

    # SPV3-only runtime gates and zero loose weapons per spv3.4_extras.ini (loose_weapons = 0)
    assert "launchpad_is_spv3_theme_active()" in ragdoll_c
    assert "spv3_ragdolls_active()" in ragdoll_c
    assert "_unit_placed_here_dead_bit" in ragdoll_c
    assert "spv3_ragdoll_note_explosion" in damage_c
    assert "_object_type_weapon" not in ragdoll_c
    assert "spv3_ragdoll_scenery_tick" in subengine_c
    assert "_collision_test_objects_bipeds_bit" in ragdoll_c
    assert "object_set_position" in ragdoll_c
    assert "prop->is_item" in ragdoll_c
    assert "_object_outside_of_map_bit" in ragdoll_c
    assert "_object_connected_to_map_bit" in ragdoll_c
    assert "os_transform_rule_count <= 0" in tr_c
    assert "OS_TRANSFORM_STUCK_MAX_TICKS" in tr_c

    assert "spv3_prop_ground_collide" in ragdoll_c
    assert "spv3_ragdoll_include_rendered_objects" in read("source/render/render_objects.c")
    assert "spv3_ragdoll_adjust_bounding_sphere" in read("source/camera/dead_camera.c")
    menu_tags_c = read("port/linux/game/menu_tags.c")
    assert "ui_patch_escape_to_widget" in menu_tags_c
    assert "xbox_quit_only" in menu_tags_c
    assert "launchpad_art_clear_xbox_sources" in art_c
    clear_body = function(art_c, "launchpad_art_clear_cached_sources")
    assert "LP_CARD_XBOX" not in clear_body and "LP_CARD_OPENCE" not in clear_body
