#include "harness.h"

#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#endif

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define VALID_INDEX(index, count) ((index) >= 0 && (index) < (count))
#define NETWORK_GAME_MAXIMUM_PLAYER_COUNT 16
#define COOP_RESPAWN_CHECK_TICKS 15
#define COOP_LEVEL_START_TICKS 60

enum
{
	_game_connection_local = 0,
	_game_connection_network_client = 1,
	_game_connection_network_server = 2,
};

struct player_datum
{
	short identifier;
	boolean quit_out_of_game;
	long unit_index;
	long dead_unit_index;
	struct
	{
		short deaths;
	} statistics;
};

struct data_iterator
{
	long datum_index;
	int next;
};

static struct data_array *player_data;

static void data_iterator_new(struct data_iterator *i, struct data_array *array)
{
	(void)array;
	i->next = 0;
}

static void *data_iterator_next(struct data_iterator *i)
{
	while (i->next < player_data->maximum_count)
	{
		int slot = i->next++;
		struct player_datum *p = (void *)(player_data->data + slot * player_data->size);
		if (p->identifier)
		{
			i->datum_index = ((long)(unsigned short)p->identifier << 16) | slot;
			return p;
		}
	}
	return NULL;
}

static long tick;
static long main_loss_last_tick;
static boolean paused;
static boolean coop_active;
static boolean wipe_reverts;
static short connection;
static boolean spawn_should_fail;
static int reverts;
static int host_reverts;
static int on_revert_or_wipe_calls;
static int coop_won_calls;
static char const *last_coop_won_next = (char const *)-1;
static int spawns;

static struct
{
	boolean lost_map;
	boolean saving_map;
	short loss_timer;
} main_globals;

static struct
{
	boolean all_dead;
} players_state, *players_globals = &players_state;

static struct
{
	long respawn_wait_since;
} players_coop_state;

static long players_coop_spawn_beside_index = NONE;

static struct
{
	boolean active;
	boolean is_firefight;
	boolean wipe_triggered;
	long firefight_lives;
	long firefight_max_lives;
	long wipe_grace_ticks;
	long last_sync_tick;
} spv3_coop;

static long game_time_get(void) { return tick; }
static boolean game_time_get_paused(void) { return paused; }
static short game_connection(void) { return connection; }
static boolean network_coop_active(void) { return coop_active; }
static boolean network_coop_wipe_reverts(void) { return wipe_reverts; }
static boolean cinematic_in_progress(void) { return FALSE; }
static boolean players_are_all_dead(void) { return players_globals->all_dead; }
static boolean players_coop_waiting_to_start(long player_index) { (void)player_index; return FALSE; }
static long players_coop_respawn_unit(void) { return 100; }
static boolean players_coop_respawn_beside(long player_index, long anchor_unit_index)
{
	(void)player_index;
	return players_coop_spawn_beside_index == NONE || anchor_unit_index != NONE;
}
static real_point3d const *players_checkpoint_position(long player_index)
{
	static real_point3d pt = { 1.0f, 2.0f, 3.0f };
	(void)player_index;
	return &pt;
}
static boolean player_teleport(long player_index, long target, real_point3d const *p)
{
	(void)player_index;
	(void)target;
	(void)p;
	return TRUE;
}
static boolean player_place_beside_teammate(long player_index) { (void)player_index; return TRUE; }
static void game_state_revert(void) { reverts++; }
/* port: our main_lost_map_private also has the Iron skull branch (port/linux/game/skulls.c) */
enum { _skull_iron = 0 };
static boolean skull_active(short skull) { (void)skull; return FALSE; }
static short local_player_count(void) { return 1; }
static void main_reset_map(void) { }
static boolean main_coop_host_revert(void) { host_reverts++; return TRUE; }
static void spv3_coop_on_revert_or_wipe(void)
{
	on_revert_or_wipe_calls++;
	spv3_coop.firefight_lives = spv3_coop.firefight_max_lives;
	spv3_coop.wipe_triggered = FALSE;
}
static void network_game_server_port_cooperative_won(char const *next_map)
{
	coop_won_calls++;
	last_coop_won_next = next_map;
}

static void player_spawn(long player_index)
{
	int slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(player_index);
	struct player_datum *p = (void *)(player_data->data + slot * player_data->size);
	if (spawn_should_fail)
		return;
	p->unit_index = 100 + slot;
	spawns++;
}

boolean spv3_coop_player_may_respawn(long player_index);
void spv3_coop_note_player_respawned(long player_index);
void players_respawn_at_checkpoint(void);
boolean spv3_coop_handle_lost_map(void);
void main_lost_map(void);

#include "under_test.inc"

