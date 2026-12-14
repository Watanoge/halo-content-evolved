/*
SPV3-WORKER.JS

Copies SPV3 into the site's Origin Private File System, where the game reads
it (/data/spv34_maps: port/web/src/web_main.c mounts the storage at /data, and
d:\spv34_maps is the data root's spv34_maps, as on every platform). The web
build has no file picker of its own (port/linux/src/sdl_platform.c's are
empty there), so the launcher page brings SPV3 in, as it does the disc.

What it takes, as the game's own extractor does
(port/linux/src/spv3_extractor.c, whose rules this follows):

- SPV3.4's release zip: the mod's folder as it is played on a PC, zipped
  (everything in one folder, or at the zip's top). The files the game reads
  are kept (classify): maps/*.yelo and maps' bitmaps.map, sounds.map and
  loc.map go to spv34_maps, the Lua scripts to spv34_maps/lua, and doom.bin,
  photo.bin and the few files of controls/ it knows where they are named.
  (The root's .bik videos are left out: no build plays them.)
- That folder, unpacked, or its maps folder.
- A spv34_maps folder from another device.

An older SPV3 is refused, as the game refuses it.

The zip is the player's file (several GB, zip64) and nothing in it is
trusted: its central directory is read at most 16 MB, names are checked
before they become paths (no "..", no drive, no leading slash), and each
file's size and CRC-32 are checked as it is written. A file already there at
its size is kept, so an interrupted copy goes on where it stopped;
spv34_installed.txt is written last.

Messages from the page: { type: 'zip', file }, { type: 'folder', files }
(a chosen folder's File objects, with webkitRelativePath) or
{ type: 'remove' }. To the page: { type: 'progress', file, done, total },
then { type: 'done', files, bytes, kept, leftOut } or { type: 'error', message }.
{ type: 'export', file, handle } (or files, from a folder) makes a zip of
spv34_maps instead, for a device whose game cannot take SPV3 apart itself (the
Switch, the PS5): the same files, stored, under spv34_maps/, with its
spv34_installed.txt; written to handle (the page's showSaveFilePicker) or,
without one, to this site's storage (spv3_export/spv34_maps.zip) for the page
to download. Its progress as the copy's, then { type: 'done', files, bytes,
saved: 'handle' or 'storage' }.
When the browser's room is short of all of it: { type: 'room', room, needed,
fits, leftOut } (the levels that would fit, and the others), and nothing is
copied; the same message again with fit: true copies what fits (the menus
and shared maps, then levels in campaign order), the rest to add later.
*/

'use strict';

const ZIP_LOCAL_SIG = 0x04034B50;
const ZIP_CD_SIG = 0x02014B50;
const ZIP_EOCD_SIG = 0x06054B50;
const ZIP64_EOCD_SIG = 0x06064B50;
const ZIP64_LOCATOR_SIG = 0x07064B50;
const ZIP_MAX_CD_BYTES = 16 * 1024 * 1024;
const METHOD_STORED = 0;
const METHOD_DEFLATE = 8;
const FOLDER = 'spv34_maps';
const RESOURCE_MAPS = ['bitmaps.map', 'sounds.map', 'loc.map'];
// (maps only 3.4 has: spv3_extractor.c's is_spv34_exclusive_map_name)
const SPV34_MAPS = ['spv3_covieship_spartan.yelo', 'spv3_covieship_flood.yelo', 'spv3_engine_covenant.yelo',
  'spv3_lobby_spartan.yelo', 'spv3_lobby_flood.yelo', 'spv3_swamptower_spartan.yelo', 'spv3_swamptower_flood.yelo'];
// the rest of what the game reads: the DOOM and photo modes' data, the HUD's
// font and counters, and SPV3.4's own settings
const ROOT_FILES = ['doom.bin', 'photo.bin'];
const CONTROLS_FILES = ['controls/qtypepro-condbook.ttf', 'controls/spv3_hires/counter_number_schematics.shb',
  'controls/spv3_sharp_text.ini', 'controls/spv3.4_extras.ini'];
