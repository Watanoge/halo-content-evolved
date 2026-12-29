# Handoff: Halo Content Evolved

For the coding agent that takes over this work. State checked on 2026-12-29,
about 14:00 (America/Mexico_City), on the user's Mac. Anything marked
*unverified* was not run or seen by the previous agent.

No credentials are in this file. Some paths and service names in it are
private: keep it out of commits and out of anything public.

## 0. Read this first

1. **Two repositories are being developed.** `halo-ce-universal` is the
   released game, on OpenCE's engine. `content-chupavolved` is its successor:
   the same features moved onto Chupathingy's engine. Most recent work was in
   the second.
2. **The commit rules differ.** Never commit in `halo-ce-universal`: the user
   does it. Local commits are allowed in `content-chupavolved`. Push, publish
   or deploy nothing in either.
3. **`halo-ce-universal` has temporary test code in its working tree.** It
   bypasses the Steam ownership check. Remove it before anything is committed
   or released ([section 9.1](#91-remove-the-test-code-in-halo-ce-universal)).
4. **Two folders here are live production:**
   - `halo-ce-universal/build/web/site` is served as opence.watanoge.com.
     Running `ninja web` there, or its `tools/release.py`, changes the public
     site.
   - `api-opence` runs as oceapi.watanoge.com from its working tree. Restarting
     that process deploys whatever is in the folder, committed or not.
5. **`content-evolved` has never been pushed.** The whole port exists only on
   this external drive. Raise this with the user; don't push on your own.
6. **`halo-ce-universal/AGENTS.md` is mostly upstream OpenCE's text.** It says
   tag injection is "an absolute no-go" and that OpenSauce features must not
   be added. Those are OpenCE's rules for pull requests to OpenCE. This user's
   product is built on tag injection and has SPV3/OpenSauce support, at their
   explicit request. Its coding, netcode and SDK rules are still good guidance.

## 1. Repositories and how they relate

All are under `/Volumes/Watanodrive/Personal/`.

| Path | What it is | Branch | Licence |
| --- | --- | --- | --- |
| `halo-ce-universal` | "O": Halo Content Evolved as released, a fork of OpenCE | `main` | AGPL-3.0-or-later (CC0 before 2026-10-19) |
| `Original Branches/content-chupavolved` | "F": the port onto ChupathingyCE | `content-evolved` | GPL-3.0-or-later |
| `Watanoge/Backend/api-opence` | Community server: accounts, chat, friends, leaderboards, daily challenge, tag profiles, reports | `main` | |
| `Original Branches/OpenCE-Launcher` | SutlabSol's launcher, source of the SPV3 work. Reference | `main` | |
| `Original Branches/OpenCE-Launcher-PRs` | Worktrees for pull requests to that launcher | | |
| `Original Branches/Content-Extended-Additions` | SutlabSol's original Forge, Firefight and ranks. Reference | `main` | |
| `Original Branches/OpenCE` | OpenCE checkout for the vanilla Floodfection branch (1 uncommitted change) | `opence_floodfection` | |
| `Original Branches/delta-spec` | Chupathingy's Delta protocol. Reference | `main` | |

```
OpenCE (upstream) ──merge──> halo-ce-universal (main) ──ported system by system──> content-chupavolved
SutlabSol's launcher ──────> its OCE-Launcher branch ─┘                             (content-evolved)
ChupathingyCE (upstream) ──merge────────────────────────────────────────────────────────┘
                     both games ──HTTPS──> api-opence (oceapi.watanoge.com)
```

F is not a git merge of O. The two share only an old merge base
(`34e2d4fdd`, 2026-10-08), and their licences differ, so each system is
carried over by hand ([section 5](#5-decisions-and-why)).

### Remotes

- **O:** the user's own remote is called `main`, so its branch is `main/main`.
  `upstream` is OpenCE. Others: `slipstream`, `thelinkin3000`, `chupathingy`,
  and local paths `launcher` and `motalev`.
- **F:** `origin` is the user's fork, `upstream` is ChupathingyCE.

## 2. Goals

The user's goal for F, in short: every Content Evolved system working inside
the Chupathingy engine, with the same menus and flow. That means tag
injection, Firefight, Forge, the randomizer, global chat, ranks, XP, medals,
friends and SPV3.4.

What they added along the way:

- Forge uses *our* systems (events, routes, campaign sections, indicators) and
  saves `.map` files, not Chupathingy's layouts. Players' old maps and tag
  profiles must open with nothing lost.
- Firefight objectives work as they do in O.
- Releases cover at least the platforms they did before: Android, Linux,
  Windows, web, macOS and Switch.
- The web site keeps its current design, with the new build as the game.
- Keep Halo 2 and Halo 3 tag mixing possible in the design. It is not needed
  yet.
- Game features may later go upstream to ChupathingyCE. The social stack stays
  in this fork.

The user is playing the Mac build of F themselves. **Their bug reports come
before the feature list.**

## 3. State of the port (F)

`docs/evolved-port.md` in F is the checklist of record. `[x]` means seen
working in the game, `[~]` written but not proven, `[ ]` not begun.
`python3 tools/evolved_progress.py` summarises it.

### Working (seen in the game on the Mac)

- Tag capture, packs, injection and tag profiles, including importing O's old
  profiles; the Tag Editor.
- The main menu with friends, docked chat, FORGE and the DISCORD box.
- Forge: `.map` saves, campaign sections, events, AI, indicators; maps saved
  by O open.
- Firefight: waves, HUD, lives, objectives, postgame, profile enemies and
  weapons, the capsule drop pod, refilling weapon racks, Outbreak's fog.
- Randomizer with extra enemies and saved setups; campaign score.
- Chat, ranks and XP, leaderboards, daily challenge.
- With others: Firefight, Forge placement, campaign with randomizer and
  skulls, sharing tag profiles and saved maps with joiners.
- SPV3.4 alone on macOS and in the browser; the web build and site.

### Written, not proven

- Firefight's setup menus, Fiesta and Floodfight; medals; skulls.
- Forge: Firefight spawns, volumes, teleporters, doors, fine tune, undo, map
  settings; moving, deleting and saving with others through the menus.
- ADD SPV3 with a real 3.4 zip; friends, presence, player card.
- The Windows, Linux and Android builds: they built on 2026-12-27 but were
  never run by the previous agent.
- **SPV3 with others** ([section 9.3](#93-finish-spv3-with-others)).

### Not begun

- SPV3 on the Switch, and the Switch build of F altogether.
- Content Setup in the game, as redesigned on O's `OCE-Launcher` branch.
- Publishing and downloading tag profiles.

### Sources in O still to bring

With line counts: `tag_multiplayer` 2130, `tag_campaign` 799, `tag_preview`
2022, `tag_names` 1064, `tag_publish` 1506, `tag_rebuild` 3050,
`profile_pictures` 2137, `tag_files_upload` 856, `debug_report` 500,
`crash_notice` 148, `infection` 2148, `floodfection_forms` 547, `gun_game` 388,
`network_third_person` 117 and `third_person.c`. Until then F has stand-ins in
`evolved_standins.c`, and `evolved_engine.c` answers FALSE for
`tag_multiplayer_hosted` and `randomizer_show_prefix`.

Engine hooks not carried over:

- the built-in gunner change in `source/ai/ai.c`;
- the solo pause change in `ui_widget.c`;
- restart and save & quit in `ui_widget_event_handler_functions.c`;
- `ui_widget_port_gametypes` leaving out engine 9 variants;
- names and icons in `ui_widget_game_data_input_functions.c`.

Smaller leftovers:

- Forge: the pause menu's SAVE MAP row, the controls page, the mouse pointer
  in its menus, importing baked tags, subfolders of `custom_maps`.
- Modes and tools: firing range, Quickplay, map manager, third person.
- Imported profiles in the randomizer.
- "Send my logs" still goes to Chupathingy's site.
- `HALO_EVOLVED_BUILD` is not tied to `HALO_BUILD_NUMBER`.
- `docs/evolved.md` has no Building section, though `tools/release.py` points
  to one.

## 4. State of the released game (O)

`main` is at `a3e6f8e79`, network version 46, mod network version 114. It is
132 commits ahead of its remote. Release files for build 160 are packed in
`release/` (2026-12-29, 13:22 to 13:26). Whether they were uploaded is
*unverified*.

Finished on 2026-12-29 and committed by the user:

- Steam "error 20": Steam refuses sign-ins over raw TCP since about
  2026-12-15. The client now uses WebSocket over TLS (`steam_cm.c`,
  `posix_tls.c`, `tls_roots.h`). Checked anonymously against live Steam. A
  real account signing in and downloading is *unverified*.
- The game always starts on our menus (`display.menus` reads as `pc`).
- OpenCE merged up to `4eab4cdd4`, with fixes for 10 player reports. None of
  those fixes was tried in a running game.

In progress, uncommitted: the Workshop browser redesign
([section 9.2](#92-finish-the-workshop-browser-in-halo-ce-universal)).

Known open reports:

- Co-op clients can't pick up tag profile weapons. It needs a log from a
  player who joined, not from the host.
- Several Android reports from builds 154 to 157 (HUD, black sniper scope).

O's `OCE-Launcher` branch (pushed, `f269260fb`) has the SPV3/launcher work: 41
commits that `main` doesn't have. It is the source for F's SPV3 features.

## 5. Decisions, and why

| Decision | Why |
| --- | --- |
| Port system by system, not by git merge | Different engines and licences; old merge base |
| Our code sits in its own module, `port/common/modes/evolved/`, with hooks in `source/` under `HALO_EVOLVED` | Upstream merges stay easy; `-DHALO_NO_EVOLVED` gives back the original code |
| Bring O's real sources with a compatibility header (`compat.h`) where the licence allows, rewrite the rest | Keeps behaviour identical; keeps AGPL code of others out of a GPL project |
| Tags are captured *after* the engine's own loader has converted the map | One object layout for Xbox, Custom Edition, MCC and SPV3 sources; also the route for Halo 2 and 3 |
| Tags are named by group + path + source map, never by index or address | Two maps can have the same path; indices differ between machines |
| The level's own tags never move; injected tags go after them | Saved games and network indices stay valid |
| Packs are addressed by content hash | Shared data is stored once, and joiners fetch only what they lack |
| Firefight, Forge, randomizer, skulls and injected games are for our builds only | The shared Chupathingy protocol must not change |
| Those games advertise `0xCE00 \| version`, and builds check `EVOLVED_NET_VERSION` (1) in the Delta HELLO | Other builds hide them or are refused with a message, not a crash |
| Plain games stay the engine's own | Cross-play with every build keeps working |
| The host sends joiners the settings, then tags, then the map's missing parts | Nothing starts until every machine is ready |
| F's updater reads `Watanoge/halo-content-evolved`, tag `build-<n>`, old file names, signed `updates.json` | Existing players' copies can update into the new engine |
| `props.pack` is git-ignored | It holds tags from a third-party Custom Edition map; the user hasn't decided |

Game kinds in F's network settings: firefight `0x01`, forge `0x02`, randomizer
`0x04`, skulls `0x08`, tags `0x10`, map `0x20`, SPV3 `0x40`. Our distributed
messages start at 200 (`evolved_net.h`).

In O the scheme is different: modded games advertise `0xFF00 | 114`, plain
games keep upstream's version, and upstream wins when both sides use the same
bit or number.

## 6. Important files

### F: `port/common/modes/evolved/`

Headers are in `port/linux/game/evolved/`. `docs/evolved.md` explains the
design and is worth reading in full.

| Files | Responsibility |
| --- | --- |
| `game/evolved_donor.c`, `evolved_capture.c`, `evolved_object.c`, `host/evolved_pack.c`, `game/evolved_inject.c` | Open a map, capture its tags, store them, bring them into a level |
| `host/evolved_profiles.c`, `game/evolved_profile.c`, `host/evolved_kinds.c`, `game/evolved_catalog.c` | Tag profiles (format 3), what a tag counts as, the list of maps |
| `game/evolved_import.c`, `host/evolved_old_profiles.c` | O's old profiles (formats 1 and 2), read only |
| `game/evolved_injector.c`, `evolved_pages.c`, `evolved_canvas.c`, `evolved_main.c` | Tag Injector pages, menu page framework, main menu |
| `game/tag_editor.c`, `evolved_weapons.c`, `evolved_weapon_hud.c` | Tag Editor and edited weapons |
| `game/evolved_randomizer.c`, `evolved_randomizer_menu.c`, `host/evolved_setups.c` | Randomizer |
| `game/firefight*.c`, `evolved_firefight_rules.c`, `evolved_firefight_menu.c` | Firefight. `firefight_spawner.c` has waves, pods and ordnance |
| `game/evolved_props.c`, `weapon_racks.c` | Capsule pod and refilling racks, from `props.pack` |
| `game/forge_*.c`, `evolved_forge*.c`, `evolved_palette.c` | Forge. `forge_3d_mode.c` is the editor, `forge_cache_builder.c` writes maps, `forge_hooks.c` ties it to loading |
| `game/skulls*.c`, `campaign_score*.c`, `campaign_medals.c`, `service_rank.c` | Skulls, score, medals, ranks |
| `game/community.c`, `social*.c`, `host/community_net.c` | The client of api-opence |
| `game/evolved_net*.c`, `host/evolved_share.c`, `evolved_map_share.c` | Games with others, tag table translation, sharing |
| `game/evolved_spv3_coop.c` | SPV3 with others |
| `game/evolved_debug.c` | The test script commands |
| `game/evolved_standins.c` | Stand-ins for what isn't ported |

Also in F:

- `tools/modules.txt`: every source file must be listed. Then run configure
  and `python3 tools/modules.py check`.
- `tools/compile_flags/*.txt`: flag lists. The rig's `flags.py --write`
  updates them for our units.
- `port/linux/src/port_config.c`: every setting, with its default and comment.
- `port/linux/src/updater.c`, `update_evolved_key.h`, `tools/release.py`:
  releases.

### O

| Files | Responsibility |
| --- | --- |
| `port/linux/game/` | Game-side features and menus. `menu_functions.c` (over 31,000 lines) has most menu logic |
| `port/forge/src/` | Forge |
| `port/linux/src/steam_*.c` | Our own Steam client, kept instead of upstream's |
| `tools/port_settings.py`, `tools/ce_menus.py` | Generate the menu XML. Don't edit the XML by hand |
| `port/linux/game/menu_tags.c` | List that every new menu `run=` name must join |
| `port/linux/NETCODE.md`, `docs/` | Netcode, Workshop, tag injector, Custom Edition notes |

### api-opence

`app.js`, `routes/`, `database/`, `public/admin.*` (management page),
`scripts/reports.js` (player reports). The README lists the endpoints.

### The previous agent's notes

`/Users/watanoge/.claude/projects/-Volumes-Watanodrive-Personal-halo-ce-universal/memory/`
has about 160 short Markdown notes. `MEMORY.md` is the index: read it, then
open the note on whatever you are about to touch. The most useful are
`chupavolved-transfer`, `upstream-merges-identity`, `keep-network-version`,
`oce-launcher-port`, `tag-profile-identity`, `mcc-share-workshop-only` and
`reading-player-reports`. They were true when written, so check them against
the code. Notes that say "backend not deployed" are probably out of date
([section 8](#8-running-services)).

## 7. Build, test and release

### Environment

- Apple M2, 8 cores, **8 GB of memory**, macOS 26.7.3. Memory is the limit: no
  more than `-j6`, and no several game copies at once unless a test needs it.
- Homebrew in `/opt/homebrew` (often missing from PATH): LLVM 23.1.4, lld,
  ninja 1.13.2, cmake 4.4.3, Python 3.15 with pytest 9.2.0 and Pillow 13.0.0.
- Android NDK `~/Library/Android/sdk/ndk/30.0.16248370`. JDK
  `/Applications/Android Studio.app/Contents/jbr/Contents/Home`.
- Emscripten in `~/emsdk`, devkitPro in `/opt/devkitpro`, Windows headers in
  `~/xwin` (32-bit) and F's `build/xwin-x64` (64-bit).
- Node through nvm. PM2 is only in Node 19.9.0's `bin`.
- The shell is zsh: quote globs, and unmatched ones abort the command. There
  is no `timeout`, and `gh` isn't installed.
- `lldb` hangs here and AddressSanitizer doesn't start.
  `-fsanitize=undefined` works.

### Building F

```sh
F="/Volumes/Watanodrive/Personal/Original Branches/content-chupavolved"
export S="$F/build/test-scratch/rig/s"      # the test rig; always quote it
export PATH=$PATH:/opt/homebrew/bin
cd "$F"
zsh "$S/conf.sh"                            # configure: --halo2 --pgo=off --lto=off, cross builds
ninja -j6 -k 0 macos > "$S/build.log" 2>&1  # the user's app and the test binary
ninja windows64 linux64 android64
JAVA_HOME="/Applications/Android Studio.app/Contents/jbr/Contents/Home" \
  ANDROID_HOME=~/Library/Android/sdk ninja android64_apk
zsh "$S/web/wb.sh"                          # the web build (its own build.ninja)
```

`ninja macos` replaces the app the user plays
(`build/macos/Halo Content Evolved.app`). Make sure it isn't open first.
`tools/compile_flags.py check` reconfigures the tree as portable, so configure
again after it.

| F's output | Built | Has the 2026-12-27 crash fixes and SPV3 co-op |
| --- | --- | --- |
| macOS app and `build/macos/chupathingy` | 12-27 12:35 | Yes, same sources as the last commit |
| `windows64`, `linux64` | 12-27 about 09:16 | No |
| Android, server, web | Earlier | No, build again |

### Testing F

```sh
python3 -m pytest -q <files> --basetemp=build/test-scratch/pytmp
python3 tools/modules.py check
```

The last commits ran only 27 related tests, all passing. The whole suite has
not been run since.

Hidden game runs use the rig, which is ignored by git:

```sh
pgrep -fl "MacOS/halo"      # must print nothing: the user may be playing
DATA=data SAVE=save zsh "$S/run.sh" <name> <seconds> - \
  'HALO_EVOLVED_SCRIPT=d:\scripts\<script>.txt' HALO_MENUS=evolved HALO_SOCIAL=false
python3 "$S/sheet.py" <name> 960     # its pictures on one sheet
```

- Logs are in `$S/logs/<name>.log` and `$S/logs/of_<name>/debug.txt`, pictures
  in `$S/shots/<name>/`, scripts in `$S/data/scripts/`. The script commands are
  listed at the top of `evolved_debug.c`.
- `guard.py` stops a run before the Mac runs out of memory (exit 99).
- `net.sh` and `spnet.sh` run a host and a joiner. Each needs its own save
  folder.
- `run.sh` points the game at `127.0.0.1:8791`, never the real server. Keep it
  so.
- The one-shot edit scripts there (`spvapart*.py`, `e_*.py`, `partial.py`,
  `old/`) were already applied. Never run them again.

### Building and testing O

`build.ninja` is configured for release build 160. To configure for
development:

```sh
source ~/emsdk/emsdk_env.sh
python3 configure.py --portable --windows-cross \
  --windows-vctools-dir ~/xwin/VC/Tools/MSVC/14.44.17.14 \
  --windows-sdk-dir ~/xwin/"Windows Kits"/10
PATH=/opt/homebrew/bin:$PATH ninja macos windows android switch
```

- A bare `configure.py` drops the Windows target.
- **Leave `web` out unless the user wants the public site changed.**
- `tools/harness` tests need a compiler wrapper that drops `-m32`. Many fail on
  this Mac with or without a change, so compare the failures with a clean tree.

### Releases

Both need the user's word, and the user uploads the files.

- **O:** `python3 tools/release.py <n>` configures, builds and packs into
  `release/`. It builds the web too, so **it changes the public site**. The
  GitHub release's tag must be `build-<n>`. A build without its number never
  looks for updates.
- **F:** nothing has been released from it yet.
  1. The user runs `python3 tools/release.py --make-key` once, keeps a safe
     copy of the private key and commits the public header. This has not been
     done.
  2. `python3 tools/release.py <n>` builds everything but the Switch, which has
     no build in F.
  3. `--android-bridge` needs a zip from an earlier release.

  The first release from F moves every existing player to the new engine.

## 8. Running services

PM2 runs these on this Mac. Don't stop or restart any without being asked.

| Service | Serves | From |
| --- | --- | --- |
| `OpenCE-API`, port 1179 | oceapi.watanoge.com (**production**) | `api-opence` working tree |
| `OpenCE-Web`, port 1178 | opence.watanoge.com (**production**) | `halo-ce-universal/build/web/site` |
| `cloudflared` and `tunnel-manager` | The tunnel for both, and for other sites | |
| `mongod`, port 27017 | The server's database, `opence` | Homebrew |

- The API was last started on 2026-12-27 at 10:24, after every uncommitted
  change in its folder, so it is running them. Its uncommitted `/spv3/resolve`
  route does answer.
- Other PM2 processes, and the `mongod` on port 27018, belong to the user's
  unrelated projects.
- Nothing of the previous agent's is running: no game, build or scheduled job.

`api-opence/.env` has production settings. Its names are `MONGODB_URI`,
`MONGODB_DBNAME`, `PORT`, `HALO_DAILY_TIMEZONE` and `HALO_ADMIN_CODE`. Don't
print its values, and don't start a second copy without overriding them.
`npm test` is safe with `MONGODB_URI` unset in the shell: the database tests
start a `mongod` of their own, and two others would use that variable if set.

Player reports: `node scripts/reports.js list` in `api-opence`. Marking a bare
player id marks *all* of that player's pending reports, so mark one as
`<id>@<time>`.

## 9. Git state and exact next steps

| Repository | Not committed | Not pushed |
| --- | --- | --- |
| O `main` | 11 files changed, 2 new: the Workshop browser, plus test code | 132 commits |
| F `content-evolved` | Nothing | The whole branch |
| api-opence `main` | 3 files changed, 3 new (SPV3 link resolver, tag profiles), already live | 1 commit |

- No merge is in progress anywhere. F is 12 commits behind `upstream/main`, and
  a trial merge had no conflicts.
- O has one stash, `chupastash`. It is the user's.
- F has an extra worktree, `build/release-tree`, at `c8945ff12`. It was only for
  trying the release command.

### 9.1 Remove the test code in halo-ce-universal

Another agent session left this at 13:40 on 2026-12-29 while testing the
Workshop browser without a Steam account. With it, the game signs in to Steam
anonymously and treats everyone as owning MCC. It has not been removed, because
this handoff was not to change source code.

1. `port/android/host/host_vk_present.c`: the `TEMP_dump` function and its call
   are the file's only change. Restore the file from HEAD.
2. `port/linux/src/steam_downloads.c`: undo **only** these three edits. The rest
   of its changes are real work.
   - Near line 1130, `int owns = 1 || result == STEAM_RESULT_OK ? 1 :` goes back
     to `int owns = result == STEAM_RESULT_OK ? 1 :`
   - Near line 1171, `result = steam_cm_logon_anonymous(steam.cm);
     (void)machine_id_size;` goes back to `result = steam_cm_logon_token(steam.cm,
     steam.token, DEVICE_NAME, machine_id, machine_id_size);`
   - Near line 2823, delete `strcpy(steam.token, "anon"); steam.browsed = 1;`
3. Check that this finds nothing:
   `grep -rnE 'TEMP_dump|HALO_DUMP|owns = 1 \|\||"anon"' port`
4. Build macOS again: `build/macos/halo` (13:44) has the test code. The zips in
   `release/` are older than it and don't.

### 9.2 Finish the Workshop browser in halo-ce-universal

The user's request: "We need to recreate CE's map browser design for MCC
workshop browser".

- **Done:** `menu_workshop.c` draws MODS > MCC MAPS > STEAM WORKSHOP > BROWSE
  WORKSHOP in the style of Community Maps, sharing drawing code that
  `menu_community_maps.c` now exports. In hidden Mac runs it listed live
  Workshop items. The hub, the installed and update states, and removal worked.
- **Seen in the last pictures:** in MCC FILE STATUS, "A AGAIN TO REMOVE" runs
  under the details panel and is cut off.
- **Left:** the filter, search and details dialogs, the five-row and card
  layouts, far paging, a refused download, the harness tests, and the other
  platforms' builds. Then report to the user and leave it uncommitted.
- Run one copy of the game at a time. Three at once hung in Apple's Metal
  shader compiler.

### 9.3 Finish SPV3 with others

In F: committed as `a2201104c`, included in the Mac app.

1. Repair the rig's links, broken when it moved off the main disk. A dry run
   showed that all 65 resolve after this:

   ```sh
   OLD=/private/tmp/claude-501/s/694473493515/scratchpad
   find "$S/data2" "$S/data3" "$S/data4" "$S/data5" -type l | while IFS= read -r l; do
     t=$(readlink "$l")
     case "$t" in "$OLD"/*) ln -sfn "$S${t#$OLD}" "$l";; esac
   done
   ```

2. Run the campaign, then Firefight, on two copies:

   ```sh
   T=40 zsh "$S/spnet.sh" sc4 110 spv_host spv_join
   T=40 zsh "$S/spnet.sh" sf2 110 spv_hostf spv_join
   ```

   So far, on the first level (a10), host and joiner both got in and played
   about 520 ticks. The Firefight host was stopped by the memory guard as it
   loaded, so SPV3 Firefight with others has never been seen running. Close
   other programs first.
3. Check loadouts, armour abilities, shared lives, respawning, game over, the
   joiner's screen effects, going to the next level, joining late, and that no
   injection, randomizer or ranking applies there.
4. Write its menu page: level or Firefight map, difficulty, type, mode, lives,
   armour and the 15 skulls. The settings exist as `spv3.*` in `port_config.c`.
5. Update `docs/spv3.md` ("Not working yet") and `docs/evolved-port.md`.

The commit message doesn't credit SutlabSol, though the file headers do. The
permission asks for attribution, so mention it to the user before the branch is
published. Don't rewrite history on your own.

### 9.4 After that, in F

1. Build windows64, linux64, android64, the server, the 32-bit builds and the
   web again, and run the whole test suite.
2. Merge the 12 upstream commits.
3. Content Setup, as redesigned on `OCE-Launcher`.
4. Multiplayer and campaign rules for tag profiles, then publishing them.
5. Infection, gun game, firing range, third person, Quickplay.
6. The Switch build, then a first release.

### Waiting for the user's answer

- May `port/assets/firefight/props.pack` be committed to F? It is 3.9 MB of
  capsule and rack tags from the custom map `bigass_open_v1.1`. Without it, a
  build falls back to the Covenant crate. It exists only in this checkout.
- Should `content-evolved` be pushed as a backup?

## 10. Known problems and lessons

### Open in F

- `floodgulch_forge_square@ce` is refused. It needs its author's extended
  `bitmaps.map`.
- Workshop map `3138938117\extinction` "can't be listed" (version 13).
- `paradis_perdu` logs "incompatible bitmap type" about 30 times. No visible
  harm so far.
- SPV3.4's Lua asks for Chimera's `halo_classes`, which is only logged. "Done"
  on SPV3's name keyboard makes a noise.
- MCC weapons' HUDs can be out of place on other games' maps.

### Fixed on 2026-12-27, not yet confirmed by the user

In `410fffa1c`: the crash taking a profile weapon off a drop pod, the crash on
maps whose starting equipment isn't a weapon, the halt on display colours above
1.0, Outbreak's fog, and the capsule pod. Checked in runs of under a minute.
Outbreak was switched on by a test command, not through the menus.

### Lessons

- **Injected tags break assumptions about Xbox data.** Some of the engine's
  checks halt on Custom Edition tags in an Xbox level. Relax them when
  `evolved_injected_count() > 0`, not only by the map's kind.
- **`long` is rewritten to `int`** in 64-bit builds: compiled sources are the
  copies under `build/<target>/lp64/`. Edit the originals.
- **Game code redirects file calls.** In game units `fopen`, `remove` and
  `rename` translate Xbox paths. `#undef` them for real paths.
- **The game's allocator is a debug one.** No `free(NULL)`, and no `calloc`
  followed by `free` in game code.
- **`csstrlen` halts at 8192 characters.** Use `evolved_text_length()` for long
  text.
- **Data iterators' `absolute_index` is the next slot.** Use the datum index.
- **Development builds halt on assertions**; release builds log and go on.
- **C style in `source/` and game units:** C89 with tabs,
  declarations first, `port:` comments on changes, lines up to 140 characters,
  and SPDX headers on new files.
- **Many sources aren't UTF-8.** Read and write them as latin-1, and keep their
  line endings.
- **`git stash` during a merge drops `MERGE_HEAD`.** Don't.
- **When bringing upstream into O, look for deleted features.** A clean
  SlipstreamCE merge can silently remove OpenCE features. See
  `upstream-merges-identity`.
- **Failed approaches:** Steam over raw TCP; fixing halts by map kind alone;
  Chupathingy's layouts as our Forge save format; several game copies at once
  on 8 GB.

## 11. The user's preferences

- **Commits:** they manage their own in O. Leave the work in the tree and say
  what changed. Never add an AI co-author line; they had those removed.
- **Test files stay off the main disk.** Use `build/test-scratch` on the drive.
- **Don't start test games while they play**, and stop only processes you
  started.
- **Say plainly what was and wasn't tested.**
- **Menus** keep Content Evolved's look and flow. In upstream merges, keep our
  main menus and take upstream's specific screens.
- **Web pages** have minimal text.
- **Community links:** Chupathingy's Discord is the main one. OpenCE's is linked
  only where OpenCE is mentioned, and in the DISCORD box.
- **Pronouns:** none stated for the user. Use "they".

## 12. What must not be changed or done

**Set by the user**

- No commits in `halo-ce-universal`. No pushing, publishing, releasing or
  deploying anywhere without being asked.
- Never break existing tag profiles or saved Forge maps. Read old formats and
  never rewrite the originals.
- Don't copy the game's maps to or from a phone. Test phones hold the ISO, and
  the app extracts the maps itself.
- Hosts may send Steam Workshop items, but never MCC's own files. The one
  exception, decided by the user, is a saved Forge map with MCC tags baked in.
- Workshop server lists are edited only by the user, on the admin page.
- No accounts, messages or scores made on the production server by tests.
- Leave the Android package name, update channels and app identity as they are,
  or existing installs are stranded.

**Licensing**

- F is GPL-3.0-or-later. Don't bring OpenCE code from after 2026-10-19 07:12
  UTC, or thelinkin3000's `pgbots`/`bots_*` code: it is AGPL.
- The user's own code is theirs to relicense. SutlabSol's (mOTA-lEV) may be used
  under GPL-3.0 with attribution and a link to
  github.com/SutlabSol/Content-Extended-Additions.
- Before carrying a file over, check who wrote it:
  `python3 "$S/blame.py" <revision> <paths>`, run from O.
- Known not to bring:
  - *Game:* `server_json.*`, `overlay_menu.c`, `halo_overlay_menu.h`,
    `network_chat.c`, the chat parts of `halo_keyboard.h`, `server_http.c`,
    `profile_json.c`, the old many-node skinning in `rasterizer_xbox.c`.
  - *Android:* `packed_map.*` and `host_zstd.c` in `port/android/host`.
  - *Web:* `servers.js`, `masters.json`, `map-import-storage.js`,
    `map-import-files.js`, `mcc-import-worker.js`, `ce-import-worker.js`,
    `map-storage-worker.js`, `web_mcc_storage.*`, `web_mcc_library.js`.
  - *Tools:* `web_build_support.py`, MrBruh's changes to
    `windows_cross_build.py`.
- Never commit or ship maps, disc images, SPV3 files or other game data. Never
  read the Xbox SDK's headers.

**Upstream's, for F**

- The shared game protocol stays as it is. New network features go over Delta
  or between our own builds.
- 32-bit builds stay byte-identical unless a change is meant for them
  (`tools/port_neutrality_check.py`).

**To tell the user before a first release of F**

- Four WAV files in `port/assets/sounds` have an unknown origin.
- The rank insignia and the medal and skull icons are third-party art.

## 13. Resuming: first ten minutes

```sh
cd /Volumes/Watanodrive/Personal/halo-ce-universal && git status --short
cd "/Volumes/Watanodrive/Personal/Original Branches/content-chupavolved"
git status --short && git log --oneline -5       # expect a2201104c on top
python3 tools/evolved_progress.py --hours 72
pgrep -fl "MacOS/halo"                            # is the user playing?
```

1. Ask whether the last fixes worked for them, and which repository comes first.
2. If it is O: sections 9.1 and 9.2. Do 9.1 before any commit or release from
   that folder, whichever comes first.
3. If it is F: section 9.3, then 9.4.

If a detail is missing here, the earlier conversations are in
`/Users/watanoge/.claude/projects/-Volumes-Watanodrive-Personal-halo-ce-universal/`:
`ef15f228-….jsonl` is the port, `1d37e5fd-….jsonl` the Steam and Workshop work.
They are large and private: search them, and don't copy them elsewhere.
