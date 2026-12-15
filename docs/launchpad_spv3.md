# Launchpad, SPV3, OpenSauce (yelo) maps and Lua

This code comes from [SutlabSol/OpenCE-Launcher](https://github.com/SutlabSol/OpenCE-Launcher),
merged on the `OCE-Launcher` branch. The launcher's code is kept as close to
its own as possible, so that fixes can be sent back. Most of what changed in
the merge is in the files both sides edited. In this build, the launcher's
"OpenCE" text shown to players reads "Content Evolved". Internal names such as
the `opence.*` Lua API and the `"opence"` startup screen value stay as the
launcher has them.

## What it adds

1. **Launchpad and Content Setup.** On desktop with no `maps/` folder, a
   pre-engine SDL3 Launchpad opens. It has three cards: **Original Xbox**,
   **Content Evolved** and **Halo SPV3**. From it you can pick a disc image
   or install SPV3.4 from its release zip (`SPV3.4 .ZIP`, or `SPV3.4 FOLDER`
   for the folder it unpacks to, which `LINK SPV3.4` links without copying).
   Only SPV3.4 is taken: an older SPV3 is refused, and one already installed
   in `spv3_maps` is not looked for. `GET SPV3` opens a list of the releases
   to download, laid out like the MAPS & MODS hub (its `spv3_list` is one of
   `menu_functions.c`'s hub screens). It stays hidden until SPV3.4 has a page
   to open: put the address in `lp_spv3_downloads` (`menu_functions.c`). The
   Switch and the PS5 have no browser and never show it. On Android the two pickers are the system's
   (`HaloActivity.pickSpv3`). A folder needs all files access, as the custom
   maps folder does. A `.zip` is read where it is, with no copy and no storage
   access: the game opens it by a path under `/halo-picked/`, and
   `host_syscall.c` answers each open and stat (including the imported `posix_stat`, `host_memory_files.c`) with a descriptor of its own from the
   activity (`openPickedDocument`). A `.zip` on a cloud drive, which can't be
   seeked in, is refused: download it to the phone first. On Android, the Switch and the PS5, `COMPRESS` packs the Xbox maps and
   SPV3 with zstd (see [packed_maps.md](packed_maps.md)). The quit screen offers **Return to Launchpad**.
2. **OpenSauce (`.yelo`) maps.** These load from `custom_maps/`,
   `yelo_maps/` (`paths.yelo_maps`) and `spv34_maps/` (`paths.spv34`).
   Supporting changes:
   - a 64 MB tag cache;
   - 64-bit resource extent tokens;
   - 4-grenade maps;
   - OpenSauce script functions, BSP sets and transforms;
   - VISR, thermal and sprint post-processing.

   The map lists get **YELO SINGLEPLAYER** and **YELO MULTIPLAYER** kinds.
3. **Lua 5.4.** Runs legacy Chimera/SPV3 scripts and the `opence.*` API in a
   sandbox. See [lua_scripting.md](lua_scripting.md).
4. **SPV3 campaign co-op and Firefight.** Distributed messages 108 and 109.
   Our messages start at 160, so the two sets don't collide.
5. **SPV3 settings and GLSL post-processing.** Bloom, MXAO, DOF, motion blur,
   lens effects, visor, sharpening, film grain and colourblind modes.

The `config.toml` settings are `display.startup_screen`, `paths.yelo_maps`,
`paths.spv34`, `spv3.*`, `game.lua_scripts` and `paths.lua_scripts`. See
`port_config.c` for each one's description.

## What this build changes

- **No tag injection on SPV3 and yelo maps.** These maps are played as they
  are:
  - The randomizer and Tag Injector skip a map that loaded as SPV3.
  - The YELO map kinds can't be picked in Forge or Firefight
    (`map_kind_allowed`).
  - Hosting an SPV3 map offers none of this fork's settings: Server Setup
    hides FORK SETTINGS, and the TAG PROFILE screen is skipped. Skulls and
    Tag Injector profiles don't count as hosted for an SPV3 game
    (`skulls_hosted`, `skulls_advertisement`, `tag_multiplayer.c`'s
    `host_takes`), so it is never listed as modded and every build sees it.
- **SPV3 games are listed apart.** Both the server browser and the LAN
  list show SPV3 games only to a player in SPV3 mode (the Launchpad's SPV3
  card), and hide other games from them (`lobby_browser_valid_games`,
  `browser_games_read`). Joining one needs SPV3 installed.
- **No scoring or ranking on SPV3 and yelo maps.** They give no campaign
  score, medals, XP, rank or records, and nothing is sent to the
  leaderboards (`campaign_score_level`, `campaign_score_multiplayer`,
  `firefight_stats_session_withheld`).
- Our map lists, Server Setup, custom campaigns and map sharing take the
  launcher's yelo kinds and SPV3 refusals alongside our own.

### How the maps' kinds are kept apart

`port/linux/game/cache_subengine.c` says which kind of map is loaded (Xbox,
MCC, Custom Edition, OpenSauce or SPV3) and runs that kind's hooks alone:
`source/game/game.c` calls it, and not Lua, OpenSauce or SPV3 itself.
`port/linux/game/opensauce_cache.c` tells the last three apart. Three questions
sound alike:

- `custom_edition_cache_spv3_loaded()`: SPV3's own map, from `spv34_maps`;
- `opensauce_cache_loaded()`: SPV3's, a `.yelo`, or a Custom Edition map with
  OpenSauce's header or tags;
- `custom_edition_cache_opensauce_map_loaded()` (this fork's): a map made for
  OpenSauce or SPV3, which plays as it is: no Tag Injector, port skulls,
  scoring or XP. A Custom Edition map that only carries OpenSauce's header
  keeps them all.

## Platform notes

| Platform | Builds | Notes |
| --- | --- | --- |
| Windows | yes | Everything, GL. |
| Linux | yes | Everything, GL. 32-bit `off_t` builds may not read resource maps over 2 GB. |
| Web | yes | SPV3.4's spv3a10 benchmarks at 59.7 fps over 20 s (Chrome on an M-series Mac) from packed maps. No pre-engine Launchpad: it is a desktop SDL renderer screen. |
| Android | yes | SPV3 post-processing on GL ES and Vulkan (below). No pre-engine Launchpad. Lua uses its own `setjmp` (`lua_port_jmp.c`) because the guest libc has none. |
| macOS | yes | Vulkan (MoltenVK), with SPV3's post-processing (below). SPV3.4's spv3a10 benchmarks at 57 fps over 30 s, spv3d30_evolved at 54 and spv3_lobby_flood at 60 (`debug.benchmark` `spv34\spv3a10:30`), with no texture cache evictions. The pre-engine Launchpad is off: the guest has no SDL renderer. The SPV3 FOLDER picker does nothing: the guest has no folder dialog. Lua's `setjmp` leaves x21/x22 alone (base-register mode). |
| Switch | yes | deko3d, with SPV3's post-processing (below). Untested on device. |
| PS5 | not built here | Shares the Android guest. Untested. |

Post-processing on Vulkan (`port/android/host/host_vk_spv3.c`, drawn by
`VK_COMMAND_SPV3_POST`) uses the OpenGL renderers' shaders
(`port/linux/include/spv3_post_glsl.h`). It has:

- the visor's 13 layers, the low shield alert, the armor ability icons and the
  boot-up overlay;
- VISR, thermal, reflex and sprint;
- bloom, lens flare and lens dirt, made of the view's bright parts in three
  passes at half its size;
- ambient occlusion (MXAO), reflections (SSR) and light shafts, also at half
  the view's size;
- adaptive HDR, from the view's brightness, followed from frame to frame for
  each split-screen window;
- depth of field, motion blur, sharpening, film grain, rain, vignette, gamma,
  debanding and the colourblind modes.

That is all of the OpenGL renderers' effects. With MSAA on, the depth buffer
can't be read: VISR then finds its outlines from colour alone, and ambient
occlusion, reflections, depth of field and motion blur are off.

The Switch's deko3d renderer has the same effects, from the same shaders
(`port/switch/guest/spv3_post_dk.c`, drawn by `DK_COMMAND_SPV3_POST` in
`port/switch/host/host_dk_spv3.inl`; it has no MSAA). It differs in two ways:

- Its 11 shaders are compiled on the console, in the background, the first
  time an SPV3 level is played. Each effect appears when its shader is ready,
  and the shaders are kept on the card from then on.
- Its images take about 21 MB at 1080p and 9 MB at 720p, in one block that
  every size of the screen shares.

What the passes cost the Switch's GPU has not been measured. If they are too
much, `spv3.ssr`, `spv3.volumetric` and `spv3.mxao` are the first to turn
off, and `spv3.post_processing = false` turns off all of it. What both
renderers are asked for is filled in by `port/linux/include/spv3_post_fill.h`.

Notes for every platform:

- SPV3's textures never go through the Xbox texture arena. Its levels draw
  more in one frame than the arena's 256 MB holds, and whatever didn't fit
  was drawn as the default bitmap: a green pause menu, red and green stripes
  on models, and a frame rate that dropped as the arena thrashed. OpenGL
  uses the launcher's direct-upload cache (`xbox_textures.c`, which takes
  Halo PC's layout). Vulkan and deko3d register each bitmap in their own
  cache (`spv3_render_disabled.c`; `xgpu_spv3_texture_supported()` returns
  2). The texture cache hands over the pixels in the Xbox's layout, and the
  renderer makes the image at its first draw, as it does for MCC's textures,
  then frees the pixels. Budgets: 1 GB on macOS, 512 MB on Switch (1536
  images), 384 MB on Android Vulkan, counted in compressed bytes. The least
  recently drawn textures are evicted first; nothing drawn this frame is
  evicted.

- The 64 MB tag cache needs its address free. Where it isn't, the game falls
  back to the stock size, and OpenSauce maps then refuse to load.
- The launcher's new code reads some tag blocks by their raw address instead
  of through `TAG_BLOCK_ADDRESS`. That only matters where the tag window is
  moved: Android with `debug.mcc_elsewhere` or `debug.custom_edition_moved`,
  and the Switch or PS5 with a non-default window.

## SPV3 extraction

SPV3.4's release zip is the mod's folder as it is played on a PC.
`spv3_extractor.c` (and the web launcher's `spv3-worker.js`, by the same
rules) writes only the files the game reads to `spv34_maps/`:

- `maps/*.yelo` and `maps/bitmaps.map`, `sounds.map` and `loc.map`, at the
  folder's top (not `maps/data_files/`);
- `doom.bin` and `photo.bin` (the DOOM and photo modes);
- from `controls/`: the HUD's font, its counters (`spv3_hires/`),
  `spv3_sharp_text.ini` and `spv3.4_extras.ini`;
- the Lua scripts, in `lua/`, and the `.bik` videos, in `bink/` (the web
  launcher leaves the videos out).

A zip counts as SPV3.4 when it has `ui.yelo`, the three resource maps and a
map only 3.4 has (`is_spv34_exclusive_map_name`). From the 12-07-26 release
(7.0 GB) that is 15.2 GB, 30 maps among them, and 0.3 GB of videos. Each file's
CRC-32 is checked. Afterwards the extractor writes `paths.spv34` to
`config.toml` and leaves `spv34_installed.txt` in the folder.

### On the web, and for the Switch and PS5

A browser gives a site too little room for 15 GB (Firefox 10 GB at first,
Chrome a share of the free disk), and a Switch's FAT32 card cannot hold the
release zip. So the web launcher (Game data > SPV3) never writes the maps
unpacked. Its workers inflate each one from the zip and pack it again with
zstd, in the format of [packed_maps.md](packed_maps.md) at level 3. The
12-13-26 release (5.7 GB) comes to 5.4 GB, and its largest file is 0.7 GB.

The player chooses the zip once:

- **Add the SPV3 zip** puts the packed files in the browser's storage. The web
  game reads them there (`port/web/src/web_packed_maps.c`).
- **Copy SPV3 to an SD card or folder** then writes the same files to the folder
  the player picks, without the zip. It finds `switch/halo` on a card, or takes
  the game's own folder. This needs `showDirectoryPicker` (Chrome, Edge).
- **Only for a console** does the second step straight from the zip, with
  nothing kept in the browser.
- Firefox and Safari cannot write to a folder. There the second button makes
  zips under 4 GB each from the stored files, which take no more room, and the
  player unzips them all into the game's folder.

`spv34_files.json` in the folder names each finished file with its size and
CRC, so a copy that stopped goes on where it was, and a newer release replaces
only the files that differ.

Android, the Switch, the PS5 and the web game read these files. The desktop
builds do not (they read no packed maps): `zstd -d` unpacks one.

