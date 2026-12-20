// SPV3.4's updates from its own list (port/web/site/spv34-update-worker.js),
// against a news.json, a community server and MediaFire played here: the
// list read, what differs found, the zip for another device made, and this
// browser's copy brought up to date.
// node --test "port/web/tests/*.test.js"

'use strict';

const test = require('node:test');
const assert = require('node:assert');
const crypto = require('node:crypto');
const zlib = require('node:zlib');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { execFileSync } = require('node:child_process');

const PACKER = path.join(__dirname, '../../../build/web/site/map-packer.js');
const built = fs.existsSync(PACKER);
if (built) globalThis.createMapPacker = require(PACKER);
const needsPacker = { skip: built ? false : 'no build/web/site/map-packer.js (ninja web)' };

const spv3 = require('../site/spv3-worker.js');
const update = require('../site/spv34-update-worker.js');

const API = 'https://api.test';
const sha = (bytes) => crypto.createHash('sha256').update(bytes).digest('hex');
const bytesOf = (text, times = 40) => Buffer.from(`${text} `.repeat(times));

// a zip of these { name: bytes }, deflated
function zipOf(files) {
  const parts = [];
  const directory = [];
  let offset = 0;
  for (const [name, data] of Object.entries(files)) {
    const packed = zlib.deflateRawSync(data);
    const crc = spv3.crc32(0, data);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034B50, 0);
    local.writeUInt16LE(20, 4);
    local.writeUInt16LE(8, 8);
    local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(packed.length, 18);
    local.writeUInt32LE(data.length, 22);
    local.writeUInt16LE(name.length, 26);
    const entry = Buffer.alloc(46);
    entry.writeUInt32LE(0x02014B50, 0);
    entry.writeUInt16LE(8, 10);
    entry.writeUInt32LE(crc, 16);
    entry.writeUInt32LE(packed.length, 20);
    entry.writeUInt32LE(data.length, 24);
    entry.writeUInt16LE(name.length, 28);
    entry.writeUInt32LE(offset, 42);
    parts.push(local, Buffer.from(name), packed);
    directory.push(entry, Buffer.from(name));
    offset += 30 + name.length + packed.length;
  }
  const central = Buffer.concat(directory);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054B50, 0);
  end.writeUInt16LE(Object.keys(files).length, 8);
  end.writeUInt16LE(Object.keys(files).length, 10);
  end.writeUInt32LE(central.length, 12);
  end.writeUInt32LE(offset, 16);
  return Buffer.concat([...parts, central, end]);
}

// ---------- a release and its update

const OLD = {
  'controls/spv3.4_extras.dll': bytesOf('dll 1'),
  'haloce.exe': bytesOf('exe'),
  'doom.bin': bytesOf('doom'),
  'photo.bin': bytesOf('photo'),
  'chimera/lua/global/init.lua': bytesOf('init.lua'),
  'maps/ui.yelo': bytesOf('ui 1', 300),
  'maps/spv3a10.yelo': bytesOf('a10 1', 300),
  'maps/spv3_lobby_flood.yelo': bytesOf('lobby', 300),
  'maps/bitmaps.map': bytesOf('bitmaps', 300),
  'maps/sounds.map': bytesOf('sounds', 300),
  'maps/loc.map': bytesOf('loc', 300),
};
// (ui.yelo of the same size, a10 of another; a new level; a patched script)
const NEW = {
  ...OLD,
  'maps/ui.yelo': bytesOf('ui 2', 300),
  'maps/spv3a10.yelo': bytesOf('a10 two', 300),
  'maps/spv3a30.yelo': bytesOf('a30', 300),
  'chimera/lua/global/init.lua': bytesOf('init.lua, fixed'),
};

const pick = (files, names) => Object.fromEntries(names.map((name) => [name, files[name]]));
const BASE_NAMES = ['controls/spv3.4_extras.dll', 'haloce.exe', 'doom.bin', 'photo.bin'];
const RESOURCE_NAMES = ['maps/bitmaps.map', 'maps/sounds.map', 'maps/loc.map'];
const MAP_NAMES = ['maps/ui.yelo', 'maps/spv3a10.yelo', 'maps/spv3_lobby_flood.yelo', 'maps/spv3a30.yelo'];

function page(name) {
  return `https://www.mediafire.com/file_premium/${name.length}x${name.replace(/\W/g, '')}/${name}/file`;
}

