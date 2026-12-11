/*
SPV3-WORKER.JS

Copies SPV3 into the site's Origin Private File System, where the game reads
it (/data/spv3_maps: port/web/src/web_main.c mounts the storage at /data, and
d:\spv3_maps is the data root's spv3_maps, as on every platform). The web
build has no file picker of its own (port/linux/src/sdl_platform.c's are
empty there), so the launcher page brings SPV3 in, as it does the disc.

What it takes, as the game's own extractor does
(port/linux/src/spv3_extractor.c, whose rules this follows):

- SPV3's release zip (spv3.3.0.zip). Its data/manifest.bin is raw deflate
  of an XML list of packages; each package is data/<name> (the name the manifest gives), one zip local
  file entry (stored or deflated) holding one of SPV3's files. The files the
  game runs are kept (classify): maps/*.yelo and maps' bitmaps.map, sounds.map
  and loc.map go to spv3_maps, the root's .bik videos to spv3_maps/bink, the
  Lua scripts to spv3_maps/lua.
- The installer's data folder (manifest.bin and the packages beside it),
  read the same way.
- An SPV3 already extracted: the folder that holds ui.yelo (or its maps
  folder), whose .yelo maps and resource maps are copied.

The zip is the player's file (several GB, zip64) and nothing in it is
trusted: its central directory is read at most 16 MB, names are checked
before they become paths (no "..", no drive, no leading slash), and each
file's size and CRC-32 are checked as it is written. A file already there at
its size is kept, so an interrupted copy goes on where it stopped;
spv3_installed.txt is written last.

Messages from the page: { type: 'zip', file }, { type: 'folder', files }
(a chosen folder's File objects, with webkitRelativePath) or
{ type: 'remove' }. To the page: { type: 'progress', file, done, total },
then { type: 'done', files, bytes, kept } or { type: 'error', message }.
*/

'use strict';

const ZIP_LOCAL_SIG = 0x04034B50;
const ZIP_CD_SIG = 0x02014B50;
const ZIP_EOCD_SIG = 0x06054B50;
const ZIP64_EOCD_SIG = 0x06064B50;
const ZIP64_LOCATOR_SIG = 0x07064B50;
const ZIP_MAX_CD_BYTES = 16 * 1024 * 1024;
const MANIFEST_MAX_BYTES = 1024 * 1024;
const METHOD_STORED = 0;
const METHOD_DEFLATE = 8;
const FOLDER = 'spv3_maps';
const RESOURCE_MAPS = ['bitmaps.map', 'sounds.map', 'loc.map'];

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

