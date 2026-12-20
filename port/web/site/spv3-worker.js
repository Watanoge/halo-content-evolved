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
- A spv34_maps folder from another device, or a zip of one (its maps at its
  top), its maps plain or packed: packed ones are kept as they are.

An older SPV3 is refused, as the game refuses it.

The release unpacks to 15 GB, more than most browsers give a site and slow to
put on a card, so the maps are packed again as they come out: zstd, in the
seekable form every phone's and console's game reads (docs/packed_maps.md),
which the web game reads too (port/web/src/web_packed_maps.c). They take
about what the zip does (5.6 GB), no file near the 4 GB a FAT32 card allows,
and the same files serve the browser and a console. map-packer.js
(port/web/packer) packs; a few workers, this script each, take a file apiece.

The zip is the player's file (several GB, zip64) and nothing in it is
trusted: its central directory is read at most 16 MB, names are checked
before they become paths (no "..", no drive, no leading slash), and each
file's size and CRC-32 are checked as it is written. spv34_files.json, beside
the files, names each one finished (its size and CRC in the release, and as
it is stored), so an interrupted copy goes on where it stopped and another
release replaces only what differs; spv34_installed.txt is written last.

Messages from the page:

- { type: 'zip', file }, { type: 'folder', files, paths } (a chosen folder's
  File objects, and their webkitRelativePath, which a File sent to a worker
  may not keep): into this browser. With fit: true, what
  fits when room is short. partial: true takes what there is, not all of
  SPV3.4 (a base zip, its update to follow).
- { type: 'console', handle, file or files }: onto a card or into a folder
  the player chose (showDirectoryPicker), for a Switch or a PS5. The files
  this browser has are copied; the others are packed from the zip or folder,
  when given.
- { type: 'zips' }: the files this browser has as zips to download, for a
  browser that cannot write to a folder. Each is under 4 GB, and made of the
  stored files where they are, so it takes no more room.
- { type: 'remove' }.

To the page: { type: 'progress', file, done, total, verb }, then { type:
'done', files, bytes, kept, leftOut } (bytes as stored; and where, for a
console; or zips: [{ name, blob }]) or { type: 'error', message }. When the
browser's room is short of all of it: { type: 'room', room, needed, fits,
leftOut } (the levels that would fit, and the others), and nothing is copied;
the same message again with fit: true copies what fits (the menus and shared
maps, then levels in campaign order), the rest to add later.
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
const STAMP_NAME = 'spv34_installed.txt';
const RECORD_NAME = 'spv34_files.json';
// the level the maps are packed at: the release zip's own size, some 100 MB/s
// a worker (the consoles' own packing, level 19, is 6% smaller and far slower)
const PACK_LEVEL = 3;
const ZSTD_MAGIC = 0xFD2FB528;
// a file packed here against the same file deflated in the zip (bitmaps.map,
// the worst, comes to 1.05), and against the plain file when a folder gives it
const PACKED_TO_DEFLATED = 1.06;
const PACKED_TO_PLAIN = 0.45;
// a zip for a console: under the 4 GB a FAT32 card's file may have
const ZIP_PART_BYTES = 3.9e9;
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

// ---------- a file on the internet, read as a File is (spv34-update-worker.js:
// a package of SPV3.4's on MediaFire, or a file of its update list)

const RESOLVE_PATH = '/spv3/resolve?url=';
const REMOTE_TRIES = 6;

function sleep(milliseconds) {
  return new Promise((resolve) => setTimeout(resolve, milliseconds));
}

// MediaFire's direct address for one of its pages, which the community server
// (api-opence's routes/routes_spv3.js) reads: a browser cannot follow its
// redirect itself (the first answer lets in mediafire.com alone), though the
// file's own host lets any site read it.
async function resolveLink(api, source) {
  const response = await fetch(api + RESOLVE_PATH + encodeURIComponent(source), { cache: 'no-store', credentials: 'omit' });
  let body = null;
  try { body = await response.json(); } catch { /* not JSON */ }
  const url = body && body.data && body.data.url;
  if (!response.ok || typeof url !== 'string' || !/^https:\/\/download\d*\.mediafire\.com\//.test(url)) {
    throw new Error(`The community server could not find MediaFire's download for ${decodeURIComponent(source.split('/').slice(-2, -1)[0] || source)}` +
      (body && body.error && body.error.type ? ` (${body.error.type})` : ` (HTTP ${response.status})`) + '.');
  }
  return url;
}

// { remote: true, url, total (the whole file's size), offset, size, source
// (a MediaFire page, asked again when its download has expired), api }: a
// slice of it is another; plain fields, so that it goes to another worker
// as it is (remoteFile makes one of what arrives).
class RemoteFile {
  constructor(fields) {
    this.remote = true;
    this.url = fields.url;
    this.total = fields.total;
    this.offset = fields.offset || 0;
    this.size = typeof fields.size === 'number' ? fields.size : fields.total - this.offset;
    this.source = fields.source || null;
    this.api = fields.api || null;
  }