// news.json as UPDATES.md has it, its packages' bytes served at their
// downloads; the script patched on GitHub, a map in a release's file (which
// a browser may not download)
function world(overrides = {}) {
  const served = new Map();
  const packages = [
    ['SPV3.4_base_2026-12-13.zip', BASE_NAMES, ''],
    ['SPV3.4_resources_2026-12-13.zip', RESOURCE_NAMES, ''],
    ['SPV3.4_maps_2026-12-15.zip', MAP_NAMES, 'SPV3.4 maps/'],
  ].map(([name, names, folder]) => {
    const content = overrides[name] || pick(NEW, names);
    const bytes = zipOf(Object.fromEntries(Object.entries(content).map(([file, data]) => [folder + file, data])));
    served.set(`https://download9.mediafire.com/abc/${name}`, bytes);
    return {
      name, url: page(name), sha256: sha(bytes), size: bytes.length,
      files: names.map((file) => ({ path: file, sha256: sha(NEW[file]), size: NEW[file].length })),
    };
  });
  const patch = 'https://raw.githubusercontent.com/Masterz1337/SPV3.4/main/updates/2026-12-14/chimera/lua/global/init.lua';
  served.set(patch, NEW['chimera/lua/global/init.lua']);
  const news = {
    message: 'New maps', message_link: page('full.zip'), update_notes: 'Notes.',
    files: [
      { path: 'chimera/lua/global/init.lua', sha256: sha(NEW['chimera/lua/global/init.lua']), size: NEW['chimera/lua/global/init.lua'].length, url: patch },
      { path: 'maps/spv3_beach.yelo', sha256: sha(Buffer.from('beach')), size: 5, url: '' },
      { path: 'broken', sha256: 'nope', size: 1 },
    ],
    packages,
  };
  const asked = { resolves: 0, ranges: 0 };
  globalThis.fetch = async (url, options = {}) => {
    url = String(url);
    if (url === update.NEWS_URL) return new Response(JSON.stringify(news));
    if (url.startsWith(`${API}/spv3/resolve?url=`)) {
      asked.resolves++;
      const source = decodeURIComponent(url.slice(`${API}/spv3/resolve?url=`.length));
      const name = source.split('/').slice(-2, -1)[0];
      return Response.json({ data: { url: `https://download9.mediafire.com/abc/${name}` } });
    }
    const bytes = served.get(url);
    if (!bytes) return new Response('', { status: 404 });
    const range = options.headers && options.headers.Range;
    if (!range) return new Response(bytes);
    asked.ranges++;
    const [, from, to] = /bytes=(\d+)-(\d+)/.exec(range).map(Number);
    return new Response(bytes.subarray(from, to + 1), { status: 206, headers: { 'Content-Range': `bytes ${from}-${to}/${bytes.length}` } });
  };
  return { news, served, asked };
}

// a zip's files, unpacked: { name: bytes }
async function unzip(blob) {
  const files = {};
  for (const entry of await spv3.zipEntries(blob)) {
    const source = await spv3.entrySource(blob, entry);
    const data = Buffer.from(await blob.slice(source.offset, source.offset + source.size).arrayBuffer());
    files[entry.name] = source.method === 8 ? zlib.inflateRawSync(data) : data;
    assert.strictEqual(spv3.crc32(0, files[entry.name]), entry.crc, entry.name);
  }
  return files;
}

// ---------- the list

test("the list: what the game reads, where it is named first, and how it comes", () => {
  const { news } = world();
  const checked = update.checkedNews(news);
  assert.strictEqual(checked.files.length, 2, 'the entry without a SHA-256 is left out');
  const wanted = update.wantedFiles(checked);
  assert.deepStrictEqual([...wanted.keys()].sort(), ['bitmaps.map', 'doom.bin', 'loc.map', 'lua/scripts/global/init.lua',
    'photo.bin', 'sounds.map', 'spv3_beach.yelo', 'spv3_lobby_flood.yelo', 'spv3a10.yelo', 'spv3a30.yelo', 'ui.yelo']);
  assert.deepStrictEqual(wanted.get('lua/scripts/global/init.lua').from.kind, 'file');
  assert.strictEqual(wanted.get('spv3_beach.yelo').from.kind, 'manual');
  assert.strictEqual(wanted.get('ui.yelo').from.kind, 'package');
  assert.strictEqual(update.newsDate(checked), '2026-12-15');
});