// Where one of SPV3's files goes in spv3_maps, or null for a file the game
// does not run (spv3_extractor.c's classify_spv3_entry).
function classify(entryPath, entryName) {
  if (!entryName || !safeRelative(entryPath || '') || !safeRelative(entryName)) return null;
  const full = (entryPath ? `${entryPath}/${entryName}` : entryName).replace(/\\/g, '/');
  const lowerFull = lower(full);
  if (startsWithCi(full, 'maps/') && endsWithCi(entryName, '.yelo')) return entryName;
  if (RESOURCE_MAPS.some((name) => lowerFull === `maps/${name}`)) return entryName;
  if (lower(entryName) === 'cheape.map') return null;
  if (!entryPath && endsWithCi(entryName, '.bik')) return `bink/${entryName}`;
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

// The entry for one of the data folder's files (spv3_extractor.c's
// spv3_zip_cd_find): data/<leaf> or <leaf> first, then any .../data/<leaf>,
// then any .../<leaf>.
function findEntry(entries, leaf) {
  const lowerLeaf = lower(leaf);
  const dataRelative = `data/${lowerLeaf}`;
  for (const entry of entries) {
    const name = lower(entry.name);
    if (name === dataRelative || name === lowerLeaf || name.endsWith(`/${dataRelative}`)) return entry;
  }
  for (const entry of entries) if (lower(entry.name).endsWith(`/${lowerLeaf}`)) return entry;
  return null;
}

// A source of a package's bytes: { file, offset, size, method } (method 0:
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

async function readAll(stream, limit) {
  const reader = stream.getReader();
  const parts = [];
  let length = 0;
  for (;;) {
    const { value, done } = await reader.read();
    if (done) break;
    length += value.length;
    if (length > limit) { reader.cancel().catch(() => {}); throw new Error('A file in the zip is larger than it may be.'); }
    parts.push(value);
  }
  const bytes = new Uint8Array(length);
  let position = 0;
  for (const part of parts) { bytes.set(part, position); position += part.length; }
  return bytes;
}

// Reads a stream a given number of bytes at a time.
class ByteReader {
  constructor(stream) {
    this.reader = stream.getReader();
    this.buffer = new Uint8Array(0);
    this.ended = false;
  }

  async fill(count) {
    while (this.buffer.length < count && !this.ended) {
      const { value, done } = await this.reader.read();
      if (done) { this.ended = true; break; }
      const joined = new Uint8Array(this.buffer.length + value.length);
      joined.set(this.buffer);
      joined.set(value, this.buffer.length);
      this.buffer = joined;
    }
  }

  async exact(count) {
    await this.fill(count);
    if (this.buffer.length < count) throw new Error('A package ends early (is the download complete?).');
    const bytes = this.buffer.subarray(0, count);
    this.buffer = this.buffer.subarray(count);
    return bytes;
  }

  // The next bytes, at most `limit` of them (Infinity: up to the end); an
  // empty array at the end.
  async some(limit) {
    if (!this.buffer.length && !this.ended) await this.fill(1);
    const count = Math.min(this.buffer.length, limit);
    const bytes = this.buffer.subarray(0, count);
    this.buffer = this.buffer.subarray(count);
    return bytes;
  }

  cancel() {
    this.reader.cancel().catch(() => {});
  }
}

// A package's one file as a stream: the package is a zip local file header
// and its data (spv3_extractor.c's spv3_extract_one_entry_from_zip).
async function packageFile(source) {
  const reader = new ByteReader(sourceStream(source));
  const header = await reader.exact(30);
  const headerView = view(header);
  if (headerView.getUint32(0, true) !== ZIP_LOCAL_SIG) {
    reader.cancel();
    throw new Error('A package is not one SPV3 makes.');
  }
  const flags = headerView.getUint16(6, true);
  const method = headerView.getUint16(8, true);
  const crc = headerView.getUint32(14, true);
  const compressedSize = headerView.getUint32(18, true);
  const size = headerView.getUint32(22, true);
  await reader.exact(headerView.getUint16(26, true) + headerView.getUint16(28, true));
  const bounded = (flags & 0x08) === 0 && compressedSize !== 0;
  let left = bounded ? compressedSize : Infinity;
  const data = new ReadableStream({
    async pull(controller) {
      if (left <= 0) { controller.close(); return; }
      const bytes = await reader.some(Math.min(left, 1 << 20));
      if (!bytes.length) { controller.close(); return; }
      left -= bytes.length;
      controller.enqueue(bytes.slice());
    },
    cancel() { reader.cancel(); },
  });
  if (method !== METHOD_STORED && method !== METHOD_DEFLATE) {
    reader.cancel();
    throw new Error('A package is compressed in a way this page cannot read.');
  }
  return {
    stream: method === METHOD_DEFLATE ? inflated(data) : data,
    // (a size or CRC the header does not give is not checked)
    crc: (flags & 0x08) === 0 && crc !== 0 ? crc : null,
    size: (flags & 0x08) === 0 && size !== 0 ? size : null,
  };
}

// ---------- the manifest

function tag(text, name) {
  const empty = new RegExp(`<${name}\\s*/>`);
  if (empty.test(text)) return '';
  const match = new RegExp(`<${name}>([\\s\\S]*?)</${name}>`).exec(text);
  return match ? match[1] : null;
}

// The files the game runs: [{ bin, dest, size }].
function manifestEntries(xml) {
  const files = [];
  const packages = xml.split('<Package>').slice(1);
  for (const body of packages) {
    const end = body.indexOf('</Package>');
    if (end < 0) break;
    const content = body.slice(0, end);
    const entryStart = content.indexOf('<Entry>');
    const entryEnd = content.indexOf('</Entry>');
    if (entryStart < 0 || entryEnd < entryStart) continue;
    const bin = tag(content.slice(0, entryStart), 'Name');
    const entry = content.slice(entryStart, entryEnd);
    const name = tag(entry, 'Name');
    if (!bin || !name) continue;
    const dest = classify(tag(entry, 'Path') || '', name);
    if (!dest || !safeRelative(dest) || !/^[A-Za-z0-9_.-]+$/.test(bin)) continue;
    files.push({ bin, dest, size: Number(tag(entry, 'Size') || 0) });
  }
  return files;
}

async function readManifest(source) {
  // (the manifest is itself raw deflate, inside the zip's own compression)
  const packed = await readAll(sourceStream(source), MANIFEST_MAX_BYTES);
  const xml = await readAll(inflated(new Blob([packed]).stream()), 16 * MANIFEST_MAX_BYTES);
  const files = manifestEntries(latin1(xml));
  if (!files.length) throw new Error('The manifest lists none of the files SPV3 runs: is this SPV3 3.3?');
  return files;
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

// Writes a stream to spv3_maps/<path>, checking its size and CRC; a file
// that fails is removed.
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
    const reader = stream.getReader();
    for (;;) {
      let chunk;
      try {
        chunk = await reader.read();
      } catch (error) {
        // (a deflated file followed by its data descriptor: the inflater
        // complains about the bytes after the end it already gave)
        if (expected.size && position === expected.size) break;
        throw error;
      }
      if (chunk.done) break;
      writeAll(access, chunk.value, position, leaf);
      crc = crc32(crc, chunk.value);
      position += chunk.value.length;
      progress(chunk.value.length);
    }
    access.flush();
    if (expected.size && position !== expected.size) throw new Error(`${leaf} came out ${position} bytes, not ${expected.size}.`);
    if (expected.crc !== null && expected.crc !== undefined && crc !== expected.crc) throw new Error(`${leaf} is damaged (CRC).`);
    ok = true;
  } finally {
    access.close();
    if (!ok) await directory.removeEntry(leaf).catch(() => {});
  }
  return position;
}