  slice(start, end) {
    const from = Math.max(0, Math.min(start, this.size));
    const to = Math.max(from, Math.min(typeof end === 'number' ? end : this.size, this.size));
    return new RemoteFile({ ...this, offset: this.offset + from, size: to - from });
  }

  // the answer for bytes from..to of the whole file (to past the last); the
  // whole file is asked without a Range
  async response(from, to) {
    for (let tries = 1; ; tries++) {
      const whole = from === 0 && to === this.total;
      let response = null;
      try {
        response = await fetch(this.url, {
          headers: whole ? {} : { Range: `bytes=${from}-${to - 1}` }, cache: 'no-store', credentials: 'omit',
        });
      } catch (error) {
        if (tries >= REMOTE_TRIES) throw new Error(`Could not download from ${new URL(this.url).host}: ${error.message}`);
        await sleep(1000 * tries);
        continue;
      }
      if (response.status === 206 || (whole && response.status === 200)) {
        const range = /\/(\d+)\s*$/.exec(response.headers.get('Content-Range') || '');
        if (range && Number(range[1]) !== this.total) {
          response.body && response.body.cancel().catch(() => {});
          throw new Error(`${new URL(this.url).pathname.split('/').pop()} on the server is not the file SPV3.4's update list names ` +
            '(its size differs): try again later.');
        }
        return response;
      }
      response.body && response.body.cancel().catch(() => {});
      // (a MediaFire download expires: its page is asked again)
      if (this.source && this.api && [401, 403, 404, 410].includes(response.status) && tries < REMOTE_TRIES) {
        this.url = await resolveLink(this.api, this.source);
        continue;
      }
      if (response.status >= 500 && tries < REMOTE_TRIES) { await sleep(1000 * tries); continue; }
      throw new Error(`${new URL(this.url).host} answered HTTP ${response.status}.`);
    }
  }

  async arrayBuffer() {
    if (!this.size) return new ArrayBuffer(0);
    const buffer = await (await this.response(this.offset, this.offset + this.size)).arrayBuffer();
    if (buffer.byteLength !== this.size) throw new Error('A download came out short: try again.');
    return buffer;
  }

  // its bytes, asked again from where they stopped when the connection drops
  stream() {
    const file = this;
    const end = this.offset + this.size;
    let position = this.offset;
    let reader = null;
    let failures = 0;
    return new ReadableStream({
      async pull(controller) {
        for (;;) {
          if (position >= end) { controller.close(); return; }
          try {
            if (!reader) reader = (await file.response(position, end)).body.getReader();
            const { done, value } = await reader.read();
            if (done) throw new Error('The download stopped early.');
            const part = value.subarray(0, end - position);
            position += part.length;
            failures = 0;
            controller.enqueue(part);
            return;
          } catch (error) {
            reader = null;
            if (++failures >= REMOTE_TRIES) { controller.error(error); return; }
            await sleep(1000 * failures);
          }
        }
      },
      cancel() {
        if (reader) reader.cancel().catch(() => {});
      },
    });
  }
}

// A job's file again, after it came from another worker.
function remoteFile(file) {
  return file && file.remote === true && !(file instanceof RemoteFile) ? new RemoteFile(file) : file;
}

// ---------- streams

function inflated(stream) {
  return stream.pipeThrough(new DecompressionStream('deflate-raw'));
}

function sourceStream(source) {
  const stream = source.file.slice(source.offset, source.offset + source.size).stream();
  return source.method === METHOD_DEFLATE ? inflated(stream) : stream;
}

// ---------- the packer (map-packer.js), one in each worker

let packerMade = null;

function packer() {
  if (!packerMade) {
    packerMade = (async () => {
      if (typeof createMapPacker === 'undefined') importScripts('map-packer.js');
      return createMapPacker();
    })();
  }
  return packerMade;
}

// Fills the packer's input from a stream and gives take(count) each full
// frame, then the last: how many bytes went by. A stream's error past
// `size` bytes is let go (a deflated file followed by its data descriptor:
// the inflater complains about the bytes after the end it already gave).
async function eachFrame(module, stream, size, take) {
  const input = module._packer_input();
  const room = module._packer_input_size();
  const reader = stream.getReader();
  let total = 0;
  let filled = 0;
  while (total < size) {
    let chunk;
    try {
      chunk = await reader.read();
    } catch (error) {
      if (total === size) break;
      throw error;
    }
    if (chunk.done) break;
    let bytes = chunk.value.subarray(0, size - total);
    total += bytes.length;
    while (bytes.length) {
      const part = bytes.subarray(0, room - filled);
      module.HEAPU8.set(part, input + filled);
      filled += part.length;
      bytes = bytes.subarray(part.length);
      if (filled === room) { await take(filled); filled = 0; }
    }
  }
  reader.cancel().catch(() => {});
  if (filled) await take(filled);
  return total;
}

// ---------- where the files go: a folder of this site's storage, or one
// the player chose (both FileSystemDirectoryHandles)