// (kept free for the game's own files: saved games, replays, settings)
const ROOM_KEPT_BACK = 256 * 1024 * 1024;
// the campaign's levels in their order: the first kept when there is not
// room for all
const LEVEL_ORDER = ['spv3a05', 'spv3a10', 'spv3a30', 'spv3a50', 'spv3b30', 'spv3b30_evolved', 'spv3b40', 'spv3c10',
  'spv3c20', 'spv3c40', 'spv3d20', 'spv3d25', 'spv3d30', 'spv3d30_evolved', 'spv3d40'];

// ---------- small things

function lower(text) {
  return text.replace(/[A-Z]/g, (letter) => String.fromCharCode(letter.charCodeAt(0) + 32));
}

function startsWithCi(text, prefix) {
  return lower(text).startsWith(lower(prefix));
}

function endsWithCi(text, suffix) {
  return lower(text).endsWith(lower(suffix));
}

function latin1(bytes) {
  let text = '';
  for (let index = 0; index < bytes.length; index += 0x8000) {
    text += String.fromCharCode.apply(null, bytes.subarray(index, index + 0x8000));
  }
  return text;
}

async function readBytes(file, start, end) {
  return new Uint8Array(await file.slice(start, end).arrayBuffer());
}

function view(bytes) {
  return new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
}

function u64(dataView, offset) {
  return Number(dataView.getBigUint64(offset, true));
}

const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1;
    table[n] = c >>> 0;
  }
  return table;
})();

function crc32(crc, bytes) {
  let c = ~crc >>> 0;
  for (let index = 0; index < bytes.length; index++) c = CRC_TABLE[(c ^ bytes[index]) & 0xFF] ^ (c >>> 8);
  return ~c >>> 0;
}

// A relative path that stays inside the folder it is written to.
function safeRelative(path) {
  return typeof path === 'string' && !path.includes('..') && !path.includes(':') &&
    !path.startsWith('/') && !path.startsWith('\\');
}

// Where one of SPV3.4's files goes in spv34_maps, or null for a file the game
// does not run (spv3_extractor.c's classify_spv3_entry).
function classify(entryPath, entryName) {
  if (!entryName || !safeRelative(entryPath || '') || !safeRelative(entryName)) return null;
  const full = (entryPath ? `${entryPath}/${entryName}` : entryName).replace(/\\/g, '/');
  const lowerFull = lower(full);
  if (startsWithCi(full, 'maps/data_files/')) return null;
  if (startsWithCi(full, 'maps/') && endsWithCi(entryName, '.yelo')) return entryName;
  if (RESOURCE_MAPS.some((name) => lowerFull === `maps/${name}`)) return entryName;
  if (lower(entryName) === 'cheape.map') return null;
  if (ROOT_FILES.includes(lowerFull) || CONTROLS_FILES.includes(lowerFull)) return full;
  // (the root's .bik videos: no build has a Bink decoder, port/linux/src/bink_null.c)
  if (!entryPath && endsWithCi(entryName, '.bik')) return null;
  if (lowerFull.includes('/.git/') || startsWithCi(full, 'lua/.git') || full.includes('/DEPRECATED/')) return null;
  if (startsWithCi(full, 'chimera/lua/') && endsWithCi(entryName, '.lua')) {
    return `lua/scripts/${full.slice('chimera/lua/'.length)}`;
  }
  if (startsWithCi(full, 'lua/') && endsWithCi(entryName, '.lua')) return full;
  return null;
}

// ---------- the zip