test('a zip of more than 4 GB: zip64 offsets and end, as readers take them', async () => {
  const files = ['a.bin', 'b.bin', 'c.bin'].map((name, index) => {
    const data = bytesOf(name, 30 + index);
    return { name: `spv34_maps/${name}`, method: 0, crc: spv3.crc32(0, data), compressedSize: data.length, size: data.length, data: new Blob([data]) };
  });
  const blob = update.zipBlob(files, 100);
  const entries = await spv3.zipEntries(blob);
  assert.deepStrictEqual(entries.map((entry) => entry.name), files.map((file) => file.name));
  const unzipped = await unzip(blob);
  assert.strictEqual(unzipped['spv34_maps/c.bin'].toString(), bytesOf('c.bin', 32).toString());
  // (and as Python's zipfile does, which reads the zip64 records)
  const where = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'spv34-')), 'a.zip');
  fs.writeFileSync(where, Buffer.from(await blob.arrayBuffer()));
  const listed = execFileSync('python3', ['-I', '-c', 'import sys,zipfile;z=zipfile.ZipFile(sys.argv[1]);' +
    'print(z.testzip());print(sorted((i.filename,i.header_offset) for i in z.infolist()))', where]).toString();
  assert.match(listed, /^None\n/);
  assert.match(listed, /'spv34_maps\/c\.bin', 458\)/);
});

// ---------- the zip for another device

test("another device's zip: the base zip's own files kept, the rest downloaded and checked", needsPacker, async () => {
  const { asked } = world();
  // (SPV3.4's base zip as released, in a folder: the menus' map of before)
  const base = new Blob([zipOf(Object.fromEntries(Object.entries(pick(OLD, [...BASE_NAMES, 'chimera/lua/global/init.lua', 'maps/ui.yelo']))
    .map(([name, data]) => [`SPV3.4/${name}`, data])))]);
  const progress = [];
  const result = await update.build({ zip: base, api: API }, (data) => progress.push(data));
  assert.deepStrictEqual(result.changes.map((change) => `${change.state} ${change.dest}`).sort(), [
    'changed lua/scripts/global/init.lua', 'changed ui.yelo', 'new bitmaps.map', 'new loc.map', 'new sounds.map',
    'new spv3_lobby_flood.yelo', 'new spv3a10.yelo', 'new spv3a30.yelo']);
  assert.deepStrictEqual(result.manual.map((file) => file.dest), ['spv3_beach.yelo']);
  const made = await unzip(result.blob);
  assert.deepStrictEqual(Object.keys(made).sort(), ['bitmaps.map', 'doom.bin', 'loc.map', 'lua/scripts/global/init.lua',
    'photo.bin', 'sounds.map', 'spv34_files.json', 'spv34_installed.txt', 'spv3_lobby_flood.yelo', 'spv3a10.yelo', 'spv3a30.yelo',
    'ui.yelo'].map((name) => `spv34_maps/${name}`).sort());
  // (the record the game's own check reads: each file known to be the list's)
  const record = JSON.parse(made['spv34_maps/spv34_files.json'].toString()).files;
  assert.strictEqual(record['ui.yelo'].sha256, sha(NEW['maps/ui.yelo']));
  assert.strictEqual(record['doom.bin'].sha256, sha(OLD['doom.bin']));
  assert.strictEqual(record['spv3a30.yelo'].size, NEW['maps/spv3a30.yelo'].length);
  assert.deepStrictEqual(made['spv34_maps/ui.yelo'], NEW['maps/ui.yelo']);
  assert.deepStrictEqual(made['spv34_maps/lua/scripts/global/init.lua'], NEW['chimera/lua/global/init.lua']);
  assert.deepStrictEqual(made['spv34_maps/doom.bin'], OLD['doom.bin']);
  assert.match(made['spv34_maps/spv34_installed.txt'].toString(), /^SPV3\.4 extracted=10 maps=3 \(web update 2026-12-15\)\n$/);
  assert.strictEqual(result.name, 'spv34_maps_2026-12-15.zip');
  // (three packages read: the base's directory alone, to tell its files of the
  // same size by their CRC; the others' files downloaded in ranges)
  assert.strictEqual(asked.resolves, 3);
  assert.ok(progress.some((data) => data.type === 'progress' && data.verb === 'Downloading'));
});

