"""SPV3.4 Co-op Firefight shared lives deduction, overdraft block, and Game Over tests."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import CHECK_FAILED, build, function, mutated, read, run  # noqa: E402


def _generated(fault=False):
    coop = read("port/linux/game/spv3_coop.c")
    players = read("source/game/players.c")
    main = read("source/main/main.c")
    handle_lost = function(coop, "spv3_coop_handle_lost_map")
    if fault:
        handle_lost = mutated(
            handle_lost,
            "network_game_server_port_cooperative_won(NULL);",
            "players_respawn_at_checkpoint();",
        )
    parts = [
        function(coop, "spv3_coop_player_may_respawn"),
        function(coop, "spv3_coop_note_player_respawned"),
        function(players, "players_respawn_network_coop"),
        function(players, "players_respawn_at_checkpoint"),
        handle_lost,
        function(main, "main_lost_map"),
        function(main, "main_death_timer_expired"),
        function(main, "main_lost_map_private"),
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    ["countdown", "overdraft", "zero-wipe", "lives-left-wipe", "spawn-fail-retry", "unlimited", "isolation"],
)
def test_spv3_firefight_lives(case):
    status, output = run(build("spv3_firefight_lives", _generated()), case)
    assert status == 0, output


def test_negative_control():
    status, output = run(build("spv3_firefight_lives", _generated(fault=True)), "zero-wipe")
    assert status == CHECK_FAILED, output