async function folderFor(root, path, create) {
  let directory = root;
  for (const part of path.split('/').slice(0, -1)) {
    directory = await directory.getDirectoryHandle(part, { create });
  }
  return directory;
}

async function fileAt(root, path) {
  try {
    const directory = await folderFor(root, path, false);
    return await (await directory.getFileHandle(path.split('/').pop())).getFile();
  } catch {
    return null;
  }
}

async function removeAt(root, path) {
  try {
    await (await folderFor(root, path, false)).removeEntry(path.split('/').pop());
  } catch {
    // not there
  }
}

// A file of root written front to back: { write(bytes), close(), abort() }.
// This site's storage has its synchronous handles, much the faster; a folder
// of the player's takes only a writable stream, which puts the file in place
// as it closes.
async function openOutput(root, path) {
  const directory = await folderFor(root, path, true);
  const leaf = path.split('/').pop();
  const handle = await directory.getFileHandle(leaf, { create: true });
  let position = 0;
  let synchronous = null;
  for (let tries = 0; typeof handle.createSyncAccessHandle === 'function' && !synchronous; tries++) {
    try { synchronous = await handle.createSyncAccessHandle(); } catch (error) {
      if (error.name === 'NoModificationAllowedError') {
        // (held by a copy that stopped, whose page was closed or loaded again
        // a moment ago: it lets go within seconds)
        if (tries >= 60) throw new Error(`${leaf} is in use: close this site's other tabs, then try again.`);
        await new Promise((resolve) => setTimeout(resolve, 250));
        continue;
      }
      // (a folder of the player's: not in this site's storage)
      if (typeof handle.createWritable !== 'function') throw error;
      break;
    }
  }
  if (synchronous) {
    synchronous.truncate(0);
    return {
      write: async (bytes) => {
        let written = 0;
        while (written < bytes.length) {
          const count = synchronous.write(bytes.subarray(written), { at: position });
          if (!count) throw new Error(`Could not write ${leaf}: is the device full?`);
          written += count;
          position += count;
        }
      },
      close: async () => { synchronous.flush(); synchronous.close(); },
      abort: async () => { synchronous.close(); await directory.removeEntry(leaf).catch(() => {}); },
    };
  }
  const writable = await handle.createWritable({ keepExistingData: false });
  return {
    write: async (bytes) => { await writable.write(bytes); },
    close: () => writable.close(),
    abort: async () => {
      await writable.abort().catch(() => {});
      await directory.removeEntry(leaf).catch(() => {});
    },
  };
}

async function writeText(root, path, text) {
  const output = await openOutput(root, path);
  try {
    await output.write(new TextEncoder().encode(text));
    await output.close();
  } catch (error) {
    await output.abort();
    throw error;
  }
}

// The files finished in root: { dest: { size, crc, stored, storedCrc } },
// those still there at their stored size.
async function readRecord(root) {
  const record = {};
  try {
    const { files } = JSON.parse(await (await fileAt(root, RECORD_NAME)).text());
    for (const [dest, entry] of Object.entries(files)) {
      const file = safeRelative(dest) ? await fileAt(root, dest) : null;
      if (file && file.size === entry.stored) record[dest] = entry;
    }
  } catch {
    // none, or not one
  }
  return record;
}

function writeRecord(root, record) {
  return writeText(root, RECORD_NAME, JSON.stringify({ format: 1, files: record }, null, 1) + '\n');
}

// ---------- one file

function isMap(dest) {
  return endsWithCi(dest, '.yelo') || endsWithCi(dest, '.map');
}

async function isPacked(file) {
  return file.size > 4 && view(await readBytes(file, 0, 4)).getUint32(0, true) === ZSTD_MAGIC;
}

function hex(bytes) {
  return Array.from(bytes, (byte) => byte.toString(16).padStart(2, '0')).join('');
}

function shaOf(module) {
  const at = module._packer_sha_finish();
  return hex(module.HEAPU8.subarray(at, at + 32));
}

// The packer's SHA-256 is one at a time: work(module) for each in turn (a
// worker's downloads at once, spv34-update-worker.js's).
let packerTurn = Promise.resolve();

function withPacker(work) {
  const turn = packerTurn.then(async () => work(await packer()));
  packerTurn = turn.catch(() => {});
  return turn;
}

// The SHA-256 of `size` bytes of a stream (as SPV3.4's update list names a
// file by), and their CRC-32: { sha256, crc }. count(bytes) as they go.
function hashStream(stream, size, count) {
  return withPacker((module) => hashStreamWith(module, stream, size, count));
}

async function hashStreamWith(module, stream, size, count) {
  module._packer_sha_start();
  let crc = 0;
  const total = await eachFrame(module, stream, size, async (bytes) => {
    module._packer_sha_input(bytes);
    crc = module._packer_crc(crc, bytes) >>> 0;
    if (count) count(bytes);
  });
  if (total !== size) throw new Error(`A file came out ${total} bytes, not ${size}.`);
  return { sha256: shaOf(module), crc };
}

