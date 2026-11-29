# Maps packed with zstd

Settings > Gameplay > **PACK MAPS** (`game.pack_maps`) keeps the maps packed
with zstd on the storage, on Android, the Switch and the PS5. A slow card
reads a packed map faster than a plain one (the Switch's card measured
37 MB/s), and a packed map takes about half the room.

| Choice | What is packed |
| --- | --- |
| OFF | nothing more; maps packed already stay packed and load as before |
| WHEN LOADED | a map once the game has loaded it (a Custom Edition map's resource maps with it) |
| ALL MAPS | every map of `maps` and of `custom_maps` (and its folders, one level), then the maps that arrive: looked for when it is chosen, at each start and every 5 minutes |

## The format

A packed map is still `<name>.map`. Its bytes are Zstandard's seekable
format (`contrib/seekable_format` of zstd 1.5.7): independent frames of
1 MB of the map at level 19, then a skippable frame with the seek table and
each frame's XXH64 low 32 bits (`port/android/host/packed_map.c`). So:

- the map is read at any offset by unpacking only the frames there (on the
  bloodgulch benchmark, 1 MB frames cost 1% of the whole file's ratio:
  2.119 against 2.140);
- `zstd -d name.map -o plain.map` on a computer unpacks it whole.

What the frames hold is the map as the game reads it:

- Custom Edition, HaloMD and Halo PC maps and the resource maps
  (`bitmaps.map`, `sounds.map`, `loc.map`): their bytes as they were, so a
  map's version in network games (the hash of its bytes) and map sharing are
  unchanged;
- the game's own Xbox maps (the `maps` folder's, zlib-packed after their
  header): unpacked. The map copy takes an Xbox map whose size is its
  header's as it is (`source/cache/cache_files_decompress_windows.c`).

Not packed: Xbox maps in `custom_maps` (their zlib bytes are their version),
and MCC maps, which the host reads itself (`host_mcc_hash.c`,
`host_mcc_convert.c`, `host_file_share.c`).

## Reading

The hosts answer the guest's file calls on the map cache already
(`port/android/host/host_memory_files.c`); a packed map is read there too.
A read-only open of a `.map` file whose first bytes are zstd's gives a
memory file's descriptor; reads unpack the frames they reach (the last 4
read kept, a frame about 6 ms on the Switch), stat and fstat give the map's
own size, writes are refused. Any other open is the system's. The Switch's
`host_syscall.c` sends its opens and stats there; Android's and the PS5's
reach it through `host_memory_file_guest_path_call`.

## Packing

`port/android/host/host_packed_maps.c`, one thread in each host at the
system's lowest priority (the Switch's helper core at priority 0x3F, the
PS5's lowest FIFO priority, Android's nice 19 and SCHED_IDLE), so it takes
only the time the game's threads leave. A map is packed into
`<name>.map.packed` beside it, every frame unpacked again and its checksum
checked, then put in the map's place with the map's times (not on the
Switch, whose file system keeps none). The Switch cannot remove a file the
game has open: a map played is replaced once the game lets it go. A
`.packed` file left by a run that stopped is removed, or put in place if
its map is gone. The guest tells the host the setting and the folders
(`host_packed_maps_configure`, `port/linux/game/packed_maps.c`) and each
map it loads (`host_packed_maps_loaded`, from `scenario_tags_load`).

Level 19 packs about 1.3 MB/s on the Switch's core (bloodgulch, 44 MB, in
some 35 s); a large Custom Edition library takes hours, in the background.
Its memory is two frames and a Zstandard context of about 15 MB.

## Checks

`tools/test_packed_map.py` (the format: written, read at any offset, bad
files refused), `tools/test_host_syscall.py` (a packed map through the
guest's calls) and `tools/test_packed_maps.py` (the packer on folders of its
own: the Xbox map unpacked, Custom Edition maps as they were, what is left
alone, WHEN LOADED).
