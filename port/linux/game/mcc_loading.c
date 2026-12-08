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
#include "custom_edition_cache.h"
#include "launchpad_mode.h"
#include "spv3_coop.h"
#include "interface/progress_bar.h"
#include "../src/server_mode.h" /* port: halo_server_hosting */
#include <xtl.h>
#include "rasterizer/xbox/rasterizer_xbox.h"
#include <ctype.h>
#include <string.h>

int config_boolean(char const *name);

static struct {
    int active, drawing, stage, is_spv3;
    DWORD last_frame;
    real progress;
} mcc_loading;

static void mcc_loading_force_pulse(void)
{
    mcc_loading.last_frame = GetTickCount() - 50;
    mcc_loading_pulse();
}

static void mcc_loading_sweep_to(real target, int steps, DWORD step_ms)
{
    real start;
    int i;

    if (!mcc_loading.active || target <= mcc_loading.progress)
        return;
    if (steps <= 1) {
        mcc_loading.progress = target;
        mcc_loading_force_pulse();
        return;
    }
    start = mcc_loading.progress;
    for (i = 1; i <= steps; ++i) {
        mcc_loading.progress = start + (target - start) * ((real)i / (real)steps);
        mcc_loading_force_pulse();
        if (i < steps && step_ms > 0)
            Sleep(step_ms);
    }
}

/* Stage weights describe completed work, not an estimate of seconds left. */
static real const mcc_loading_limits[] = {0.001f, 0.12f, 0.16f, 0.22f,
    0.30f, 0.55f, 0.88f, 0.96f, 0.99f};

void mcc_loading_pulse(void)
{
    DWORD now;
    if (mcc_loading.drawing) return;
    mcc_load_network_pulse();
    if (!mcc_loading.active) return;
    now = GetTickCount();
    if ((DWORD)(now - mcc_loading.last_frame) < (DWORD)(mcc_loading.is_spv3 ? 33 : 50)) return;
    mcc_loading.last_frame = now;
    mcc_loading.drawing = 1;
    /* No frame/window setup, widgets, console commands or network dispatch.
     * The MCC work pulse above only writes a bounded transport message.
     * Present pumps platform window events through the existing device API. */
    if (progress_bar_present_standalone(mcc_loading.progress))
        mcc_loading.last_frame = GetTickCount();
    mcc_loading.drawing = 0;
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
    int show_visual;

    if (mcc_loading.active) return 0;
    is_mcc = mcc_level_name(name) ? 1 : 0;
    is_spv3 = (!is_mcc && (spv3_coop_is_spv3_map(name) ||
        (launchpad_active_title() == _launchpad_title_spv3 &&
            custom_edition_spv3_map_present(name)))) ? 1 : 0;
    if (is_mcc)
        mcc_load_network_begin(name);
    show_visual = !loading_is_ui_map(name) && (is_mcc || is_spv3 || custom_edition_level_name(name));
    if (!show_visual || !global_d3d_device ||
        config_boolean("debug.null_renderer") || progress_bar_is_active()) return 0;
    /* Hosting from the menus, the host's screen stays up: a Xbox or CE map's
     * loading screen is drawn in the frame under it (render.c, interface.c),
     * but this one presents on its own, with nothing over it. */
    if (halo_server_hosting()) return 0;
    memset(&mcc_loading, 0, sizeof(mcc_loading));
    mcc_loading.active = 1;
    mcc_loading.is_spv3 = is_spv3;
    mcc_loading.stage = -1;
    mcc_loading.progress = mcc_loading_limits[0];
    mcc_loading.last_frame = GetTickCount() - 50;
    progress_bar_eachframe();
    progress_bar_begin(FALSE);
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
    error(_error_silent, "map loading: %s", names[stage]);
    if (mcc_loading.is_spv3) {
        if (mcc_loading_limits[stage] > mcc_loading.progress) {
            mcc_loading_sweep_to(mcc_loading_limits[stage], 4, 16);
        } else {
            mcc_loading.progress = mcc_loading_limits[stage];
            mcc_loading_force_pulse();
        }
    } else {
        mcc_loading.progress = mcc_loading_limits[stage];
        mcc_loading_pulse();
    }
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

void mcc_loading_end(int success)
{
    mcc_load_network_end();
    if (!mcc_loading.active) return;
    if (success) {
        if (mcc_loading.is_spv3) {
            if (mcc_loading.progress < 0.85f)
                mcc_loading_sweep_to(0.88f, 4, 16);
            mcc_loading_sweep_to(1.f, 6, 16);
        } else {
            mcc_loading.progress = 1.f;
            mcc_loading_force_pulse();
        }
    }
    progress_bar_end();
    progress_bar_eachframe();
    memset(&mcc_loading, 0, sizeof(mcc_loading));
}