// A packed file's frames, from its seek table (Zstandard's seekable format:
// docs/packed_maps.md): [{ offset, packed, size }].
async function packedFrames(file) {
  if (file.size < 17) throw new Error('A packed map is damaged.');
  const footer = view(await readBytes(file, file.size - 9, file.size));
  const count = footer.getUint32(0, true);
  const entrySize = footer.getUint8(4) & 0x80 ? 12 : 8;
  if (footer.getUint32(5, true) !== 0x8F92EAB1 || count > 1 << 20 || 17 + count * entrySize > file.size) {
    throw new Error('A packed map is damaged (its seek table).');
  }
  const table = view(await readBytes(file, file.size - 9 - count * entrySize, file.size - 9));
  const frames = [];
  let offset = 0;
  for (let index = 0; index < count; index++) {
    const packed = table.getUint32(index * entrySize, true);
    frames.push({ offset, packed, size: table.getUint32(index * entrySize + 4, true) });
    offset += packed;
  }
  return frames;
}

// The SHA-256 of a file as the game reads it (a packed map's map): for a
// file stored here before its record kept one.
async function hashStored(file, count) {
  if (!await isPacked(file)) return (await hashStream(file.stream(), file.size, count)).sha256;
  const frames = await packedFrames(file);
  return (await withPacker((module) => hashFrames(module, file, frames, count))).sha256;
}

// One frame of a packed file unpacked into the packer's input: its size.
async function unpackFrame(module, file, frame) {
  if (frame.packed > module._packer_unpack_input_size()) throw new Error('A packed map is damaged (a frame too large).');
  module.HEAPU8.set(await readBytes(file, frame.offset, frame.offset + frame.packed), module._packer_unpack_input());
  const size = module._packer_unpack(frame.packed);
  if (size !== frame.size) throw new Error('A packed map is damaged (a frame does not unpack).');
  return size;
}

// A packed file's map as the game reads it: { sha256, crc, size }.
async function hashFrames(module, file, frames, count) {
  module._packer_sha_start();
  let crc = 0;
  let total = 0;
  for (const frame of frames) {
    const size = await unpackFrame(module, file, frame);
    module._packer_sha_input(size);
    crc = module._packer_crc(crc, size) >>> 0;
    total += size;
    if (count) count(size);
  }
  return { sha256: shaOf(module), crc, size: total };
}

// A packed file's map as a stream (a zip's file for a build that reads no
// packed maps); done(crc) once it has all gone by.
function unpackedStream(file, done) {
  let frames = null;
  let index = 0;
  let crc = 0;
  return new ReadableStream({
    async pull(controller) {
      if (!frames) frames = await packedFrames(file);
      if (index >= frames.length) {
        if (done) done(crc);
        controller.close();
        return;
      }
      const frame = frames[index++];
      controller.enqueue(await withPacker(async (module) => {
        const size = await unpackFrame(module, file, frame);
        crc = module._packer_crc(crc, size) >>> 0;
        const at = module._packer_input();
        return module.HEAPU8.slice(at, at + size);
      }));
    },
  });
}

// The size of a packed file's map.
async function unpackedSize(file) {
  return (await packedFrames(file)).reduce((sum, frame) => sum + frame.size, 0);
}

