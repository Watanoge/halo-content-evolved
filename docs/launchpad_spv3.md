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
   or install SPV3 from its installer (`SPV3 .ZIP` or `SPV3 FOLDER`, then
   `EXTRACT`). `SPV3 FOLDER` also takes a folder of SPV3's maps already
   extracted, which `LINK SPV3` links without copying. `GET SPV3` opens a list
   of the releases to download, laid out like the MAPS & MODS hub (its
   `spv3_list` is one of `menu_functions.c`'s hub screens). SPV3 3.3 is the
   only row so far, and SPV3 3.4 shows greyed as coming soon. Choosing
   SPV3 3.3 opens its ModDB page in the browser, on every platform but the Switch and the PS5, where `GET SPV3` is
   hidden. On Android the two pickers are the system's
   (`HaloActivity.pickSpv3`). A folder needs all files access, as the custom
   maps folder does. A `.zip` is read where it is, with no copy and no storage
   access: the game opens it by a path under `/halo-picked/`, and
   `host_syscall.c` answers each open and stat (including the imported `posix_stat`, `host_memory_files.c`) with a descriptor of its own from the
   activity (`openPickedDocument`). A `.zip` on a cloud drive, which can't be
   seeked in, is refused: download it to the phone first. On Android, the Switch and the PS5, `COMPRESS` packs the Xbox maps and
   SPV3 with zstd (see [packed_maps.md](packed_maps.md)). The quit screen offers **Return to Launchpad**.
2. **OpenSauce (`.yelo`) maps.** These load from `custom_maps/`,
   `yelo_maps/` (`paths.yelo_maps`) and `spv3_maps/` (`paths.spv3`).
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
`paths.spv3`, `spv3.*`, `game.lua_scripts` and `paths.lua_scripts`. See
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

## Platform notes

| Platform | Builds | Notes |
| --- | --- | --- |
| Windows | yes | Everything, GL. |
| Linux | yes | Everything, GL. 32-bit `off_t` builds may not read resource maps over 2 GB. |
| Web | yes | The tag cache is the stock 23 MB, so OpenSauce maps that need 64 MB refuse to load. No pre-engine Launchpad: it is a desktop SDL renderer screen. |
| Android | yes | SPV3 post-processing works on GL ES only (the Vulkan image's stub: `port/android/guest/spv3_render_disabled.c`). No pre-engine Launchpad. Lua uses its own `setjmp` (`lua_port_jmp.c`) because the guest libc has none. |
| macOS | yes | Vulkan (MoltenVK), so no SPV3 post-processing. spv3a10 benchmarks at 59 fps over 120 s (`debug.benchmark` `spv3_maps\spv3a10:120`), with no texture cache failures. The pre-engine Launchpad is off: the guest has no SDL renderer. The SPV3 FOLDER picker does nothing: the guest has no folder dialog. Lua's `setjmp` leaves x21/x22 alone (base-register mode). |
| Switch | yes | deko3d, so no SPV3 post-processing. Untested on device. |
| PS5 | not built here | Shares the Android guest. Untested. |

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

`spv3_extractor.c` reads the SPV3 3.0 installer's `data/manifest.bin` and
writes only the runtime files to `spv3_maps/`. Tested here on the
`spv3.3.0` installer folder:

- 220 packages in the manifest; 144 skipped as not needed at runtime.
- 76 files written: 23 maps, 3 resource maps, 3 Bink movies, 47 Lua scripts.
- 12.3 GB in all. Every file's CRC-32 matched, and the run took 49 seconds here.
- Afterwards the extractor writes `paths.spv3` to `config.toml` and leaves
  `spv3_installed.txt` in the folder.