async function checkRoom(bytes) {
  if (!navigator.storage.estimate) return;
  const { quota, usage } = await navigator.storage.estimate();
  if (quota && quota - usage < bytes + 64 * 1024 * 1024) {
    throw new Error(`The browser lets this site keep ${Math.floor((quota - usage) / 1e9 * 10) / 10} GB more, ` +
      `and SPV3 needs ${Math.ceil(bytes / 1e9 * 10) / 10} GB more.`);
  }
}

async function writeStamp(root, files, maps) {
  const handle = await root.getFileHandle('spv3_installed.txt', { create: true });
  const access = await handle.createSyncAccessHandle();
  try {
    access.truncate(0);
    writeAll(access, new TextEncoder().encode(`SPV3 extracted=${files} maps=${maps} (web)\n`), 0, 'spv3_installed.txt');
    access.flush();
  } finally {
    access.close();
  }
}

// ---------- the copies

// Extracts the manifest's files from their packages: `packageSource(bin)`
// gives each package's source.
async function extract(files, packageSource) {
  const storage = await navigator.storage.getDirectory();
  const root = await storage.getDirectoryHandle(FOLDER, { create: true });
  const work = [];
  let kept = 0;
  for (const entry of files) {
    if (entry.size && await existingSize(root, entry.dest) === entry.size) kept++;
    else work.push(entry);
  }
  const total = work.reduce((sum, entry) => sum + entry.size, 0);
  await checkRoom(total);
  let done = 0;
  let lastReport = 0;
  for (const entry of work) {
    const source = await packageSource(entry.bin);
    const inner = await packageFile(source);
    await writeFile(root, entry.dest, inner.stream, { size: entry.size || inner.size, crc: inner.crc }, (count) => {
      done += count;
      const now = Date.now();
      if (now - lastReport > 150) {
        lastReport = now;
        postMessage({ type: 'progress', file: entry.dest, done, total });
      }
    });
  }
  const maps = files.filter((entry) => endsWithCi(entry.dest, '.yelo')).length;
  await writeStamp(root, files.length, maps);
  return { files: files.length, bytes: total, kept };
}

