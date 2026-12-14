// The SPV3 importer (port/web/site/spv3-worker.js) on a release zip made
// here as SPV3.4's is: the mod's folder, its files deflated or stored.
// node --test "port/web/tests/*.test.js"

'use strict';

const test = require('node:test');
const assert = require('node:assert');
const zlib = require('node:zlib');
const spv3 = require('../site/spv3-worker.js');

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

const listed = { sink: async (jobs) => jobs };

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
  const jobs = await spv3.fromZip(zipOf(files), listed);
  assert.deepStrictEqual(jobs.map((job) => job.dest), RELEASE_DESTS);
  const opened = await jobs[0].open();
  const bytes = Buffer.from(await new Response(opened.stream).arrayBuffer());
  assert.deepStrictEqual(bytes, files['SPV3.4 12-07-26/maps/ui.yelo']);
  assert.strictEqual(spv3.crc32(0, bytes), opened.crc);
  assert.strictEqual(jobs[0].size, bytes.length);
});

test('the release with no folder around it', async () => {
  const bare = Object.fromEntries(Object.entries(release()).map(([name, data]) => [name.slice(name.indexOf('/') + 1), data]));
  assert.deepStrictEqual((await spv3.fromZip(zipOf(bare), listed)).map((job) => job.dest), RELEASE_DESTS);
});

test('an older SPV3, and a zip short of a shared map, are refused', async () => {
  const older = release();
  delete older['SPV3.4 12-07-26/maps/spv3_lobby_flood.yelo'];
  await assert.rejects(spv3.fromZip(zipOf(older), listed), /SPV3\.4/);
  const short = release();
  delete short['SPV3.4 12-07-26/maps/sounds.map'];
  await assert.rejects(spv3.fromZip(zipOf(short), listed), /sounds\.map/);
  await assert.rejects(spv3.fromZip(zipOf({ 'data/manifest.bin': Buffer.from('x') }), listed), /ui\.yelo/);
});

test('a folder: the release unpacked, its maps folder, or a spv34_maps', async () => {
  assert.deepStrictEqual((await spv3.fromFolder(folderOf(release()), listed)).map((job) => job.dest), RELEASE_DESTS);
  const maps = Object.fromEntries(Object.entries(release()).filter(([name]) => name.includes('/maps/'))
    .map(([name, data]) => [name.slice(name.indexOf('/') + 1), data]));
  assert.deepStrictEqual((await spv3.fromFolder(folderOf(maps), listed)).map((job) => job.dest), RELEASE_DESTS.slice(0, 6));
  const installed = Object.fromEntries(RELEASE_DESTS.map((dest) => [`spv34_maps/${dest}`, Buffer.from(dest)]));
  assert.deepStrictEqual((await spv3.fromFolder(folderOf(installed), listed)).map((job) => job.dest), RELEASE_DESTS);
});

test('short of room: the menus and shared maps, then levels in campaign order', () => {
  const job = (dest, size) => ({ dest, size });
  const work = [job('bitmaps.map', 20), job('ui.yelo', 5), job('spv3c10.yelo', 4), job('spv3a10.yelo', 4),
    job('spv3_lumoria_a.yelo', 4), job('spv3a05.yelo', 4)];
  assert.deepStrictEqual(spv3.planRoom(work, 100).leftOut, []);
  const plan = spv3.planRoom(work, 34);
  assert.deepStrictEqual(plan.chosen.map((entry) => entry.dest), ['bitmaps.map', 'ui.yelo', 'spv3a05.yelo', 'spv3a10.yelo']);
  assert.deepStrictEqual(plan.leftOut, ['spv3c10', 'spv3_lumoria_a']);
  assert.strictEqual(plan.coreSize, 25);
});

// a ZipWriter's write() into memory, and the zip it made
function memoryZip() {
  let buffer = Buffer.alloc(0);
  return {
    write: async (bytes, position) => {
      const end = position + bytes.length;
      if (end > buffer.length) buffer = Buffer.concat([buffer, Buffer.alloc(end - buffer.length)]);
      buffer.set(bytes, position);
    },
    bytes: () => buffer,
  };
}

test('spv34_maps.zip for a console: the release zip\'s files, stored under spv34_maps/', async () => {
  const files = release();
  const out = memoryZip();
  const result = await spv3.fromZip(zipOf(files), {
    sink: async (jobs) => {
      const zip = new spv3.ZipWriter(out.write);
      for (const job of jobs) {
        const opened = await job.open();
        await zip.add(`spv34_maps/${job.dest}`, opened.stream, { size: job.size, crc: opened.crc });
      }
      await zip.addBytes('spv34_maps/spv34_installed.txt', Buffer.from('SPV3.4 extracted=11\n'));
      return zip.finish();
    },
  });
  assert.strictEqual(result, out.bytes().length);
  const made = new Blob([out.bytes()]);
  const entries = await spv3.zipEntries(made);
  assert.deepStrictEqual(entries.map((entry) => entry.name),
    [...RELEASE_DESTS.map((dest) => `spv34_maps/${dest}`), 'spv34_maps/spv34_installed.txt']);
  const entry = entries[0];
  const data = files['SPV3.4 12-07-26/maps/ui.yelo'];
  assert.strictEqual(entry.method, 0);
  assert.strictEqual(entry.compressedSize, data.length);
  const source = await spv3.entrySource(made, entry);
  assert.deepStrictEqual(Buffer.from(await made.slice(source.offset, source.offset + source.size).arrayBuffer()), data);
});
