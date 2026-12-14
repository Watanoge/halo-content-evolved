// The SPV3 importer (port/web/site/spv3-worker.js) on a release zip made
// here as SPV3.4's is: the mod's folder, its files deflated or stored.
// node --test "port/web/tests/*.test.js"

'use strict';

const test = require('node:test');
const assert = require('node:assert');
const zlib = require('node:zlib');
const fs = require('node:fs');
const path = require('node:path');
const spv3 = require('../site/spv3-worker.js');

// the packer `ninja web` builds (port/web/packer), without which the copies
// are not tested
const PACKER = path.join(__dirname, '../../../build/web/site/map-packer.js');
const built = fs.existsSync(PACKER);
if (built) globalThis.createMapPacker = require(PACKER);
const needsPacker = { skip: built ? false : 'no build/web/site/map-packer.js (ninja web)' };

function localHeader(name, method, crc, compressed, size) {
  const header = Buffer.alloc(30);
  header.writeUInt32LE(0x04034B50, 0);
  header.writeUInt16LE(20, 4);
  header.writeUInt16LE(method, 8);
  header.writeUInt32LE(crc, 14);
  header.writeUInt32LE(compressed, 18);
  header.writeUInt32LE(size, 22);
  header.writeUInt16LE(name.length, 26);
  return Buffer.concat([header, Buffer.from(name)]);
}

// a zip of these { name: bytes }, deflated, with its central directory
function zipOf(files) {
  const parts = [];
  const directory = [];
  let offset = 0;
  for (const [name, data] of Object.entries(files)) {
    const packed = zlib.deflateRawSync(data);
    const local = Buffer.concat([localHeader(name, 8, spv3.crc32(0, data), packed.length, data.length), packed]);
    const entry = Buffer.alloc(46);
    entry.writeUInt32LE(0x02014B50, 0);
    entry.writeUInt16LE(8, 10);
    entry.writeUInt32LE(spv3.crc32(0, data), 16);
    entry.writeUInt32LE(packed.length, 20);
    entry.writeUInt32LE(data.length, 24);
    entry.writeUInt16LE(name.length, 28);
    entry.writeUInt32LE(offset, 42);
    directory.push(entry, Buffer.from(name));
    parts.push(local);
    offset += local.length;
  }
  const central = Buffer.concat(directory);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054B50, 0);
  end.writeUInt16LE(Object.keys(files).length, 8);
  end.writeUInt16LE(Object.keys(files).length, 10);
  end.writeUInt32LE(central.length, 12);
  end.writeUInt32LE(offset, 16);
  return new Blob([Buffer.concat([...parts, central, end])]);
}

// SPV3.4's release, small: what the game reads, and some of what it does not
function release() {
  const files = {};
  for (const name of ['maps/ui.yelo', 'maps/spv3a10.yelo', 'maps/spv3_lobby_flood.yelo', 'maps/bitmaps.map',
    'maps/sounds.map', 'maps/loc.map', 'maps/data_files/-loc.map', 'doom.bin', 'photo.bin', 'attract.bik', 'haloce.exe',
    'profile/savegame.bin', 'chimera/lua/global/init.lua', 'controls/QTypePro-CondBook.ttf', 'controls/chimera.dll',
    'controls/spv3.4_extras.ini']) {
    files[`SPV3.4 12-07-26/${name}`] = Buffer.from(`${name} `.repeat(50));
  }
  return files;
}
const RELEASE_DESTS = ['ui.yelo', 'spv3a10.yelo', 'spv3_lobby_flood.yelo', 'bitmaps.map', 'sounds.map', 'loc.map',
  'doom.bin', 'photo.bin', 'lua/scripts/global/init.lua', 'controls/QTypePro-CondBook.ttf', 'controls/spv3.4_extras.ini'];

// a chosen folder's File objects
function folderOf(files) {
  return Object.entries(files).map(([path, data]) => {
    const file = new Blob([data]);
    file.name = path.split('/').pop();
    file.webkitRelativePath = path;
    return file;
  });
}