async function fromZip(file) {
  const entries = await zipEntries(file);
  const manifest = findEntry(entries, 'manifest.bin');
  if (!manifest) throw new Error('data/manifest.bin is not in this zip: choose the SPV3 3.3 release zip.');
  const files = await readManifest(await entrySource(file, manifest));
  return extract(files, async (bin) => {
    const entry = findEntry(entries, bin);
    if (!entry) throw new Error(`The zip has no ${bin}, which the manifest lists (is the download complete?).`);
    return entrySource(file, entry);
  });
}

// A chosen folder: the installer's data folder (manifest.bin and its
// packages), or an SPV3 already extracted (ui.yelo and its resource maps).
async function fromFolder(chosen) {
  const byPath = new Map();
  for (const file of chosen) byPath.set(lower((file.webkitRelativePath || file.name).replace(/\\/g, '/')), file);
  const leafOf = (path) => path.split('/').pop();
  const manifest = [...byPath.keys()].find((path) => leafOf(path) === 'manifest.bin');
  if (manifest) {
    const dir = manifest.slice(0, manifest.length - 'manifest.bin'.length);
    const files = await readManifest({ file: byPath.get(manifest), offset: 0, size: byPath.get(manifest).size, method: 0 });
    return extract(files, async (bin) => {
      const file = byPath.get(dir + lower(bin));
      if (!file) throw new Error(`The folder has no ${bin}, which the manifest lists.`);
      return { file, offset: 0, size: file.size, method: 0 };
    });
  }
  const ui = [...byPath.keys()].find((path) => leafOf(path) === 'ui.yelo');
  if (!ui) throw new Error('Choose the SPV3 folder with ui.yelo in it (or its maps folder), or the installer\'s data folder.');
  const dir = ui.slice(0, ui.length - 'ui.yelo'.length);
  const copies = [];
  for (const [path, file] of byPath) {
    if (!path.startsWith(dir) || path.slice(dir.length).includes('/')) continue;
    const leaf = leafOf(path);
    if (leaf.endsWith('.yelo') || RESOURCE_MAPS.includes(leaf)) copies.push({ dest: file.name, file });
  }
  for (const name of RESOURCE_MAPS) {
    if (!copies.some((copy) => lower(copy.dest) === name)) throw new Error(`The folder with ui.yelo has no ${name}.`);
  }
  const storage = await navigator.storage.getDirectory();
  const root = await storage.getDirectoryHandle(FOLDER, { create: true });
  const work = [];
  let kept = 0;
  for (const copy of copies) {
    if (await existingSize(root, copy.dest) === copy.file.size) kept++;
    else work.push(copy);
  }
  const total = work.reduce((sum, copy) => sum + copy.file.size, 0);
  await checkRoom(total);
  let done = 0;
  let lastReport = 0;
  for (const copy of work) {
    await writeFile(root, copy.dest, copy.file.stream(), { size: copy.file.size, crc: null }, (count) => {
      done += count;
      const now = Date.now();
      if (now - lastReport > 150) {
        lastReport = now;
        postMessage({ type: 'progress', file: copy.dest, done, total });
      }
    });
  }
  await writeStamp(root, copies.length, copies.filter((copy) => endsWithCi(copy.dest, '.yelo')).length);
  return { files: copies.length, bytes: total, kept };
}

async function remove() {
  const storage = await navigator.storage.getDirectory();
  await storage.removeEntry(FOLDER, { recursive: true }).catch(() => {});
  return { files: 0, bytes: 0, kept: 0 };
}

if (typeof WorkerGlobalScope !== 'undefined') {
  onmessage = async (event) => {
    try {
      const message = event.data;
      const result = message.type === 'zip' ? await fromZip(message.file) :
        message.type === 'folder' ? await fromFolder(message.files) : await remove();
      postMessage({ type: 'done', ...result });
    } catch (error) {
      postMessage({ type: 'error', message: error && error.message ? error.message : String(error) });
    }
  };
}

// (for the tests: port/web/tests)
if (typeof module !== 'undefined') {
  module.exports = { zipEntries, findEntry, entrySource, readManifest, manifestEntries, packageFile, classify, crc32 };
}