// Writes a job's file into root, packed if it is a map (and not yet), its
// size and CRC checked (and its SHA-256, when the job names it: sha256, as
// SPV3.4's update list does); one that fails is removed. A job: { dest,
// size, crc (null: not known), room (its size stored, guessed), file, entry
// (the zip's) or stored (a file already as it is stored, and its record);
// plain: the file is not packed (one downloaded, not looked at first);
// replace: written even where the record has one of its size and CRC }. Its
// record comes back. progress(count) counts the release's bytes.
async function writeJob(root, job, progress) {
  const module = await packer();
  const known = typeof job.crc === 'number';
  job.file = remoteFile(job.file);
  const source = job.entry ? await entrySource(job.file, job.entry) : null;
  const stream = source ? sourceStream(source) : job.file.stream();
  // (a spv34_maps of another device's, packed: copied as it is, its map
  // hashed from it after)
  const packed = !job.stored && !source && !job.plain && (job.packed || (isMap(job.dest) && await isPacked(job.file)));
  const pack = isMap(job.dest) && !job.stored && !packed;
  // (a stored file's bytes are packed: its record's SHA-256 goes on)
  const hashing = !job.stored && !packed;
  const length = job.stored ? job.stored.stored : packed ? job.file.size : job.size;
  const output = await openOutput(root, job.dest);
  const leaf = job.dest.split('/').pop();
  let crc = 0;
  let stored = 0;
  try {
    if (pack && !module._packer_start(PACK_LEVEL)) throw new Error('This page is out of memory.');
    if (hashing) module._packer_sha_start();
    const total = await eachFrame(module, stream, length, async (count) => {
      if (hashing) module._packer_sha_input(count);
      if (pack) {
        const packed = module._packer_frame(count);
        if (!packed) throw new Error(`Could not pack ${leaf}.`);
        const at = module._packer_output();
        await output.write(module.HEAPU8.subarray(at, at + packed));
        stored += packed;
      } else {
        const at = module._packer_input();
        crc = module._packer_crc(crc, count) >>> 0;
        await output.write(module.HEAPU8.subarray(at, at + count));
        stored += count;
      }
      progress(job.stored || packed ? count * (job.size / Math.max(1, length)) : count);
    });
    let storedCrc = crc;
    let unpacked = null;
    if (packed) {
      unpacked = await hashFrames(module, job.file, await packedFrames(job.file));
      if (unpacked.size !== job.size) throw new Error(`${leaf} is damaged (its size).`);
      crc = unpacked.crc;
    }
    if (pack && total) {
      const table = module._packer_finish();
      const at = module._packer_output();
      await output.write(module.HEAPU8.subarray(at, at + table));
      stored += table;
      crc = module._packer_map_crc() >>> 0;
      storedCrc = module._packer_packed_crc() >>> 0;
    }
    if (total !== length) throw new Error(`${leaf} came out ${total} bytes, not ${length}.`);
    if (job.stored) {
      if (crc !== job.stored.storedCrc) throw new Error(`${leaf} is damaged here: add the SPV3 zip again.`);
      crc = job.stored.crc;
    } else if (known && crc !== job.crc) {
      throw new Error(`${leaf} is damaged (CRC): download the zip again.`);
    }
    const sha256 = unpacked ? unpacked.sha256 : hashing ? shaOf(module) : job.stored.sha256;
    if (job.sha256 && sha256 !== job.sha256) {
      throw new Error(`${leaf} is not the file SPV3.4's update list names (its SHA-256 differs).`);
    }
    await output.close();
    return sha256 ? { size: job.size, crc, stored, storedCrc, sha256 } : { size: job.size, crc, stored, storedCrc };
  } catch (error) {
    await output.abort();
    throw error;
  }
}

// The jobs, each in a worker of its own while there are some free (this
// script again), finished(job, record) called as each ends, one at a time.
// Without workers inside workers, one after another here.
async function runJobs(root, jobs, workers, progress, finished) {
  if (workers < 2 || jobs.length < 2 || typeof Worker === 'undefined') {
    for (const job of jobs) await finished(job, await writeJob(root, job, (count) => progress(job, count)));
    return;
  }
  // (the largest first: bitmaps.map takes as long as five levels)
  const waiting = jobs.slice().sort((a, b) => b.size - a.size);
  const running = new Set();
  const team = [];
  let ending = Promise.resolve();
  try {
    await new Promise((resolve, reject) => {
      let left = jobs.length;
      const next = (worker) => {
        const job = waiting.shift();
        worker.job = job || null;
        if (!job) return;
        running.add(job);
        worker.postMessage({ type: 'job', root, job });
      };
      for (let index = 0; index < Math.min(workers, jobs.length); index++) {
        const worker = new Worker('spv3-worker.js');
        team.push(worker);
        worker.onerror = (event) => reject(new Error(event.message || 'The SPV3 copy stopped.'));
        worker.onmessage = (event) => {
          const { data } = event;
          const job = worker.job;
          if (data.type === 'count') { progress(job, data.count); return; }
          if (data.type === 'error') { reject(new Error(data.message)); return; }
          running.delete(job);
          ending = ending.then(() => finished(job, data.record)).then(() => {
            if (!--left) resolve();
          });
          ending.catch(reject);
          next(worker);
        };
        next(worker);
      }
    });
  } finally {
    for (const worker of team) worker.terminate();
    for (const job of running) await removeAt(root, job.dest);
  }
}

// ---------- the copies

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

function roomOf(jobs) {
  return jobs.reduce((sum, job) => sum + job.room, 0);
}

// What to copy in `room` bytes: all of `work` when it fits; else what SPV3
// needs to start (the resource maps, ui.yelo, the scripts) and then the
// levels in campaign order while they fit. { chosen, leftOut, coreSize }
function planRoom(work, room) {
  const core = work.filter((job) => !isLevel(job.dest));
  const coreSize = roomOf(core);
  if (roomOf(work) <= room) return { chosen: work, leftOut: [], coreSize };
  const levels = work.filter((job) => isLevel(job.dest))
    .sort((a, b) => levelRank(a.dest) - levelRank(b.dest) || lower(a.dest).localeCompare(lower(b.dest)));
  const chosen = core.slice();
  const leftOut = [];
  let used = coreSize;
  for (const level of levels) {
    if (used + level.room <= room) { chosen.push(level); used += level.room; }
    else leftOut.push(levelName(level.dest));
  }
  return { chosen, leftOut, coreSize };
}