test('the files the game runs go where spv3_extractor.c puts them', () => {
  assert.strictEqual(spv3.classify('maps', 'ui.yelo'), 'ui.yelo');
  assert.strictEqual(spv3.classify('maps', 'bitmaps.map'), 'bitmaps.map');
  assert.strictEqual(spv3.classify('maps/data_files', '-loc.map'), null);
  assert.strictEqual(spv3.classify('maps', 'CheApe.map'), null);
  assert.strictEqual(spv3.classify('', 'intro.bik'), null);
  assert.strictEqual(spv3.classify('', 'doom.bin'), 'doom.bin');
  assert.strictEqual(spv3.classify('controls/spv3_hires', 'counter_number_schematics.shb'),
    'controls/spv3_hires/counter_number_schematics.shb');
  assert.strictEqual(spv3.classify('controls', 'chimera.dll'), null);
  assert.strictEqual(spv3.classify('chimera/lua/global', 'a.lua'), 'lua/scripts/global/a.lua');
  assert.strictEqual(spv3.classify('lua/CMT', 'weapons.lua'), 'lua/CMT/weapons.lua');
  assert.strictEqual(spv3.classify('lua/DEPRECATED/x', 'a.lua'), null);
  assert.strictEqual(spv3.classify('maps/../..', 'ui.yelo'), null);
  assert.strictEqual(spv3.classify('', 'readme.txt'), null);
});

test('a release zip: its files found, extracted and checked', async () => {
  const files = release();
  const jobs = await spv3.zipJobs(zipOf(files));
  assert.deepStrictEqual(jobs.map((job) => job.dest), RELEASE_DESTS);
  const data = files['SPV3.4 12-07-26/maps/ui.yelo'];
  assert.strictEqual(jobs[0].size, data.length);
  assert.strictEqual(jobs[0].crc, spv3.crc32(0, data));
});

test('the release with no folder around it', async () => {
  const bare = Object.fromEntries(Object.entries(release()).map(([name, data]) => [name.slice(name.indexOf('/') + 1), data]));
  assert.deepStrictEqual((await spv3.zipJobs(zipOf(bare))).map((job) => job.dest), RELEASE_DESTS);
});

test('an older SPV3, and a zip short of a shared map, are refused', async () => {
  const older = release();
  delete older['SPV3.4 12-07-26/maps/spv3_lobby_flood.yelo'];
  await assert.rejects(spv3.zipJobs(zipOf(older)), /SPV3\.4/);
  const short = release();
  delete short['SPV3.4 12-07-26/maps/sounds.map'];
  await assert.rejects(spv3.zipJobs(zipOf(short)), /sounds\.map/);
  await assert.rejects(spv3.zipJobs(zipOf({ 'data/manifest.bin': Buffer.from('x') })), /ui\.yelo/);
});

test('a folder: the release unpacked, its maps folder, or a spv34_maps', async () => {
  assert.deepStrictEqual((await spv3.folderJobs(folderOf(release()))).map((job) => job.dest), RELEASE_DESTS);
  const maps = Object.fromEntries(Object.entries(release()).filter(([name]) => name.includes('/maps/'))
    .map(([name, data]) => [name.slice(name.indexOf('/') + 1), data]));
  assert.deepStrictEqual((await spv3.folderJobs(folderOf(maps))).map((job) => job.dest), RELEASE_DESTS.slice(0, 6));
  const installed = Object.fromEntries(RELEASE_DESTS.map((dest) => [`spv34_maps/${dest}`, Buffer.from(dest)]));
  assert.deepStrictEqual((await spv3.folderJobs(folderOf(installed))).map((job) => job.dest), RELEASE_DESTS);
});

test('short of room: the menus and shared maps, then levels in campaign order', () => {
  const job = (dest, room) => ({ dest, size: room * 3, room });
  const work = [job('bitmaps.map', 20), job('ui.yelo', 5), job('spv3c10.yelo', 4), job('spv3a10.yelo', 4),
    job('spv3_lumoria_a.yelo', 4), job('spv3a05.yelo', 4)];
  assert.deepStrictEqual(spv3.planRoom(work, 100).leftOut, []);
  const plan = spv3.planRoom(work, 34);
  assert.deepStrictEqual(plan.chosen.map((entry) => entry.dest), ['bitmaps.map', 'ui.yelo', 'spv3a05.yelo', 'spv3a10.yelo']);
  assert.deepStrictEqual(plan.leftOut, ['spv3c10', 'spv3_lumoria_a']);
  assert.strictEqual(plan.coreSize, 25);
});

