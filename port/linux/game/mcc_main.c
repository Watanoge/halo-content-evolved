/* MCC transitions use the native menu lifecycle, without selecting Xbox
 * campaign progression or its credits movie for a standalone MCC scenario. */
#include "cseries.h"
#include "errors.h"
#include "main/main.h"
#include "interface/ui_widget.h"
#include "networking/network_game_globals.h"
#include "mcc_cache.h"
#include "custom_edition_cache.h"
#include "mcc_main.h"
#include "mcc_errors.h"
#include "mcc_maps.h"
#include "mcc_progress.h"
#include "mcc_ui.h"
#include "game/game.h"
#include "networking/network_server_manager.h"
#include "networking/network_game_manager.h"
#include "tag_files/tag_files.h"
#include "custom_edition_cache.h"
#include "launchpad_mode.h"
#include "../src/port_config.h"
#include <stdio.h>

extern int halo_server_mode(void);

/* The script may spell a path or .map suffix, but only its last component
 * names a mission, and it remains in the current package. */
boolean mcc_main_script_level_resolve(char const *current, char const *requested, char *next, size_t size)
{
    char const *leaf = requested;
    char const *cursor;
    char const *separator;
    char candidate[160];
    size_t length;
    short index;

    if (!current || !mcc_level_name(current) || !requested || !next || !size) return FALSE;
    separator = strrchr(current, '\\');
    if (!separator) return FALSE;
    for (cursor = requested; *cursor; cursor++) {
        if (*cursor == '\\' || *cursor == '/') leaf = cursor + 1;
    }
    length = strlen(leaf);
    if (length > 4 && !_stricmp(leaf + length - 4, ".map")) length -= 4;
    if (!length || length > 64) return FALSE;
    snprintf(candidate, sizeof(candidate), "%.*s\\%.*s", (int)(separator - current), current, (int)length, leaf);
    index = mcc_maps_find(candidate);
    if (index == NONE || !mcc_maps_campaign(index) || strlen(mcc_maps_level_name(index)) >= size) return FALSE;
    csstrncpy(next, mcc_maps_level_name(index), size - 1);
    next[size - 1] = 0;
    return TRUE;
}

boolean mcc_main_campaign_won(char const *requested)
{
    struct network_game *game;
    char const *current;
    char next[64];
    wchar_t text[512];
    int state;
    boolean server;
    /* A mission the scripts named is the package's own: no manifest needed. */
    if (!mcc_cache_tags_loaded() || mcc_cache_scenario_type() != 0 ||
        (!requested && !config_boolean("game.mcc_campaigns"))) return FALSE;
    /* Clients follow the host's existing round/settings messages. */
    if (game_connection() == _game_connection_network_client) return TRUE;
    server = game_connection() == _game_connection_network_server;
    game = server ? network_game_get_game() : NULL;
    current = game ? game->map.name : main_get_map_name();
    mcc_progress_complete(current, game_difficulty_level_get());
    if (requested && strlen(requested) < sizeof(next)) {
        strcpy(next, requested);
        state = 1;
    } else {
        state = mcc_maps_next_mission(current, next);
    }
    if (state < 0) {
        error(_error_silent, "mcc campaign: next mission for %s is unavailable: %s", current, next);
        mcc_error_text(current, "The next campaign mission is missing or invalid. Install the complete package; no mission was skipped.", text, 512);
        display_error_text_deferred(text, 0);
    }
    if (server) {
        /* Ending a campaign returns to the lobby on its last selection;
         * it never wraps to the first mission or chooses an Xbox level. */
        mcc_ui_network_campaign_won(state == 1 ? next : NULL);
    } else if (state == 1) {
        error(_error_silent, "mcc campaign: advancing from %s to %s", current, next);
        main_set_map_name(next);
        main_disallow_persistent_storage();
    } else {
        error(_error_silent, "mcc campaign: %s completed; returning to the menu", current);
        main_goto_main_menu();
    }
    return TRUE;
}