// Copies the jobs into root (a spv34_maps folder); a file its record names
// as the same is kept. options: room (the bytes there are; none: not
// known), fit (copy what fits of it), workers, verb. Short of room without
// fit, nothing is copied and the error's `room` tells what would fit.
async function copyJobs(root, jobs, options) {
  const record = await readRecord(root);
  const work = [];
  for (const job of jobs) {
    const kept = record[job.dest];
    if (kept && !job.replace && kept.size === job.size && (typeof job.crc !== 'number' || kept.crc === job.crc)) continue;
    delete record[job.dest];
    work.push(job);
  }
  const kept = jobs.length - work.length;
  let chosen = work;
  if (typeof options.room === 'number') {
    // (what a file written again leaves is room too)
    let room = options.room;
    for (const job of work) room += (await fileAt(root, job.dest) || { size: 0 }).size;
    const plan = planRoom(work, room);
    if (plan.leftOut.length) {
      if (plan.coreSize > room) {
        throw new Error(`The browser lets this site keep ${gb(room)} more, and SPV3's menus and shared maps ` +
          `alone need ${gb(plan.coreSize)}.`);
      }
      if (!options.fit) {
        const error = new Error('room');
        error.room = {
          room,
          needed: roomOf(work),
          fits: plan.chosen.filter((job) => isLevel(job.dest)).map((job) => levelName(job.dest)),
          leftOut: plan.leftOut,
        };
        throw error;
      }
    }
    chosen = plan.chosen;
  }
  const total = chosen.reduce((sum, job) => sum + job.size, 0);
  let done = 0;
  let bytes = 0;
  let lastReport = 0;
  // (not whole until it ends, which the page says of a folder without it)
  if (chosen.length) {
    await removeAt(root, STAMP_NAME);
    await writeRecord(root, record);
  }
  await runJobs(root, chosen, options.workers || 1, (job, count) => {
    done += count;
    const now = Date.now();
    if (options.progress && now - lastReport > 150) {
      lastReport = now;
      options.progress({ type: 'progress', file: job.dest, done: Math.min(done, total), total, verb: options.verb });
    }
  }, async (job, entry) => {
    record[job.dest] = entry;
    bytes += entry.stored;
    await writeRecord(root, record);
  });
  const missing = jobs.filter((job) => !record[job.dest]).map((job) => levelName(job.dest));
  // (another release's, or a copy cut short: not this one's)
  for (const job of jobs) if (!record[job.dest]) await removeAt(root, job.dest);
  const levels = jobs.filter((job) => isLevel(job.dest) && record[job.dest]).length;
  await writeText(root, STAMP_NAME, `SPV3.4 extracted=${jobs.length - missing.length} maps=${levels} (web, packed)\n` +
    (missing.length ? `left_out=${missing.join(',')}\n` : ''));
  return { files: chosen.length + kept, bytes, kept, leftOut: missing };
}

// ---------- what there is to copy

// A packed map (a spv34_maps of another device's) as a job: its size the
// map's, its CRC not known until it is read.
async function packedJob(dest, file) {
  return { dest, size: await unpackedSize(file), crc: null, room: file.size, file, entry: null, packed: true };
}

// The zip's files the game reads as jobs (writeJob), whether SPV3.4's or
// not: the release zip (in a folder or at its top), or a zip of a
// spv34_maps (its maps at its top, plain or packed).
async function zipFiles(file) {
  const entries = await zipEntries(file);
  const flat = !entries.some((entry) => /^maps\//i.test(withoutRoot(entry.name)));
  const jobs = [];
  for (const entry of entries) {
    if (!entry.size) continue;
    const relative = withoutRoot(entry.name);
    const dest = classifyPath(relative) || (flat && !relative.includes('/') ? classify('maps', relative) : null);
    if (!dest) continue;
    if (isMap(dest) && entry.method === METHOD_STORED) {
      const source = await entrySource(file, entry);
      const data = file.slice(source.offset, source.offset + source.size);
      if (await isPacked(data)) { jobs.push(await packedJob(dest, data)); continue; }
    }
    const room = !isMap(dest) ? entry.size :
      entry.method === METHOD_DEFLATE ? entry.compressedSize * PACKED_TO_DEFLATED : entry.size * PACKED_TO_PLAIN;
    jobs.push({ dest, size: entry.size, crc: entry.crc, room, file, entry });
  }
  return jobs;
}

// The zip's or the folder's files as jobs (writeJob).
async function zipJobs(file) {
  const jobs = await zipFiles(file);
  checkSpv34(jobs.map((job) => job.dest), 'This zip');
  return jobs;
}

// A chosen folder: the release zip unpacked (maps/ui.yelo in it, or its maps
// folder alone), or a spv34_maps (ui.yelo in it, its files where the game
// has them), packed or not.
async function folderFiles(chosen, paths) {
  const files = [...chosen].map((file, index) => ({
    path: ((paths && paths[index]) || file.webkitRelativePath || file.name).replace(/\\/g, '/'), file }));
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
    if (!dest) continue;
    if (isMap(dest) && await isPacked(file)) { jobs.push(await packedJob(dest, file)); continue; }
    const room = !isMap(dest) ? file.size : file.size * (lower(dest) === 'sounds.map' ? 1 : PACKED_TO_PLAIN);
    jobs.push({ dest, size: file.size, crc: null, room, file, entry: null });
  }
  return jobs;
}

