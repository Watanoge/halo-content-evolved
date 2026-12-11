// The SPV3 importer (port/web/site/spv3-worker.js) on a release zip made
// here as SPV3's is: data/manifest.bin (raw deflate of the package list) and
// data/<name> packages (no extension), each one zip local file entry.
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

// a package: one file, deflated or stored
function packageOf(name, data, deflate) {
  const body = deflate ? zlib.deflateRawSync(data) : data;
  return Buffer.concat([localHeader(name, deflate ? 8 : 0, spv3.crc32(0, data), body.length, data.length), body]);
}

// a zip of these { name: bytes }, each stored, with its central directory
function zipOf(files) {
  const parts = [];
  const directory = [];
  let offset = 0;
  for (const [name, data] of Object.entries(files)) {
    const local = Buffer.concat([localHeader(name, 0, spv3.crc32(0, data), data.length, data.length), data]);
    const entry = Buffer.alloc(46);
    entry.writeUInt32LE(0x02014B50, 0);
    entry.writeUInt32LE(spv3.crc32(0, data), 16);
    entry.writeUInt32LE(data.length, 20);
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

function packageXml(bin, path, name, size) {
  return `<Package><Name>${bin}</Name><Size>${size}</Size><Entry><Name>${name}</Name>` +
    `<Path>${path}</Path><Size>${size}</Size></Entry></Package>`;
}

async function readStream(stream) {
  return Buffer.from(await new Response(stream).arrayBuffer());
}

test('the files the game runs go where spv3_extractor.c puts them', () => {
  assert.strictEqual(spv3.classify('maps', 'ui.yelo'), 'ui.yelo');
  assert.strictEqual(spv3.classify('maps', 'bitmaps.map'), 'bitmaps.map');
  assert.strictEqual(spv3.classify('maps', 'CheApe.map'), null);
  assert.strictEqual(spv3.classify('', 'intro.bik'), null);
  assert.strictEqual(spv3.classify('chimera/lua/global', 'a.lua'), 'lua/scripts/global/a.lua');
  assert.strictEqual(spv3.classify('lua/CMT', 'weapons.lua'), 'lua/CMT/weapons.lua');
  assert.strictEqual(spv3.classify('lua/DEPRECATED/x', 'a.lua'), null);
  assert.strictEqual(spv3.classify('maps/../..', 'ui.yelo'), null);
  assert.strictEqual(spv3.classify('', 'readme.txt'), null);
});

test('a release zip: the manifest read, and a package extracted and checked', async () => {
  const ui = Buffer.from('ui map bytes '.repeat(100));
  const loc = Buffer.from('loc');
  const xml = packageXml('aaa', 'maps', 'ui.yelo', ui.length) + packageXml('bbb', 'maps', 'loc.map', loc.length) +
    packageXml('ccc', 'docs', 'readme.txt', 3);
  const zip = zipOf({
    'data/manifest.bin': zlib.deflateRawSync(Buffer.from(xml)),
    'data/aaa': packageOf('ui.yelo', ui, true),
    'data/bbb': packageOf('loc.map', loc, false),
  });
  const entries = await spv3.zipEntries(zip);
  assert.strictEqual(entries.length, 3);
  const files = await spv3.readManifest(await spv3.entrySource(zip, spv3.findEntry(entries, 'manifest.bin')));
  assert.deepStrictEqual(files.map((file) => file.dest), ['ui.yelo', 'loc.map']);
  for (const [file, data] of [[files[0], ui], [files[1], loc]]) {
    const inner = await spv3.packageFile(await spv3.entrySource(zip, spv3.findEntry(entries, file.bin)));
    const bytes = await readStream(inner.stream);
    assert.deepStrictEqual(bytes, data);
    assert.strictEqual(spv3.crc32(0, bytes), inner.crc);
  }
});

test('a zip without a manifest is refused', async () => {
  const entries = await spv3.zipEntries(zipOf({ 'maps/ui.yelo': Buffer.from('x') }));
  assert.strictEqual(spv3.findEntry(entries, 'manifest.bin'), null);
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

test('an empty file: its package gives no length, and the manifest\'s 0 is kept to', async () => {
  // (an empty file's package: no compressed size in its header, then bytes
  // past it, as SPV3's lua/CMT/vehicles.lua)
  const empty = Buffer.concat([localHeader('vehicles.lua', 0, 0, 0, 0), Buffer.from('PK\x01\x02 trailing directory bytes')]);
  const xml = packageXml('ddd', 'lua/CMT', 'vehicles.lua', 0);
  const zip = zipOf({ 'data/manifest.bin': zlib.deflateRawSync(Buffer.from(xml)), 'data/ddd': empty });
  const entries = await spv3.zipEntries(zip);
  const files = await spv3.readManifest(await spv3.entrySource(zip, spv3.findEntry(entries, 'manifest.bin')));
  assert.deepStrictEqual(files, [{ bin: 'ddd', dest: 'lua/CMT/vehicles.lua', size: 0 }]);
});