boolean mcc_main_map_completed(void)
{
    if (!mcc_cache_tags_loaded()) return FALSE;
    /* Unknown campaign levels reach main_roll_credits. MCC packages have
     * no native next-level mapping: return normally instead of starting the
     * Xbox outro immediately after menu precaching. That movie borrows and
     * protects texture-cache memory while menu reads may still be pending. */
    error(_error_silent, "mcc: scenario completed; returning to the menu (select the next campaign map manually)");
    main_goto_main_menu();
    return TRUE;
}

boolean mcc_main_load_failed(char const *name)
{
    wchar_t text[512];
    if (!mcc_level_name(name)) return FALSE;
    error(_error_silent, "mcc: returning to the menu after failed load of %s", name);
    mcc_error_text(name,"Its level could not be prepared. See debug.txt for the failing setup check.",text,512);
    display_error_text_when_main_menu_loaded(text);
    errors_clear();
    main_goto_main_menu();
    main_menu_load();
    return TRUE;
}

boolean mcc_main_network_load_failed(char const *name)
{
    wchar_t text[512];
    if (!mcc_level_name(name)) return FALSE;
    error(_error_silent, "mcc: ending the network session after failed load of %s", name);
    mcc_error_text(name,"Its level could not be prepared. See debug.txt for the failing setup check.",text,512);
    display_error_text_when_main_menu_loaded(text);
    errors_clear();
    /* This runs inside a network receive callback. Queue both operations:
     * the next frame needs the menu's globals before input_abstraction_update,
     * which runs before the normal network abort is processed. Do not free
     * the connection or load the menu on this receive stack. */
    network_game_abort();
    main_goto_main_menu();
    return TRUE;
}

/* A Custom Edition, OpenSauce or SPV3 map the game cannot run goes back to
 * the menus with why (custom_edition_cache_last_error), as an MCC map's does,
 * and not to an empty screen: its load is not retried. */
static void custom_edition_format_load_error(char const *name, wchar_t *out, size_t count)
{
    char const *bare = tag_name_strip_path(name);
    char const *reason = custom_edition_cache_last_error();
    char message[512];
    size_t i;

    if (!out || !count) return;
    if (!bare || !bare[0]) bare = "(unknown)";
    if (!reason || !reason[0])
        reason = "The map could not be loaded. See debug.txt for details.";
    snprintf(message, sizeof(message), "%s: %s", bare, reason);
    for (i = 0; message[i] && i < count - 1; i++)
    {
        unsigned char c = (unsigned char)message[i];
        out[i] = (c >= 32 && c < 127) ? (wchar_t)c : L'?';
    }
    out[i] = 0;
}

static boolean custom_edition_load_failure_recoverable(char const *name)
{
    char const *bare;

    if (!name || !name[0])
        return FALSE;
    bare = tag_name_strip_path(name);
    if (!bare || !bare[0] || !csstrcasecmp(bare, "ui"))
        return FALSE;
    /* (SPV3's levels are named as the Xbox's, opensauce_cache_route_scenario) */
    return custom_edition_level_name(name) ||
        (!halo_server_mode() && launchpad_spv3_full_ui_active());
}

boolean custom_edition_main_load_failed(char const *name)
{
    wchar_t text[512];

    if (!custom_edition_load_failure_recoverable(name))
        return FALSE;
    error(_error_silent, "custom edition: returning to the menu after failed load of %s", name);
    custom_edition_format_load_error(name, text, NUMBEROF(text));
    display_error_text_when_main_menu_loaded(text);
    errors_clear();
    main_goto_main_menu();
    main_menu_load();
    return TRUE;
}

boolean custom_edition_main_network_load_failed(char const *name)
{
    wchar_t text[512];

    if (!custom_edition_load_failure_recoverable(name))
        return FALSE;
    error(_error_silent, "custom edition: ending the network session after failed load of %s", name);
    custom_edition_format_load_error(name, text, NUMBEROF(text));
    display_error_text_when_main_menu_loaded(text);
    errors_clear();
    /* (as mcc_main_network_load_failed: queued, from the receive callback) */
    network_game_abort();
    main_goto_main_menu();
    return TRUE;
}