static long add_player(long unit_index, short deaths, long dead_unit_index)
{
	long id = datum_new(player_data);
	int slot = DATUM_INDEX_TO_ABSOLUTE_INDEX(id);
	struct player_datum *p;
	CHECK(id != NONE, "player table full");
	p = (void *)(player_data->data + slot * player_data->size);
	p->unit_index = unit_index;
	p->dead_unit_index = dead_unit_index;
	p->statistics.deaths = deaths;
	return id;
}

static struct player_datum *player_slot(int slot)
{
	return (void *)(player_data->data + slot * player_data->size);
}

static void setup_firefight(long lives, long max_lives)
{
	player_data = game_state_data_new("players", 4, sizeof(struct player_datum));
	tick = COOP_LEVEL_START_TICKS + COOP_RESPAWN_CHECK_TICKS;
	main_loss_last_tick = 0;
	paused = FALSE;
	connection = _game_connection_network_server;
	coop_active = TRUE;
	wipe_reverts = TRUE;
	spawn_should_fail = FALSE;
	reverts = host_reverts = on_revert_or_wipe_calls = coop_won_calls = spawns = 0;
	last_coop_won_next = (char const *)-1;
	memset(&main_globals, 0, sizeof(main_globals));
	memset(&players_state, 0, sizeof(players_state));
	memset(&players_coop_state, 0, sizeof(players_coop_state));
	memset(&spv3_coop, 0, sizeof(spv3_coop));
	spv3_coop.active = TRUE;
	spv3_coop.is_firefight = TRUE;
	spv3_coop.firefight_lives = lives;
	spv3_coop.firefight_max_lives = max_lives;
	spv3_coop.last_sync_tick = 123;
}