test('a download that is not the list\'s file is refused', needsPacker, async () => {
  world({ 'SPV3.4_maps_2026-12-15.zip': { ...pick(NEW, MAP_NAMES), 'maps/spv3a30.yelo': bytesOf('a3X', 300) } });
  const base = new Blob([zipOf(pick(OLD, BASE_NAMES))]);
  await assert.rejects(update.build({ zip: base, api: API }, () => {}), /spv3a30\.yelo .*SHA-256 differs/);
});

test("a zip that is not SPV3.4's is refused", async () => {
  world();
  await assert.rejects(update.build({ zip: new Blob([zipOf({ 'maps/ui.yelo': OLD['maps/ui.yelo'] })]), api: API }, () => {}),
    /not SPV3\.4's/);
});

// ---------- this browser's copy

class MemoryFile {
  constructor(name) { this.kind = 'file'; this.name = name; this.bytes = Buffer.alloc(0); }
  async getFile() { const file = new Blob([this.bytes]); file.name = this.name; return file; }
  async createWritable() {
    const parts = [];
    return {
      write: async (bytes) => { parts.push(Buffer.from(typeof bytes === 'string' ? bytes : bytes)); },
      close: async () => { this.bytes = Buffer.concat(parts); },
      abort: async () => {},
    };
  }
}

class MemoryFolder {
  constructor(name) { this.kind = 'directory'; this.name = name; this.children = new Map(); }
  async get(name, create, Kind) {
    if (!this.children.has(name)) {
      if (!create) throw new Error('NotFoundError');
      this.children.set(name, new Kind(name));
    }
    return this.children.get(name);
  }
  getDirectoryHandle(name, options) { return this.get(name, options && options.create, MemoryFolder); }
  getFileHandle(name, options) { return this.get(name, options && options.create, MemoryFile); }
  async removeEntry(name) { if (!this.children.delete(name)) throw new Error('NotFoundError'); }
  async* entries() { yield* this.children.entries(); }
}

test("this browser's copy: the files that changed downloaded and packed, the record's hashes learned", needsPacker, async () => {
  const { asked } = world();
  const storage = new MemoryFolder('');
  Object.defineProperty(globalThis.navigator, 'storage', {
    configurable: true,
    value: { getDirectory: async () => storage, estimate: async () => ({ quota: 1e12, usage: 0 }) },
  });
  try {
    // (an install of before, from the full zip, its record without hashes as
    // an older page wrote it)
    const root = await storage.getDirectoryHandle('spv34_maps', { create: true });
    const full = new Blob([zipOf(pick(OLD, Object.keys(OLD)))]);
    await spv3.copyJobs(root, await spv3.zipJobs(full), {});
    const record = await spv3.readRecord(root);
    for (const entry of Object.values(record)) delete entry.sha256;
    await spv3.writeRecord(root, record);

    const quick = await update.answer({ type: 'check', mode: 'browser', quick: true, api: API }, () => {});
    assert.deepStrictEqual(quick.changes.map((change) => change.dest).sort(), ['lua/scripts/global/init.lua', 'spv3a10.yelo', 'spv3a30.yelo']);
    assert.ok(quick.unsure > 0, 'ui.yelo, of the same size, is not known yet');
    assert.strictEqual(asked.resolves, 0, 'a quick look downloads nothing but the list');

    const done = await update.updateBrowser({ api: API }, () => {});
    assert.strictEqual(done.updated, 4);
    const after = await spv3.readRecord(root);
    for (const [dest, name] of [['ui.yelo', 'maps/ui.yelo'], ['spv3a10.yelo', 'maps/spv3a10.yelo'], ['spv3a30.yelo', 'maps/spv3a30.yelo'],
      ['doom.bin', 'doom.bin'], ['lua/scripts/global/init.lua', 'chimera/lua/global/init.lua']]) {
      assert.strictEqual(after[dest].sha256, sha(NEW[name]), dest);
      assert.strictEqual(after[dest].crc, spv3.crc32(0, NEW[name]), dest);
    }
    // (packed as the rest, and read back as the list has it)
    const a30 = await spv3.fileAt(root, 'spv3a30.yelo');
    assert.strictEqual(Buffer.from(await a30.slice(0, 4).arrayBuffer()).readUInt32LE(0), 0xFD2FB528);
    assert.strictEqual(await spv3.hashStored(a30), sha(NEW['maps/spv3a30.yelo']));
    assert.match(await (await spv3.fileAt(root, 'spv34_installed.txt')).text(), /^SPV3\.4 extracted=10 maps=3 \(web, packed\)\n$/);

    const again = await update.answer({ type: 'check', mode: 'browser', api: API }, () => {});
    assert.deepStrictEqual([again.changes.length, again.unsure], [0, 0]);
  } finally {
    delete globalThis.navigator.storage;
  }
});

// ---------- the other sources: a spv34_maps made before, a folder, this browser

// a file the player chose to save to, written at positions as
// FileSystemWritableFileStream's write({ type: 'write', position, data })
function savedFile() {
  const file = { bytes: Buffer.alloc(0) };
  file.handle = {
    createWritable: async () => {
      let bytes = Buffer.alloc(0);
      return {
        write: async ({ position, data }) => {
          const chunk = Buffer.from(data);
          if (bytes.length < position + chunk.length) bytes = Buffer.concat([bytes, Buffer.alloc(position + chunk.length - bytes.length)]);
          chunk.copy(bytes, position);
        },
        truncate: async (size) => { bytes = bytes.subarray(0, size); },
        close: async () => { file.bytes = bytes; },
        abort: async () => {},
      };
    },
  };
  return file;
}

// this browser's copy of OLD (its maps packed), in a fresh storage
async function browserOfOld() {
  const storage = new MemoryFolder('');
  Object.defineProperty(globalThis.navigator, 'storage', {
    configurable: true,
    value: { getDirectory: async () => storage, estimate: async () => ({ quota: 1e12, usage: 0 }) },
  });
  const root = await storage.getDirectoryHandle('spv34_maps', { create: true });
  await spv3.copyJobs(root, await spv3.zipJobs(new Blob([zipOf(pick(OLD, Object.keys(OLD)))])), {});
  return root;
}

const OLD_DESTS = ['controls/spv3.4_extras.dll', 'doom.bin', 'photo.bin', 'lua/scripts/global/init.lua', 'ui.yelo',
  'spv3a10.yelo', 'spv3_lobby_flood.yelo', 'bitmaps.map', 'sounds.map', 'loc.map'];
const OLD_NAME = { 'lua/scripts/global/init.lua': 'chimera/lua/global/init.lua', 'doom.bin': 'doom.bin', 'photo.bin': 'photo.bin' };
const oldBytes = (dest) => OLD[OLD_NAME[dest] || `maps/${dest}`];

test("a spv34_maps zip made before, its maps packed: checked, and unpacked into the zip", needsPacker, async () => {
  world();
  try {
    const root = await browserOfOld();
    // (a console's zip of this browser's files: stored as they are, packed)
    const files = [];
    for (const [dest, entry] of Object.entries(await spv3.readRecord(root))) {
      const file = await spv3.fileAt(root, dest);
      const data = Buffer.from(await file.arrayBuffer());
      files.push({ name: `spv34_maps/${dest}`, method: 0, crc: spv3.crc32(0, data), compressedSize: data.length, size: data.length, data: file });
      if (spv3.isMap(dest)) assert.strictEqual(data.readUInt32LE(0), 0xFD2FB528, dest);
      assert.ok(entry);
    }
    // (a .ini of the release's settings, as a spv34_maps keeps it)
    const ini = Buffer.from('[extras]');
    files.push({ name: 'spv34_maps/controls/spv3.4_extras.ini', method: 0, crc: spv3.crc32(0, ini), compressedSize: ini.length, size: ini.length, data: new Blob([ini]) });
    const made = update.zipBlob(files);
    delete globalThis.navigator.storage;

    const plan = await update.answer({ type: 'check', source: { kind: 'zip', file: made }, api: API }, () => {});
    assert.deepStrictEqual(plan.changes.map((change) => `${change.state} ${change.dest}`).sort(), [
      'changed lua/scripts/global/init.lua', 'changed spv3a10.yelo', 'changed ui.yelo', 'new spv3a30.yelo']);

    // (as it is: the packed maps unpacked, nothing downloaded)
    const kept = await update.build({ source: { kind: 'zip', file: made }, update: false, api: API }, () => {});
    assert.strictEqual(kept.name, 'spv34_maps.zip');
    const keptFiles = await unzip(kept.blob);
    assert.deepStrictEqual(keptFiles['spv34_maps/spv3a10.yelo'], OLD['maps/spv3a10.yelo']);
    assert.deepStrictEqual(keptFiles['spv34_maps/bitmaps.map'], OLD['maps/bitmaps.map']);
    assert.match(keptFiles['spv34_maps/spv34_installed.txt'].toString(), /\(web copy\)/);

    // (updated, written to a file as it goes)
    const saved = savedFile();
    const result = await update.build({ source: { kind: 'zip', file: made }, handle: saved.handle, api: API }, () => {});
    assert.ok(result.saved);
    const zip = new Blob([saved.bytes]);
    const out = await unzip(zip);
    assert.deepStrictEqual(out['spv34_maps/spv3a10.yelo'], NEW['maps/spv3a10.yelo']);
    assert.deepStrictEqual(out['spv34_maps/spv3a30.yelo'], NEW['maps/spv3a30.yelo']);
    assert.deepStrictEqual(out['spv34_maps/sounds.map'], OLD['maps/sounds.map']);
    const where = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'spv34-')), 'b.zip');
    fs.writeFileSync(where, saved.bytes);
    assert.match(execFileSync('python3', ['-I', '-c', 'import sys,zipfile;print(zipfile.ZipFile(sys.argv[1]).testzip())', where]).toString(), /^None\n/);
  } finally {
    delete globalThis.navigator.storage;
  }
});

