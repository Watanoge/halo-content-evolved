/* MCC conversion runs synchronously on the render thread. Present only the
 * standalone loading effect: normal frames can dereference unfinished tags.
 * A Custom Edition map's load uses it too (custom_edition_cache.c,
 * custom_edition_sounds.c): it is read in place, never copied into the
 * cache under the stock loading screen, and its load (its sounds decoded,
 * a custom campaign's levels a minute and more on the Switch) would
 * otherwise show the last frame frozen. */
#include "cseries.h"
#include "errors.h"
#include "mcc_cache.h"
#include "custom_edition_cache.h"
#include "mcc_loading.h"
#include "mcc_load_network.h"
#include "map_loading.h"
#include "modern_shadows.h"
#include "launchpad_mode.h"
#include "spv3_coop.h"
#include <ctype.h>
#include <string.h>

static struct {
    int active, drawing, stage;
    real progress;
} mcc_loading;

/* Stage weights describe completed work, not an estimate of seconds left. */
static real const mcc_loading_limits[] = {0.001f, 0.12f, 0.16f, 0.22f,
    0.30f, 0.55f, 0.88f, 0.96f, 0.99f};

void mcc_loading_pulse(void)
{
    if (mcc_loading.drawing) return;
    mcc_load_network_pulse();
    if (mcc_loading.active) {
        mcc_loading.drawing = 1;
        map_loading_conversion(mcc_loading.progress);
        mcc_loading.drawing = 0;
    }
}

static int loading_stricmp(char const *a, char const *b)
{
    unsigned char ca;
    unsigned char cb;

    while (*a && *b) {
        ca = (unsigned char)tolower((unsigned char)*a++);
        cb = (unsigned char)tolower((unsigned char)*b++);
        if (ca != cb)
            return (int)ca - (int)cb;
    }
    return (int)(unsigned char)tolower((unsigned char)*a) -
        (int)(unsigned char)tolower((unsigned char)*b);
}

static int loading_is_ui_map(char const *name)
{
    char const *base;
    char const *slash;
    char const *backslash;

    if (!name)
        return 0;
    slash = strrchr(name, '/');
    backslash = strrchr(name, '\\');
    base = name;
    if (slash && backslash)
        base = (slash > backslash ? slash : backslash) + 1;
    else if (slash)
        base = slash + 1;
    else if (backslash)
        base = backslash + 1;
    return loading_stricmp(base, "ui") == 0 ||
        loading_stricmp(base, "ui.map") == 0 ||
        loading_stricmp(base, "ui.yelo") == 0;
}

int mcc_loading_begin(char const *name)
{
    int is_mcc;
    int is_spv3;

    if (mcc_loading.active) return 0;
    mcc_load_network_begin(name);
    is_mcc = mcc_level_name(name) ? 1 : 0;
    /* (an SPV3 level loads as a Custom Edition map, read from its .yelo) */
    is_spv3 = (!is_mcc && (spv3_coop_is_spv3_map(name) ||
        (launchpad_active_title() == _launchpad_title_spv3 &&
            custom_edition_spv3_map_present(name)))) ? 1 : 0;
    if (loading_is_ui_map(name) ||
        (!is_mcc && !is_spv3 && !custom_edition_level_name(name))) return 0;
    /* (hosting from the menus, map_loading_begin refuses) */
    if (!map_loading_begin(FALSE, modern_shadows_requested_mode())) return 0;
    memset(&mcc_loading, 0, sizeof(mcc_loading));
    mcc_loading.active = 1;
    mcc_loading.stage = -1;
    mcc_loading.progress = mcc_loading_limits[0];
    mcc_loading_stage(MCC_LOADING_RESOURCES);
    return 1;
}

void mcc_loading_stage(enum mcc_loading_stage stage)
{
    static char const *const names[] = {"checking resources", "converting tags",
        "converting scripts", "converting geometry", "converting audio",
        "converting textures", "validating tags", "preparing scenario"};
    mcc_load_network_work(stage,0,0);
    if (!mcc_loading.active || stage < 0 || stage >= MCC_LOADING_STAGES ||
        (int)stage <= mcc_loading.stage) return;
    mcc_loading.stage = stage;
    mcc_loading.progress = mcc_loading_limits[stage];
    error(_error_silent, "map loading: %s", names[stage]);
    mcc_loading_pulse();
}

void mcc_loading_update(enum mcc_loading_stage stage, unsigned long done, unsigned long total)
{
    real progress;
    mcc_load_network_work(stage,done,total);
    if (!mcc_loading.active || stage < 0 || stage >= MCC_LOADING_STAGES ||
        (int)stage != mcc_loading.stage || !total || done > total) return;
    progress = mcc_loading_limits[stage] + (mcc_loading_limits[stage + 1] -
        mcc_loading_limits[stage]) * ((real)done / (real)total);
    if (progress > mcc_loading.progress) {
        mcc_loading.progress = progress;
        mcc_loading_pulse();
    }
}

void mcc_loading_end(void)
{
    mcc_load_network_end();
    memset(&mcc_loading, 0, sizeof(mcc_loading));
}
