# OpenCE Dual Lua 5.4.9 Scripting Guide

OpenCE ships an embedded, sandboxed **Lua 5.4.9** runtime compiled with `LUA_COMPAT_5_3` (vendored under `port/third_party/lua54/`, MIT license) across Windows, Linux, Android, and WebAssembly.

Each loaded script runs inside an isolated `lua_State` VM (`CE_LUA_MAX_SCRIPTS = 16` active scripts per map), supporting **two APIs side by side**:

1. **Legacy Chimera / SPV3 compatibility** routed strictly through a bounded virtual-address translation table ([ce_lua_vmem.c](../port/linux/game/ce_lua_vmem.c)).
2. **Modern portable `opence.*` API** ([ce_lua.c](../port/linux/game/ce_lua.c)) designed for new cross-platform maps, mods, and scripts.

---

## 1. Portable `opence.*` API

The `opence` global table exposes metadata (`opence.api_version == 1`, `opence.lua_version == "5.4.9"`, `opence.compat_5_3 == true`, `opence.sandboxed == true`) and ten structured sub-tables:

| Namespace | Functions | Notes |
| --- | --- | --- |
| `opence.map` | `name()`, `full_name()`, `is_opensauce()`, `is_downloaded()`, `difficulty()`, `tick()`, `is_paused()` | Query loaded scenario state and tick counter. |
| `opence.events` | `on(event, fn)`, `off(id_or_event)` | Subscribe/unsubscribe lifecycle events (`tick`, `preframe`, `frame`, `map_load`, `map_unload`, `command`, etc.). |
| `opence.timers` | `after(ticks, fn, ...)`, `every(ticks, fn, ...)`, `cancel(id)` | Up to `64` timers per VM, synchronized to simulation ticks. |
| `opence.console` | `log(msg)`, `print(msg [, r, g, b])`, `hud(msg)`, `exec(cmd)` | Structured logging (`debug.txt` / stdout), console output, HUD text, and HaloScript execution. |
| `opence.hs` | `eval(expr)`, `get_global(name)`, `set_global(name, val)` | Evaluate HaloScript and read/write scenario HS globals safely. |
| `opence.players` | `count()`, `local_index()`, `get(idx)`, `set_speed(idx, mult)` | Inspect players and adjust movement speed multipliers. |
| `opence.objects` | `exists(handle)`, `get(handle)`, `set_position(h, x, y, z)`, `set_velocity(h, vx, vy, vz)`, `spawn(tag_id, x, y, z)`, `delete(h)`, `find_by_tag(tag_id)` | Safe object queries, transforms, and spawn/delete (`CE_LUA_MAX_SPAWNS_PER_TICK = 8`). |
| `opence.tags` | `count()`, `find(group, path)`, `list(group)` | Lookup cache tags by group and path (with group-hierarchy matching). |
| `opence.opensauce` | `set_visr(enabled)`, `set_thermal(enabled)`, `set_reflex(enabled)`, `set_sprint(enabled)` | Control OpenSauce post-process & movement states when active. |
| `opence.sandbox` | `stats()` | Inspect the VM's memory usage and sandbox limits. |

Example (`scripts/global/hello_opence.lua`):

```lua
local alerted = false

opence.events.on("tick", function()
    if not alerted then
        alerted = true
        opence.console.log("Loaded map: " .. opence.map.name())
    end
end)

opence.timers.after(30, function()
    opence.console.print("One second elapsed in OpenCE Lua!", 0.4, 0.9, 1.0)
end)
```

---

## 2. Chimera / SPV3 Virtual-Address Compatibility

Classic Chimera Lua scripts (such as SPV3 scripts) expect 32-bit Halo PC addresses and struct offsets (for example `0x40440000` tag space, `get_tag`, `get_object`, `get_player`, `read_u8`/`read_u16`/`read_u32`/`read_f32`, `write_*`, `set_callback`, `set_timer`, `stop_timer`, `execute_script`).

Because OpenCE compiles natively for 64-bit desktop, ARM64 Android, and 32-bit WebAssembly, Lua **never** dereferences raw host pointers:

- Every virtual address read/write is translated through [ce_lua_vmem.c](../port/linux/game/ce_lua_vmem.c) onto OpenCE's real structs (`source/cache/cache_files.c`, object/player tables, and known HUD/engine globals).
- Synthesized tag-table lookups in `0x40440000` are strictly bounded to `header_tag_count` so injected menu tags never shadow map string pools.
- Tag lookup (`get_tag`) supports CE `'mod2'` -> OpenCE `'mode'` group remapping and inherited parent group matching.
- Out-of-bounds reads and read-only header/tag-table writes are blocked and logged cleanly without crashing.

---

## 3. Sandbox & Safety Limits

- **Memory cap:** `16 MiB` per script VM (`CE_LUA_MEM_LIMIT`).
- **Watchdog:** `250,000` VM instructions per callback/load invocation (`CE_LUA_MAX_INSTRUCTIONS`); a VM is disabled after `3` consecutive timeouts (`CE_LUA_MAX_CONSECUTIVE_TIMEOUTS`).
- **Filesystem & OS isolation:** Host `io` writes/arbitrary host opens, `os.execute`, `debug`, and dynamic C library loading are replaced with safe sandboxed stubs (`blocked in OpenCE Lua sandbox`).
- **Downloaded maps:** When `opence.map.is_downloaded()` is true (maps received via multiplayer map sharing), scripts run in restricted read-only vmem mode (`g_lua_mgr.is_downloaded`) so untrusted downloaded maps cannot mutate client state.
- **Error log flooding guard:** Identical runtime callback errors are suppressed per VM after 3 occurrences.

---

## 4. Script Discovery & Configuration

When a map loads (`ce_lua_on_map_load`), OpenCE checks these unique root directories in order, skipping duplicates, and loads `scripts/global/*.lua` followed by `scripts/map/<map_name>.lua`:

1. `paths.lua_scripts` (`HALO_LUA_SCRIPTS_PATH`), when set
2. For active SPV3 sub-engine maps or scenarios starting with `spv34\` / `spv34/`:
   - `<paths.spv34>/lua`, `<paths.spv34>/../lua`, and `<paths.spv34>/../chimera/lua` when `paths.spv34` (`HALO_SPV34_PATH`) is set
   - `<data_root>/spv34_maps/lua` otherwise
3. `<paths.custom_maps>/lua` (or `<data_root>/custom_maps/lua`) when loading from `custom_maps\`
4. `<data_root>/lua`
5. `<save_root>/lua`

Relevant `config.toml` settings:

- `game.lua_scripts = true` (`HALO_LUA_SCRIPTS`): master toggle for script execution.
- `paths.lua_scripts = ""` (`HALO_LUA_SCRIPTS_PATH`): optional external script root.
- `paths.spv34 = ""` (`HALO_SPV34_PATH`): SPV3.4 map/asset folder used to locate SPV3 Lua roots; defaults to `<data_root>/spv34_maps`.

Console commands:

- `lua_status`: lists active and disabled script VMs with per-VM memory usage.
- `lua_reload`: tears down and reloads Lua scripts for the current map.

---

## 5. Testing

Run the standalone Lua 5.4 sandbox and virtual-memory test suite (`port/tools/ce_lua_test.c`) with:

```sh
python -m pytest tools/test_ce_lua.py
```