// The zip's entries: [{ name, method, compressedSize, size, crc, localOffset }].
async function zipEntries(file) {
  if (file.size < 22) throw new Error('This is not a zip file.');
  const tailLength = Math.min(file.size, 65557);
  const tail = await readBytes(file, file.size - tailLength, file.size);
  const tailView = view(tail);
  let eocd = -1;
  for (let index = tail.length - 22; index >= 0; index--) {
    if (tailView.getUint32(index, true) === ZIP_EOCD_SIG) { eocd = index; break; }
  }
  if (eocd < 0) throw new Error('This is not a zip file (no end of its directory).');
  let count = tailView.getUint16(eocd + 10, true);
  let directorySize = tailView.getUint32(eocd + 12, true);
  let directoryOffset = tailView.getUint32(eocd + 16, true);
  if (count === 0xFFFF || directorySize === 0xFFFFFFFF || directoryOffset === 0xFFFFFFFF) {
    const locator = file.size - tailLength + eocd - 20;
    if (locator < 0) throw new Error('The zip64 directory is missing.');
    const locatorBytes = await readBytes(file, locator, locator + 20);
    if (view(locatorBytes).getUint32(0, true) !== ZIP64_LOCATOR_SIG) throw new Error('The zip64 directory is missing.');
    const record = u64(view(locatorBytes), 8);
    const recordBytes = await readBytes(file, record, record + 56);
    const recordView = view(recordBytes);
    if (recordBytes.length < 56 || recordView.getUint32(0, true) !== ZIP64_EOCD_SIG) {
      throw new Error('The zip64 directory is damaged.');
    }
    count = u64(recordView, 32);
    directorySize = u64(recordView, 40);
    directoryOffset = u64(recordView, 48);
  }
  if (directorySize > ZIP_MAX_CD_BYTES || directoryOffset + directorySize > file.size) {
    throw new Error("The zip's directory is too large or damaged.");
  }
  const directory = await readBytes(file, directoryOffset, directoryOffset + directorySize);
  const directoryView = view(directory);
  const entries = [];
  let position = 0;
  while (position + 46 <= directory.length && entries.length < count) {
    if (directoryView.getUint32(position, true) !== ZIP_CD_SIG) break;
    const method = directoryView.getUint16(position + 10, true);
    const crc = directoryView.getUint32(position + 16, true);
    let compressedSize = directoryView.getUint32(position + 20, true);
    let size = directoryView.getUint32(position + 24, true);
    const nameLength = directoryView.getUint16(position + 28, true);
    const extraLength = directoryView.getUint16(position + 30, true);
    const commentLength = directoryView.getUint16(position + 32, true);
    let localOffset = directoryView.getUint32(position + 42, true);
    const nameStart = position + 46;
    if (nameStart + nameLength + extraLength > directory.length) break;
    const name = latin1(directory.subarray(nameStart, nameStart + nameLength)).replace(/\\/g, '/');
    // (zip64: the sizes and offset too large for 32 bits, in that order)
    let extra = nameStart + nameLength;
    const extraEnd = extra + extraLength;
    while (extra + 4 <= extraEnd) {
      const id = directoryView.getUint16(extra, true);
      const length = directoryView.getUint16(extra + 2, true);
      if (id === 0x0001) {
        let field = extra + 4;
        if (size === 0xFFFFFFFF && field + 8 <= extra + 4 + length) { size = u64(directoryView, field); field += 8; }
        if (compressedSize === 0xFFFFFFFF && field + 8 <= extra + 4 + length) {
          compressedSize = u64(directoryView, field); field += 8;
        }
        if (localOffset === 0xFFFFFFFF && field + 8 <= extra + 4 + length) { localOffset = u64(directoryView, field); }
      }
      extra += 4 + length;
    }
    entries.push({ name, method, compressedSize, size, crc, localOffset });
    position = nameStart + nameLength + extraLength + commentLength;
  }
  return entries;
}