// ---------- the copies, into folders in memory

class MemoryFile {
  constructor(name) { this.kind = 'file'; this.name = name; this.bytes = Buffer.alloc(0); this.writes = 0; }
  async getFile() { const file = new Blob([this.bytes]); file.name = this.name; return file; }
  async createWritable() {
    const parts = [];
    return {
      write: async (bytes) => { parts.push(Buffer.from(bytes)); },
      close: async () => { this.bytes = Buffer.concat(parts); this.writes++; },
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
  // every file's path and bytes
  files(prefix = '') {
    return [...this.children.values()].flatMap((child) => child.kind === 'file' ?
      [[prefix + child.name, child]] : child.files(`${prefix}${child.name}/`));
  }
}

// a release whose maps take more than one of the packer's frames
function largeRelease() {
  const files = release();
  const noise = Buffer.alloc(2.5 * 1024 * 1024);
  for (let index = 0; index < noise.length; index++) noise[index] = (index * index) >> 7;
  files['SPV3.4 12-07-26/maps/bitmaps.map'] = noise;
  return files;
}

const bytesOf = (folder) => Object.fromEntries(folder.files().map(([name, file]) => [name, file.bytes]));
const isZstd = (bytes) => bytes.readUInt32LE(0) === 0xFD2FB528;

test('a copy: the maps packed, the rest as it is, and nothing done twice', needsPacker, async () => {
  const root = new MemoryFolder('spv34_maps');
  const zip = zipOf(largeRelease());
  const result = await spv3.copyJobs(root, await spv3.zipJobs(zip), {});
  assert.deepStrictEqual([result.files, result.kept, result.leftOut], [RELEASE_DESTS.length, 0, []]);
  const made = bytesOf(root);
  assert.deepStrictEqual(Object.keys(made).sort(), [...RELEASE_DESTS, 'spv34_files.json', 'spv34_installed.txt'].sort());
  for (const name of RELEASE_DESTS) assert.strictEqual(isZstd(made[name]), /\.(map|yelo)$/.test(name), name);
  // the seekable format's footer: 3 frames, each with its checksum
  const footer = made['bitmaps.map'].subarray(-9);
  assert.deepStrictEqual([footer.readUInt32LE(0), footer[4], footer.readUInt32LE(5)], [3, 0x80, 0x8F92EAB1]);
  const record = JSON.parse(made['spv34_files.json']).files['bitmaps.map'];
  assert.strictEqual(record.stored, made['bitmaps.map'].length);
  assert.strictEqual(record.storedCrc, spv3.crc32(0, made['bitmaps.map']));
  assert.match(made['spv34_installed.txt'].toString(), /^SPV3\.4 extracted=11 maps=2 \(web, packed\)\n$/);

  // again: all kept; with one cut short and one another release's, those two
  assert.strictEqual((await spv3.copyJobs(root, await spv3.zipJobs(zip), {})).kept, RELEASE_DESTS.length);
  const ui = await root.getFileHandle('ui.yelo');
  ui.bytes = ui.bytes.subarray(0, 10);
  const newer = largeRelease();
  newer['SPV3.4 12-07-26/maps/spv3a10.yelo'] = Buffer.from('MAPS/spv3a10.yelo '.repeat(50));
  const again = await spv3.copyJobs(root, await spv3.zipJobs(zipOf(newer)), {});
  assert.strictEqual(again.kept, RELEASE_DESTS.length - 2);
  assert.deepStrictEqual(bytesOf(root)['ui.yelo'], made['ui.yelo']);
});

test('a damaged file is refused, and what finished before it is kept', needsPacker, async () => {
  const root = new MemoryFolder('spv34_maps');
  const jobs = await spv3.zipJobs(zipOf(release()));
  jobs[2].crc ^= 1;
  await assert.rejects(spv3.copyJobs(root, jobs, {}), /spv3_lobby_flood\.yelo is damaged/);
  assert.deepStrictEqual(root.files().map(([name]) => name).sort(), ['spv34_files.json', 'spv3a10.yelo', 'ui.yelo']);
  jobs[2].crc ^= 1;
  assert.strictEqual((await spv3.copyJobs(root, jobs, {})).kept, 2);
});

test('short of room: asked first, then the levels that fit, the others later', needsPacker, async () => {
  const root = new MemoryFolder('spv34_maps');
  const jobs = (await spv3.zipJobs(zipOf(release()))).map((job) => ({ ...job, room: 10 }));
  await assert.rejects(spv3.copyJobs(root, jobs, { room: 100 }), (error) => {
    assert.deepStrictEqual(error.room, { room: 100, needed: 110, fits: ['spv3a10'], leftOut: ['spv3_lobby_flood'] });
    return true;
  });
  assert.deepStrictEqual(root.files(), []);
  assert.deepStrictEqual((await spv3.copyJobs(root, jobs, { room: 100, fit: true })).leftOut, ['spv3_lobby_flood']);
  assert.match(bytesOf(root)['spv34_installed.txt'].toString(), /left_out=spv3_lobby_flood\n/);
  const rest = await spv3.copyJobs(root, jobs, { room: 1000 });
  assert.deepStrictEqual([rest.kept, rest.leftOut], [10, []]);
});

test('a console\'s card: the files already here copied as they are, where its game is', needsPacker, async () => {
  const here = new MemoryFolder('spv34_maps');
  await spv3.copyJobs(here, await spv3.zipJobs(zipOf(largeRelease())), {});
  const card = new MemoryFolder('SDCARD');
  await (await card.getDirectoryHandle('Switch', { create: true })).getDirectoryHandle('Halo', { create: true });
  const { root, where } = await spv3.consoleFolder(card);
  assert.strictEqual(where, 'SDCARD/Switch/Halo/spv34_maps');
  await spv3.copyJobs(root, await spv3.storedJobs(here), {});
  const source = bytesOf(here);
  const copied = bytesOf(root);
  for (const name of RELEASE_DESTS) assert.deepStrictEqual(copied[name], source[name], name);
  assert.deepStrictEqual(JSON.parse(copied['spv34_files.json']), JSON.parse(source['spv34_files.json']));
  // the game's own folder, a card without the game yet, and a spv34_maps
  assert.strictEqual((await spv3.consoleFolder(new MemoryFolder('halo'))).where, 'halo/spv34_maps');
  const fresh = new MemoryFolder('SD');
  await fresh.getDirectoryHandle('switch', { create: true });
  assert.strictEqual((await spv3.consoleFolder(fresh)).where, 'SD/switch/halo/spv34_maps');
  assert.strictEqual((await spv3.consoleFolder(here)).root, here);
  // a spv34_maps from a console added to a browser: not packed again
  const back = new MemoryFolder('spv34_maps');
  await spv3.copyJobs(back, await spv3.folderJobs(folderOf(Object.fromEntries(
    RELEASE_DESTS.map((name) => [`spv34_maps/${name}`, source[name]])))), {});
  assert.deepStrictEqual(bytesOf(back)['bitmaps.map'], source['bitmaps.map']);
});

test('zips for a console: the stored files, shared among zips under the limit', needsPacker, async () => {
  const here = new MemoryFolder('spv34_maps');
  await spv3.copyJobs(here, await spv3.zipJobs(zipOf(largeRelease())), {});
  const source = bytesOf(here);
  const limit = source['bitmaps.map'].length + 100;
  const zips = spv3.zipParts(await spv3.storedJobs(here), source['spv34_installed.txt'].toString(), limit);
  assert.ok(zips.length >= 2);
  assert.match(zips[0].name, /^spv34_maps_1_of_\d\.zip$/);
  const found = {};
  for (const { blob } of zips) {
    for (const entry of await spv3.zipEntries(blob)) {
      const at = await spv3.entrySource(blob, entry);
      const bytes = Buffer.from(await blob.slice(at.offset, at.offset + at.size).arrayBuffer());
      assert.strictEqual(entry.crc, spv3.crc32(0, bytes), entry.name);
      found[entry.name] = bytes;
    }
  }
  for (const name of [...RELEASE_DESTS, 'spv34_installed.txt']) {
    assert.deepStrictEqual(found[`spv34_maps/${name}`], source[name], name);
  }
});