static void trigger_wipe(void)
{
	main_lost_map();
	tick += 92;
	main_lost_map_private();
}

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";

	CASE("countdown")
	{
		long p1;
		setup_firefight(2, 2);
		add_player(100, 0, NONE);
		p1 = add_player(NONE, 1, 201);
		CHECK(spv3_coop_player_may_respawn(p1), "p1 should respawn at 2 lives");
		CHECK(players_respawn_network_coop(FALSE), "first respawn should succeed");
		CHECK(player_slot(1)->unit_index == 101, "p1 should have unit");
		CHECK(spv3_coop.firefight_lives == 1, "expected 1 life left");
		CHECK(spv3_coop.last_sync_tick == NONE, "life decrement must invalidate sync");

		/* Kill p1 again; tick to next check interval */
		player_slot(1)->unit_index = NONE;
		player_slot(1)->statistics.deaths = 2;
		player_slot(1)->dead_unit_index = 202;
		spv3_coop.last_sync_tick = tick;
		tick += COOP_RESPAWN_CHECK_TICKS;
		CHECK(spv3_coop_player_may_respawn(p1), "p1 should respawn at 1 life");
		CHECK(players_respawn_network_coop(FALSE), "second respawn should succeed");
		CHECK(player_slot(1)->unit_index == 101, "p1 should spawn on last life");
		CHECK(spv3_coop.firefight_lives == 0, "expected 0 lives left");

		/* Third death at 0 lives: strictly blocked */
		player_slot(1)->unit_index = NONE;
		player_slot(1)->statistics.deaths = 3;
		tick += COOP_RESPAWN_CHECK_TICKS;
		CHECK(!spv3_coop_player_may_respawn(p1), "p1 must not respawn at 0 lives");
		players_respawn_network_coop(FALSE);
		CHECK(player_slot(1)->unit_index == NONE, "p1 stayed dead at 0 lives");
		CHECK(spv3_coop.firefight_lives == 0, "lives must stay 0");
	}
	else CASE("overdraft")
	{
		long p2;
		setup_firefight(1, 5);
		add_player(100, 0, NONE);
		add_player(NONE, 1, 201);
		p2 = add_player(NONE, 1, 202);
		players_respawn_network_coop(FALSE);
		CHECK(player_slot(1)->unit_index == 101, "p1 takes last life");
		CHECK(player_slot(2)->unit_index == NONE, "p2 blocked from overdraft");
		CHECK(!spv3_coop_player_may_respawn(p2), "p2 blocked after overdraft prevention");
		CHECK(spv3_coop.firefight_lives == 0, "lives exhausted to 0");
		CHECK(spawns == 1, "only 1 player should spawn");

		/* No-statistics scripted kill on checkpoint respawn path still deducts a life */
		setup_firefight(2, 2);
		add_player(NONE, 0, 200);
		players_respawn_at_checkpoint();
		CHECK(spv3_coop.firefight_lives == 1, "dead_unit_index without deaths must still deduct");
	}
	else CASE("zero-wipe")
	{
		setup_firefight(0, 5);
		add_player(NONE, 2, 200);
		add_player(NONE, 2, 201);
		players_globals->all_dead = TRUE;
		trigger_wipe();
		CHECK(coop_won_calls == 1, "0-lives wipe must end game via cooperative_won");
		CHECK(last_coop_won_next == NULL, "next_map must be NULL");
		CHECK(spawns == 0, "0-lives wipe must not respawn players");
		CHECK(reverts == 0 && host_reverts == 0, "0-lives wipe must not revert");
		CHECK(on_revert_or_wipe_calls == 0, "0-lives wipe must not call on_revert_or_wipe");
		CHECK(spv3_coop.firefight_lives == 0, "lives must remain 0");
		CHECK(spv3_coop.wipe_triggered == TRUE, "wipe_triggered must remain TRUE");
		CHECK(spv3_coop.last_sync_tick == NONE, "wipe must mark sync dirty");
	}
	else CASE("lives-left-wipe")
	{
		long p0;
		setup_firefight(1, 5);
		p0 = add_player(NONE, 1, 200);
		add_player(NONE, 1, 201);
		players_globals->all_dead = TRUE;
		spv3_coop.wipe_grace_ticks = 0;
		trigger_wipe();
		CHECK(coop_won_calls == 0, "wipe with 1 life remaining must not end game yet");
		CHECK(host_reverts == 0 && reverts == 0, "Firefight wipe must not revert waves");
		CHECK(on_revert_or_wipe_calls == 0, "must not refill lives");
		CHECK(spawns == 1 && player_slot(0)->unit_index == 100 && player_slot(1)->unit_index == NONE,
			"only p0 may take the 1 remaining life");
		CHECK(spv3_coop.firefight_lives == 0, "lives must decrement 1 -> 0, not refill to 5");
		CHECK(spv3_coop.wipe_grace_ticks == 0, "grace ticks must stay 0 after partial wipe");
		CHECK(!players_globals->all_dead, "all_dead cleared once p0 spawns");

		/* Immediate follow-up death 0 ticks later ends the game */
		player_slot(0)->unit_index = NONE;
		player_slot(0)->statistics.deaths = 2;
		players_globals->all_dead = TRUE;
		CHECK(!spv3_coop_player_may_respawn(p0), "no respawn on follow-up death");
		trigger_wipe();
		CHECK(coop_won_calls == 1 && last_coop_won_next == NULL, "follow-up wipe ends game");
		CHECK(spawns == 1, "no extra spawns after 0-lives wipe");
	}
	else CASE("spawn-fail-retry")
	{
		setup_firefight(2, 5);
		add_player(NONE, 1, 200);
		players_globals->all_dead = TRUE;
		spawn_should_fail = TRUE;
		trigger_wipe();
		CHECK(spawns == 0 && players_globals->all_dead, "failed spawn leaves all_dead TRUE");
		CHECK(coop_won_calls == 0, "failed spawn with lives remaining must not end game");
		CHECK(main_globals.lost_map == TRUE, "must re-arm main_lost_map when all_dead persists");
	}
	else CASE("unlimited")
	{
		long p0;
		setup_firefight(0, 0);
		p0 = add_player(NONE, 3, 200);
		add_player(NONE, 2, 201);
		players_globals->all_dead = TRUE;
		CHECK(spv3_coop_player_may_respawn(p0), "unlimited allows respawn");
		trigger_wipe();
		CHECK(coop_won_calls == 0, "unlimited Firefight never ends on wipe");
		CHECK(spawns == 2, "unlimited Firefight respawns everyone");
		CHECK(!players_globals->all_dead, "unlimited clears all_dead");
	}
	else CASE("isolation")
	{
		/* SPV3 Campaign (not Firefight) uses normal co-op revert path */
		setup_firefight(0, 0);
		spv3_coop.is_firefight = FALSE;
		add_player(NONE, 1, 200);
		players_globals->all_dead = TRUE;
		trigger_wipe();
		CHECK(coop_won_calls == 0 && host_reverts == 1, "campaign co-op must keep normal revert");

		/* OpenCE / Xbox (not SPV3) uses normal co-op revert path */
		setup_firefight(0, 0);
		spv3_coop.active = FALSE;
		add_player(NONE, 1, 200);
		players_globals->all_dead = TRUE;
		trigger_wipe();
		CHECK(coop_won_calls == 0 && host_reverts == 1, "non-SPV3 must keep normal revert");

		/* Client never runs host Firefight loss handler */
		setup_firefight(0, 5);
		connection = _game_connection_network_client;
		CHECK(!spv3_coop_handle_lost_map(), "client must return FALSE");
		CHECK(coop_won_calls == 0, "client must never trigger cooperative_won");
	}
	else
	{
		CHECK(0, "unknown test case: %s", case_name);
	}

	return 0;
}