// An entry's path without the folder the release zip holds everything in
// (spv3_extractor.c's strip_zip_root_prefix).
function withoutRoot(name) {
  if (/^(maps|chimera|lua|controls)\//i.test(name)) return name;
  const slash = name.indexOf('/');
  return slash >= 0 && slash + 1 < name.length ? name.slice(slash + 1) : name;
}

function classifyPath(path) {
  const slash = path.lastIndexOf('/');
  return classify(slash < 0 ? '' : path.slice(0, slash), path.slice(slash + 1));
}

// Whether these files are SPV3.4's: its menus, the resource maps, and a map
// only it has.
function checkSpv34(dests, what) {
  const names = new Set(dests.map(lower));
  if (!names.has('ui.yelo')) throw new Error(`${what} has no SPV3.4 maps (no maps/ui.yelo).`);
  for (const name of RESOURCE_MAPS) if (!names.has(name)) throw new Error(`${what} has no ${name}: is the download complete?`);
  if (!SPV34_MAPS.some((name) => names.has(name))) {
    throw new Error(`${what} is an older SPV3 or not all of it: choose SPV3.4.`);
  }
}

// Where an entry's bytes are: { file, offset, size, method } (method 0:
// the bytes as they are; 8: deflated, as an entry of the release zip is).
async function entrySource(file, entry) {
  const local = await readBytes(file, entry.localOffset, entry.localOffset + 30);
  if (local.length < 30 || view(local).getUint32(0, true) !== ZIP_LOCAL_SIG) {
    throw new Error(`The zip's ${entry.name} is damaged.`);
  }
  const offset = entry.localOffset + 30 + view(local).getUint16(26, true) + view(local).getUint16(28, true);
  if (offset + entry.compressedSize > file.size) throw new Error(`The zip's ${entry.name} is cut short (is the download complete?).`);
  if (entry.method !== METHOD_STORED && entry.method !== METHOD_DEFLATE) {
    throw new Error(`The zip's ${entry.name} is compressed in a way this page cannot read.`);
  }
  return { file, offset, size: entry.compressedSize, method: entry.method };
}

// ---------- streams

function inflated(stream) {
  return stream.pipeThrough(new DecompressionStream('deflate-raw'));
}

function sourceStream(source) {
  const stream = source.file.slice(source.offset, source.offset + source.size).stream();
  return source.method === METHOD_DEFLATE ? inflated(stream) : stream;
}

// ---------- the storage

async function folderFor(root, path, create) {
  let directory = root;
  for (const part of path.split('/').slice(0, -1)) {
    directory = await directory.getDirectoryHandle(part, { create });
  }
  return directory;
}

async function existingSize(root, path) {
  try {
    const directory = await folderFor(root, path, false);
    const file = await (await directory.getFileHandle(path.split('/').pop())).getFile();
    return file.size;
  } catch {
    return -1;
  }
}

function writeAll(access, bytes, position, name) {
  let written = 0;
  while (written < bytes.length) {
    const result = access.write(bytes.subarray(written), { at: position + written });
    if (!result) throw new Error(`Could not write ${name}: is the device full?`);
    written += result;
  }
}

// Writes a stream to spv34_maps/<path>, checking its size and CRC; a file
// that fails is removed. With its size known (the zip's directory's),
// no more than that is written.
async function writeFile(root, path, stream, expected, progress) {
  const directory = await folderFor(root, path, true);
  const leaf = path.split('/').pop();
  const handle = await directory.getFileHandle(leaf, { create: true });
  const access = await handle.createSyncAccessHandle();
  let position = 0;
  let crc = 0;
  let ok = false;
  try {
    access.truncate(0);
    const known = typeof expected.size === 'number';
    const reader = stream.getReader();
    while (!known || position < expected.size) {
      let chunk;
      try {
        chunk = await reader.read();
      } catch (error) {
        // (a deflated file followed by its data descriptor: the inflater
        // complains about the bytes after the end it already gave)
        if (known && position === expected.size) break;
        throw error;
      }
      if (chunk.done) break;
      const bytes = known ? chunk.value.subarray(0, expected.size - position) : chunk.value;
      writeAll(access, bytes, position, leaf);
      crc = crc32(crc, bytes);
      position += bytes.length;
      progress(bytes.length);
    }
    reader.cancel().catch(() => {});
    access.flush();
    if (known && position !== expected.size) throw new Error(`${leaf} came out ${position} bytes, not ${expected.size}.`);
    if (expected.crc !== null && expected.crc !== undefined && crc !== expected.crc) throw new Error(`${leaf} is damaged (CRC).`);
    ok = true;
  } finally {
    access.close();
    if (!ok) await directory.removeEntry(leaf).catch(() => {});
  }
  return position;
}

// The room the browser still gives this site, a little kept back for the
// game's own files (saved games, replays).
async function roomLeft() {
  if (!navigator.storage.estimate) return Infinity;
  const { quota, usage } = await navigator.storage.estimate();
  return quota ? Math.max(0, quota - (usage || 0) - ROOM_KEPT_BACK) : Infinity;
}

function gb(bytes) {
  return `${(Math.floor(bytes / 1e8) / 10).toFixed(1)} GB`;
}

async function writeStamp(root, files, maps, leftOut) {
  const handle = await root.getFileHandle('spv34_installed.txt', { create: true });
  const access = await handle.createSyncAccessHandle();
  try {
    access.truncate(0);
    const text = `SPV3.4 extracted=${files} maps=${maps} (web)\n` +
      (leftOut.length ? `left_out=${leftOut.join(',')}\n` : '');
    writeAll(access, new TextEncoder().encode(text), 0, 'spv34_installed.txt');
    access.flush();
  } finally {
    access.close();
  }
}

// ---------- the copies

function isLevel(dest) {
  return endsWithCi(dest, '.yelo') && lower(dest) !== 'ui.yelo';
}

function levelName(dest) {
  return dest.replace(/\.yelo$/i, '');
}

// A level's place: the campaign in its order, then the rest by name.
function levelRank(dest) {
  const index = LEVEL_ORDER.indexOf(lower(levelName(dest)));
  return index >= 0 ? index : LEVEL_ORDER.length;
}

// What to copy in `room` bytes: all of `work` when it fits; else what SPV3
// needs to start (the resource maps, ui.yelo, the scripts) and then the
// levels in campaign order while they fit. { chosen, leftOut, coreSize }
function planRoom(work, room) {
  const core = work.filter((job) => !isLevel(job.dest));
  const coreSize = core.reduce((sum, job) => sum + job.size, 0);
  if (work.reduce((sum, job) => sum + job.size, 0) <= room) return { chosen: work, leftOut: [], coreSize };
  const levels = work.filter((job) => isLevel(job.dest))
    .sort((a, b) => levelRank(a.dest) - levelRank(b.dest) || lower(a.dest).localeCompare(lower(b.dest)));
  const chosen = core.slice();
  const leftOut = [];
  let used = coreSize;
  for (const level of levels) {
    if (used + level.size <= room) { chosen.push(level); used += level.size; }
    else leftOut.push(levelName(level.dest));
  }
  return { chosen, leftOut, coreSize };
}

// Copies the jobs ({ dest, size, open: async () => ({ stream, size, crc }) })
// into spv34_maps; one already there at its size is kept. When the browser's
// room is short: without `options.fit`, nothing is copied and the error's
// `room` tells what would fit; with it, what fits (planRoom), the other
// levels left out to add later.
async function copyJobs(jobs, options) {
  const storage = await navigator.storage.getDirectory();
  const root = await storage.getDirectoryHandle(FOLDER, { create: true });
  const work = [];
  let kept = 0;
  for (const job of jobs) {
    if (job.size && await existingSize(root, job.dest) === job.size) kept++;
    else work.push(job);
  }
  const room = await roomLeft();
  const plan = planRoom(work, room);
  if (plan.leftOut.length) {
    if (plan.coreSize > room) {
      throw new Error(`The browser lets this site keep ${gb(room)} more, and SPV3's menus and shared maps ` +
        `alone need ${gb(plan.coreSize)}.`);
    }
    if (!options || !options.fit) {
      const error = new Error('room');
      error.room = {
        room,
        needed: work.reduce((sum, job) => sum + job.size, 0),
        fits: plan.chosen.filter((job) => isLevel(job.dest)).map((job) => levelName(job.dest)),
        leftOut: plan.leftOut,
      };
      throw error;
    }
  }
  const total = plan.chosen.reduce((sum, job) => sum + job.size, 0);
  let done = 0;
  let lastReport = 0;
  for (const job of plan.chosen) {
    const opened = await job.open();
    await writeFile(root, job.dest, opened.stream, { size: typeof job.size === 'number' ? job.size : opened.size, crc: job.size === 0 ? null : opened.crc }, (count) => {
      done += count;
      const now = Date.now();
      if (now - lastReport > 150) {
        lastReport = now;
        postMessage({ type: 'progress', file: job.dest, done, total });
      }
    });
  }
  // (what is there now: kept from before, and written)
  const present = new Set();
  for await (const [name, handle] of root.entries()) if (handle.kind === 'file') present.add(lower(name));
  const missing = jobs.filter((job) => isLevel(job.dest) && !present.has(lower(job.dest))).map((job) => levelName(job.dest));
  const levels = jobs.filter((job) => isLevel(job.dest) && present.has(lower(job.dest))).length;
  await writeStamp(root, jobs.length - missing.length, levels, missing);
  return { files: plan.chosen.length + kept, bytes: total, kept, leftOut: missing };
}

// ---------- the export: a zip of spv34_maps to take to another device

const EXPORT_FOLDER = 'spv3_export';
const EXPORT_NAME = 'spv34_maps.zip';
const ZIP_FLAG_UTF8 = 0x0800;
const U32_MAX = 0xFFFFFFFF;

function dosStamp(date) {
  return {
    time: (date.getHours() << 11) | (date.getMinutes() << 5) | (date.getSeconds() >> 1),
    date: ((Math.max(1980, date.getFullYear()) - 1980) << 9) | ((date.getMonth() + 1) << 5) | date.getDate(),
  };
}

// A zip written front to back through write(bytes, position), every file
// stored: a local header with its CRC and sizes put back once the file has
// gone by, then the central directory, zip64's records when the offsets pass
// 4 GB (every file is smaller: none of SPV3's is near it).
class ZipWriter {
  constructor(write) {
    this.write = write;
    this.position = 0;
    this.entries = [];
    this.stamp = dosStamp(new Date());
  }

  async put(bytes) {
    await this.write(bytes, this.position);
    this.position += bytes.length;
  }

  // a file from a stream; expected.size (when known) caps it, expected.crc
  // (when known) checks it
  async add(name, stream, expected, progress) {
    const nameBytes = new TextEncoder().encode(name);
    const offset = this.position;
    const header = new Uint8Array(30 + nameBytes.length);
    const headerView = view(header);
    headerView.setUint32(0, ZIP_LOCAL_SIG, true);
    headerView.setUint16(4, 20, true);
    headerView.setUint16(6, ZIP_FLAG_UTF8, true);
    headerView.setUint16(8, METHOD_STORED, true);
    headerView.setUint16(10, this.stamp.time, true);
    headerView.setUint16(12, this.stamp.date, true);
    headerView.setUint16(26, nameBytes.length, true);
    header.set(nameBytes, 30);
    await this.put(header);
    const known = typeof expected.size === 'number';
    const reader = stream.getReader();
    let size = 0;
    let crc = 0;
    while (!known || size < expected.size) {
      let chunk;
      try {
        chunk = await reader.read();
      } catch (error) {
        // (as writeFile: a deflated file followed by its data descriptor)
        if (known && size === expected.size) break;
        throw error;
      }
      if (chunk.done) break;
      const bytes = known ? chunk.value.subarray(0, expected.size - size) : chunk.value;
      await this.put(bytes);
      crc = crc32(crc, bytes);
      size += bytes.length;
      if (progress) progress(bytes.length);
    }
    reader.cancel().catch(() => {});
    if (known && size !== expected.size) throw new Error(`${name} came out ${size} bytes, not ${expected.size}.`);
    if (expected.crc !== null && expected.crc !== undefined && crc !== expected.crc) throw new Error(`${name} is damaged (CRC).`);
    if (size >= U32_MAX) throw new Error(`${name} is too large for this zip.`);
    const sizes = new Uint8Array(12);
    view(sizes).setUint32(0, crc, true);
    view(sizes).setUint32(4, size, true);
    view(sizes).setUint32(8, size, true);
    await this.write(sizes, offset + 14);
    this.entries.push({ nameBytes, offset, size, crc });
  }

  async addBytes(name, bytes) {
    await this.add(name, new Blob([bytes]).stream(), { size: bytes.length, crc: crc32(0, bytes) });
  }

  async finish() {
    const start = this.position;
    for (const entry of this.entries) {
      const far = entry.offset >= U32_MAX;
      const record = new Uint8Array(46 + entry.nameBytes.length + (far ? 12 : 0));
      const recordView = view(record);
      recordView.setUint32(0, ZIP_CD_SIG, true);
      recordView.setUint16(4, 45, true);
      recordView.setUint16(6, far ? 45 : 20, true);
      recordView.setUint16(8, ZIP_FLAG_UTF8, true);
      recordView.setUint16(10, METHOD_STORED, true);
      recordView.setUint16(12, this.stamp.time, true);
      recordView.setUint16(14, this.stamp.date, true);
      recordView.setUint32(16, entry.crc, true);
      recordView.setUint32(20, entry.size, true);
      recordView.setUint32(24, entry.size, true);
      recordView.setUint16(28, entry.nameBytes.length, true);
      recordView.setUint16(30, far ? 12 : 0, true);
      recordView.setUint32(42, far ? U32_MAX : entry.offset, true);
      record.set(entry.nameBytes, 46);
      if (far) {
        const extra = 46 + entry.nameBytes.length;
        recordView.setUint16(extra, 0x0001, true);
        recordView.setUint16(extra + 2, 8, true);
        recordView.setBigUint64(extra + 4, BigInt(entry.offset), true);
      }
      await this.put(record);
    }
    const size = this.position - start;
    const count = this.entries.length;
    const zip64 = start >= U32_MAX || this.position >= U32_MAX || count >= 0xFFFF;
    if (zip64) {
      const recordAt = this.position;
      const record = new Uint8Array(56 + 20);
      const recordView = view(record);
      recordView.setUint32(0, ZIP64_EOCD_SIG, true);
      recordView.setBigUint64(4, 44n, true);
      recordView.setUint16(12, 45, true);
      recordView.setUint16(14, 45, true);
      recordView.setBigUint64(24, BigInt(count), true);
      recordView.setBigUint64(32, BigInt(count), true);
      recordView.setBigUint64(40, BigInt(size), true);
      recordView.setBigUint64(48, BigInt(start), true);
      recordView.setUint32(56, ZIP64_LOCATOR_SIG, true);
      recordView.setBigUint64(56 + 8, BigInt(recordAt), true);
      recordView.setUint32(56 + 16, 1, true);
      await this.put(record);
    }
    const end = new Uint8Array(22);
    const endView = view(end);
    endView.setUint32(0, ZIP_EOCD_SIG, true);
    endView.setUint16(8, Math.min(count, 0xFFFF), true);
    endView.setUint16(10, Math.min(count, 0xFFFF), true);
    endView.setUint32(12, Math.min(size, U32_MAX), true);
    endView.setUint32(16, Math.min(start, U32_MAX), true);
    await this.put(end);
    return this.position;
  }
}

// Where the export goes: the player's file (a FileSystemFileHandle the page
// asked for), else this site's storage. { write, close, saved }
async function exportTarget(handle, needed) {
  if (handle) {
    const writable = await handle.createWritable({ keepExistingData: false });
    return {
      write: (bytes, position) => writable.write({ type: 'write', position, data: bytes }),
      close: () => writable.close(),
      abort: () => writable.abort().catch(() => {}),
      saved: 'handle',
    };
  }
  const storage = await navigator.storage.getDirectory();
  await storage.removeEntry(EXPORT_FOLDER, { recursive: true }).catch(() => {});
  const room = await roomLeft();
  if (needed > room) {
    throw new Error(`The browser lets this site keep ${gb(room)} more, and the zip needs ${gb(needed)}. ` +
      'A browser that can save straight to a file (Chrome, Edge) needs no room here.');
  }
  const folder = await storage.getDirectoryHandle(EXPORT_FOLDER, { create: true });
  const access = await (await folder.getFileHandle(EXPORT_NAME, { create: true })).createSyncAccessHandle();
  access.truncate(0);
  return {
    write: async (bytes, position) => writeAll(access, bytes, position, EXPORT_NAME),
    close: async () => { access.flush(); access.close(); },
    abort: async () => {
      access.close();
      await storage.removeEntry(EXPORT_FOLDER, { recursive: true }).catch(() => {});
    },
    saved: 'storage',
  };
}

// The jobs (as copyJobs takes them) into a zip: spv34_maps/<dest> each, and
// the stamp the game's own extractor writes last.
async function exportJobs(jobs, options) {
  const total = jobs.reduce((sum, job) => sum + (job.size || 0), 0);
  const target = await exportTarget(options.handle, total + 64 * 1024 * 1024);
  let ok = false;
  try {
    const zip = new ZipWriter(target.write);
    let done = 0;
    let lastReport = 0;
    for (const job of jobs) {
      const opened = await job.open();
      await zip.add(`${FOLDER}/${job.dest}`, opened.stream,
        { size: typeof job.size === 'number' ? job.size : opened.size, crc: job.size === 0 ? null : opened.crc }, (count) => {
          done += count;
          const now = Date.now();
          if (now - lastReport > 150) {
            lastReport = now;
            postMessage({ type: 'progress', file: job.dest, done, total, verb: 'Zipping' });
          }
        });
    }
    const levels = jobs.filter((job) => isLevel(job.dest)).length;
    await zip.addBytes(`${FOLDER}/spv34_installed.txt`,
      new TextEncoder().encode(`SPV3.4 extracted=${jobs.length} maps=${levels} (web export)\n`));
    const bytes = await zip.finish();
    await target.close();
    ok = true;
    return { files: jobs.length, bytes, saved: target.saved };
  } finally {
    if (!ok) await target.abort();
  }
}

async function fromZip(file, options) {
  const jobs = [];
  for (const entry of await zipEntries(file)) {
    const dest = entry.size ? classifyPath(withoutRoot(entry.name)) : null;
    if (!dest) continue;
    jobs.push({
      dest,
      size: entry.size,
      open: async () => ({ stream: sourceStream(await entrySource(file, entry)), size: entry.size, crc: entry.crc }),
    });
  }
  checkSpv34(jobs.map((job) => job.dest), 'This zip');
  return ((options && options.sink) || copyJobs)(jobs, options);
}

// A chosen folder: the release zip unpacked (maps/ui.yelo in it, or its maps
// folder alone), or a spv34_maps (ui.yelo in it, its files where the game
// has them).
async function fromFolder(chosen, options) {
  const files = [...chosen].map((file) => ({ path: (file.webkitRelativePath || file.name).replace(/\\/g, '/'), file }));
  const ui = files.map(({ path }) => path).filter((path) => /(^|\/)ui\.yelo$/i.test(path))
    .sort((a, b) => a.length - b.length)[0];
  if (!ui) throw new Error('Choose the SPV3.4 folder, unpacked from its zip, or a spv34_maps folder (with ui.yelo in it).');
  const mapsDir = ui.slice(0, ui.length - 'ui.yelo'.length);
  const release = /(^|\/)maps\/$/i.test(mapsDir);
  const root = release ? mapsDir.slice(0, mapsDir.length - 'maps/'.length) : mapsDir;
  const jobs = [];
  for (const { path, file } of files) {
    if (!path.startsWith(root) || !file.size) continue;
    const relative = path.slice(root.length);
    // (in a spv34_maps the maps are at its top: as the release's maps/)
    const dest = classifyPath(relative) || (!release && !relative.includes('/') ? classify('maps', relative) : null);
    if (dest) jobs.push({ dest, size: file.size, open: async () => ({ stream: file.stream(), size: file.size, crc: null }) });
  }
  checkSpv34(jobs.map((job) => job.dest), 'This folder');
  return ((options && options.sink) || copyJobs)(jobs, options);
}

async function remove() {
  const storage = await navigator.storage.getDirectory();
  await storage.removeEntry(FOLDER, { recursive: true }).catch(() => {});
  await storage.removeEntry(EXPORT_FOLDER, { recursive: true }).catch(() => {});
  return { files: 0, bytes: 0, kept: 0 };
}

if (typeof WorkerGlobalScope !== 'undefined') {
  onmessage = async (event) => {
    try {
      const message = event.data;
      const options = { fit: !!message.fit };
      if (message.type === 'export') {
        options.sink = exportJobs;
        options.handle = message.handle || null;
      }
      const result = message.type === 'zip' || (message.type === 'export' && message.file) ?
        await fromZip(message.file, options) :
        message.type === 'folder' || message.type === 'export' ? await fromFolder(message.files, options) :
          await remove();
      postMessage({ type: 'done', ...result });
    } catch (error) {
      if (error && error.room) { postMessage({ type: 'room', ...error.room }); return; }
      postMessage({ type: 'error', message: error && error.message ? error.message : String(error) });
    }
  };
}

// (for the tests: port/web/tests)
if (typeof module !== 'undefined') {
  module.exports = { ZipWriter, exportJobs, fromZip, fromFolder, planRoom, zipEntries, entrySource, classify, withoutRoot, crc32 };
}