async function folderJobs(chosen, paths) {
  const jobs = await folderFiles(chosen, paths);
  checkSpv34(jobs.map((job) => job.dest), 'This folder');
  return jobs;
}

// The files this browser has finished, as jobs that copy them as they are.
async function storedJobs(root) {
  const jobs = [];
  for (const [dest, stored] of Object.entries(await readRecord(root))) {
    jobs.push({ dest, size: stored.size, crc: stored.crc, room: stored.stored, file: await fileAt(root, dest), stored });
  }
  return jobs;
}

// ---------- a card or folder for a console

async function childFolder(directory, name) {
  for await (const [found, handle] of directory.entries()) {
    if (handle.kind === 'directory' && lower(found) === lower(name)) return handle;
  }
  return null;
}

// The spv34_maps to fill for the folder the player chose, and its path from
// there: the game's folder has it beside maps; a Switch's card has the
// game's folder at switch/Halo; and a spv34_maps is itself.
async function consoleFolder(chosen) {
  if (lower(chosen.name) === FOLDER) return { root: chosen, where: chosen.name };
  const homebrew = await childFolder(chosen, 'switch');
  let game = chosen;
  let where = chosen.name;
  if (homebrew) {
    game = await childFolder(homebrew, 'Halo') || await homebrew.getDirectoryHandle('halo', { create: true });
    where = [chosen.name, homebrew.name, game.name].filter((name) => name && name !== '\\').join('/');
  } else if (lower(chosen.name) === 'switch') {
    game = await childFolder(chosen, 'Halo') || await chosen.getDirectoryHandle('halo', { create: true });
    where = `${chosen.name}/${game.name}`;
  }
  return { root: await game.getDirectoryHandle(FOLDER, { create: true }), where: `${where}/${FOLDER}` };
}

// ---------- zips of the files this browser has, for a console

const ZIP_FLAG_UTF8 = 0x0800;

function dosStamp(date) {
  return {
    time: (date.getHours() << 11) | (date.getMinutes() << 5) | (date.getSeconds() >> 1),
    date: ((Math.max(1980, date.getFullYear()) - 1980) << 9) | ((date.getMonth() + 1) << 5) | date.getDate(),
  };
}

// A zip of these ({ name, file, size, crc }: files stored as they are) as a
// Blob of its headers around the files: nothing is read or copied until it
// is saved. Under 4 GB, so without zip64.
function zipBlob(files) {
  const stamp = dosStamp(new Date());
  const parts = [];
  const directory = [];
  let offset = 0;
  for (const { name, file, size, crc } of files) {
    const nameBytes = new TextEncoder().encode(name);
    const local = new Uint8Array(30 + nameBytes.length);
    const central = new Uint8Array(46 + nameBytes.length);
    // (the fields both have, from the version needed to the extra's length)
    const fields = (dataView, at) => {
      dataView.setUint16(at, 20, true);
      dataView.setUint16(at + 2, ZIP_FLAG_UTF8, true);
      dataView.setUint16(at + 4, METHOD_STORED, true);
      dataView.setUint16(at + 6, stamp.time, true);
      dataView.setUint16(at + 8, stamp.date, true);
      dataView.setUint32(at + 10, crc, true);
      dataView.setUint32(at + 14, size, true);
      dataView.setUint32(at + 18, size, true);
      dataView.setUint16(at + 22, nameBytes.length, true);
    };
    view(local).setUint32(0, ZIP_LOCAL_SIG, true);
    fields(view(local), 4);
    local.set(nameBytes, 30);
    view(central).setUint32(0, ZIP_CD_SIG, true);
    view(central).setUint16(4, 20, true);
    fields(view(central), 6);
    view(central).setUint32(42, offset, true);
    central.set(nameBytes, 46);
    parts.push(local, file);
    directory.push(central);
    offset += local.length + size;
  }
  const directorySize = directory.reduce((sum, record) => sum + record.length, 0);
  const end = new Uint8Array(22);
  view(end).setUint32(0, ZIP_EOCD_SIG, true);
  view(end).setUint16(8, files.length, true);
  view(end).setUint16(10, files.length, true);
  view(end).setUint32(12, directorySize, true);
  view(end).setUint32(16, offset, true);
  return new Blob([...parts, ...directory, end], { type: 'application/zip' });
}

// The jobs of storedJobs shared among zips of at most `limit` bytes, the
// stamp and the record with the last: [{ name, blob }].
function zipParts(jobs, stamp, limit) {
  const parts = [[]];
  let used = 0;
  const small = jobs.filter((job) => !isMap(job.dest));
  for (const job of [...jobs.filter((entry) => isMap(entry.dest)), ...small]) {
    if (parts.at(-1).length && used + job.stored.stored > limit) { parts.push([]); used = 0; }
    parts.at(-1).push({ name: `${FOLDER}/${job.dest}`, file: job.file, size: job.stored.stored, crc: job.stored.storedCrc });
    used += job.stored.stored + 1024;
  }
  const text = new TextEncoder().encode(stamp);
  parts.at(-1).push({ name: `${FOLDER}/${STAMP_NAME}`, file: new Blob([text]), size: text.length, crc: crc32(0, text) });
  return parts.map((files, index) => ({
    name: parts.length > 1 ? `${FOLDER}_${index + 1}_of_${parts.length}.zip` : `${FOLDER}.zip`,
    blob: zipBlob(files),
  }));
}