test('a spv34_maps folder (plain): the CRCs worked out as it is written', needsPacker, async () => {
  world();
  const files = OLD_DESTS.filter((dest) => dest !== 'controls/spv3.4_extras.dll').map((dest) => {
    const file = new Blob([oldBytes(dest)]);
    file.webkitRelativePath = `spv34_maps/${dest}`;
    return file;
  });
  const ini = new Blob(['[extras]']);
  ini.webkitRelativePath = 'spv34_maps/controls/spv3.4_extras.ini';
  files.push(ini);
  const saved = savedFile();
  await update.build({ source: { kind: 'folder', files }, update: false, handle: saved.handle, api: API }, () => {});
  const out = await unzip(new Blob([saved.bytes]));
  assert.deepStrictEqual(out['spv34_maps/ui.yelo'], OLD['maps/ui.yelo']);
  assert.deepStrictEqual(out['spv34_maps/lua/scripts/global/init.lua'], OLD['chimera/lua/global/init.lua']);
  await assert.rejects(update.answer({ type: 'check', source: { kind: 'folder', files: files.slice(0, 1) }, api: API }, () => {}),
    /SPV3\.4/);
  // (a folder of maps that are not 3.4's, its settings not there)
  const older = files.filter((file) => !/lobby_flood|extras/.test(file.webkitRelativePath));
  await assert.rejects(update.answer({ type: 'check', source: { kind: 'folder', files: older }, api: API }, () => {}),
    /not SPV3\.4's/);
});

test("this browser's copy as the source: a zip of it, its maps unpacked", needsPacker, async () => {
  world();
  try {
    await browserOfOld();
    const result = await update.build({ source: { kind: 'browser' }, api: API }, () => {});
    const out = await unzip(result.blob);
    assert.deepStrictEqual(out['spv34_maps/spv3a10.yelo'], NEW['maps/spv3a10.yelo']);
    assert.deepStrictEqual(out['spv34_maps/spv3_lobby_flood.yelo'], OLD['maps/spv3_lobby_flood.yelo']);
    assert.strictEqual(result.name, 'spv34_maps_2026-12-15.zip');
  } finally {
    delete globalThis.navigator.storage;
  }
});

test('a zip written to a file past 4 GB: zip64, as one in memory', needsPacker, async () => {
  const files = ['a.bin', 'b.bin', 'c.bin'].map((name, index) => {
    const data = bytesOf(name, 30 + index);
    return { name: `spv34_maps/${name}`, method: 0, crc: index === 1 ? null : spv3.crc32(0, data), compressedSize: data.length, size: data.length, data: new Blob([data]) };
  });
  const saved = savedFile();
  const writable = await saved.handle.createWritable();
  await update.writeZip(writable, files, () => {}, 100);
  await writable.close();
  const entries = await spv3.zipEntries(new Blob([saved.bytes]));
  assert.ok(entries.length === 3 && entries[2].localOffset > 100, 'the last past the limit: zip64');
  const out = await unzip(new Blob([saved.bytes]));
  assert.deepStrictEqual(out['spv34_maps/b.bin'], bytesOf('b.bin', 31));
  const where = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'spv34-')), 'c.zip');
  fs.writeFileSync(where, saved.bytes);
  assert.match(execFileSync('python3', ['-I', '-c', 'import sys,zipfile;print(zipfile.ZipFile(sys.argv[1]).testzip())', where]).toString(), /^None\n/);
});