// ---------- the messages

async function storageFolder(create) {
  const storage = await navigator.storage.getDirectory();
  return storage.getDirectoryHandle(FOLDER, { create });
}

async function remove() {
  const storage = await navigator.storage.getDirectory();
  await storage.removeEntry(FOLDER, { recursive: true }).catch(() => {});
  // (the copy of a zip an older page built here)
  await storage.removeEntry('spv3_export', { recursive: true }).catch(() => {});
  return { files: 0, bytes: 0, kept: 0, leftOut: [] };
}

// half the processors, which leaves the other half to the browser's own
// inflating and writing
function workerCount(most) {
  return Math.max(1, Math.min(most, Math.floor((navigator.hardwareConcurrency || 2) / 2)));
}

async function sourceJobs(message) {
  return message.file ? zipJobs(message.file) : message.files ? folderJobs(message.files, message.paths) : null;
}

async function answer(message) {
  const progress = (data) => postMessage(data);
  if (message.type === 'remove') return remove();
  if (message.type === 'zip' || message.type === 'folder') {
    // (partial: what there is of SPV3.4, its update to bring the rest: the
    // SPV3.4 page's, from a base zip)
    const jobs = !message.partial ? await sourceJobs(message) :
      message.file ? await zipFiles(message.file) : await folderFiles(message.files, message.paths);
    // (the zip an older page built here goes: its room is the maps')
    await (await navigator.storage.getDirectory()).removeEntry('spv3_export', { recursive: true }).catch(() => {});
    return copyJobs(await storageFolder(true), jobs,
      { room: await roomLeft(), fit: !!message.fit, workers: workerCount(4), verb: 'Adding', progress });
  }
  const here = await storageFolder(false).then(storedJobs, () => []);
  if (message.type === 'zips') {
    if (!here.length) throw new Error('Add the SPV3 zip to this browser first.');
    const stamp = await fileAt(await storageFolder(false), STAMP_NAME);
    if (!stamp) throw new Error('The SPV3 copy here did not finish: add the zip again first.');
    const zips = zipParts(here, await stamp.text(), ZIP_PART_BYTES);
    return { files: here.length, bytes: roomOf(here), kept: 0, leftOut: [], zips };
  }
  // (a console: what this browser has, where it is the source's own)
  const given = await sourceJobs(message);
  const stored = new Map(here.map((job) => [job.dest, job]));
  const jobs = given ? given.map((job) => {
    const same = stored.get(job.dest);
    return same && same.size === job.size && (job.crc === null || same.crc === job.crc) ? same : job;
  }) : here;
  if (!jobs.length) throw new Error('Choose the SPV3 zip first.');
  const { root, where } = await consoleFolder(message.handle);
  // (two at once: a card is slower than the packing)
  const result = await copyJobs(root, jobs, { workers: workerCount(2), verb: 'Copying', progress });
  return { ...result, where };
}

function messageOf(error) {
  if (error && error.name === 'QuotaExceededError') {
    return 'There is no more room. What was copied is kept: make room, then press it again to go on.';
  }
  if (error && error.name === 'NotAllowedError') return 'The browser did not let this page write to that folder.';
  return error && error.message ? error.message : String(error);
}

if (typeof WorkerGlobalScope !== 'undefined') {
  onmessage = async (event) => {
    const message = event.data;
    try {
      if (message.type === 'job') {
        // (one of the workers of runJobs)
        let count = 0;
        const record = await writeJob(message.root, message.job, (bytes) => {
          count += bytes;
          if (count < 8 * 1024 * 1024) return;
          postMessage({ type: 'count', count });
          count = 0;
        });
        postMessage({ type: 'count', count });
        postMessage({ type: 'record', record });
        return;
      }
      postMessage({ type: 'done', ...await answer(message) });
    } catch (error) {
      if (error && error.room) { postMessage({ type: 'room', ...error.room }); return; }
      postMessage({ type: 'error', message: messageOf(error) });
    }
  };
}

// (for the tests: port/web/tests)
if (typeof module !== 'undefined') {
  module.exports = { zipJobs, folderJobs, zipFiles, folderFiles, checkSpv34, unpackedStream, isPacked, storedJobs, copyJobs, consoleFolder, zipParts, planRoom, zipEntries,
    entrySource, classify, classifyPath, withoutRoot, crc32, RemoteFile, remoteFile, resolveLink, hashStream,
    hashStored, packedFrames, readRecord, writeRecord, storageFolder, fileAt, roomLeft, workerCount, isMap,
    isLevel, inflated, packer, eachFrame, shaOf, view, readBytes, dosStamp, lower, safeRelative, messageOf };
}
