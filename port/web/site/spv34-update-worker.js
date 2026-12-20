/*
SPV34-UPDATE-WORKER.JS

Brings SPV3.4 up to date from its own update list: the news.json its
launcher reads (github.com/Masterz1337/SPV3.4, its UPDATES.md), which names
every file of the release by its path, size and SHA-256, each in a package
(a zip on MediaFire) or alone ("files": on GitHub, or a MediaFire page).
This site hosts none of it: the files come from those hosts to the
player's browser. The one thing a browser cannot do alone is follow
MediaFire's first answer (it lets in mediafire.com's pages only), so the
community server (api-opence's routes/routes_spv3.js) gives the address it
redirects to; the file's own host lets any site read it, in ranges.

Only what the game reads is looked at (spv3-worker.js's classify): the
maps, the Lua scripts and the few files beside them. A file whose size
differs from the list's has changed; one of the same size is compared by
the SHA-256 its record keeps (spv34_files.json, which spv3-worker.js
writes), else by the CRC-32 of the package's own entry (its zip directory,
read in a few small ranges and kept in spv34_packages.json), else by its
own SHA-256, worked out here. Each file downloaded is checked against the
list's SHA-256 before it is used.

The SPV3.4 a check or a build starts from (source):

- { kind: 'browser' }: this browser's (/data/spv34_maps, the Game data
  page's SPV3), its maps packed. An update downloads the files that changed
  into it, packed as the rest (spv3-worker.js's copyJobs, a worker a file),
  and the hashes learned go in its record. The levels its stamp names as
  left out for room stay out.
- { kind: 'zip', file }: a zip the player chose: SPV3.4's base zip, its full
  one, or a zip of a spv34_maps made before (plain or packed).
- { kind: 'folder', files, paths }: a folder the player chose (its files,
  and their places in it): the release unpacked, or a spv34_maps.

Nothing of a chosen zip or folder is copied into the browser. A build makes
a zip of spv34_maps, its files as the game reads them (unpacked: the desktop
builds read no packed maps), to unzip into any build's game folder: the
source's files where they are still the list's, taken from it as they are
(a packed map unpacked), and the others downloaded; or, with update: false,
the source's files alone, as they are.

Messages from the page (api: the community server's address):

- { type: 'check', source, quick }: what an update would bring; quick: no
  download (the start of the page), files of the same size without a known
  hash taken as the same. (mode: 'browser', or mode: 'zip' with zip: as
  source { kind: 'browser' } or { kind: 'zip', file: zip })
- { type: 'inspect', source }: whether a zip or folder is SPV3.4's, and
  how many files and maps the game would read of it ({ type: 'inspected',
  files, maps }).
- { type: 'update' }: this browser's copy brought up to date.
- { type: 'build', source (or zip), update, handle }: the zip of spv34_maps,
  written to the file the player chose (handle, showSaveFilePicker's), or
  else handed back.

To the page: { type: 'status', text }, { type: 'progress', file, done, total,
verb }, then { type: 'plan', ... } (a check), { type: 'done', ... } (an
update or a build: blob and name when handed back), { type: 'room', room,
needed } or { type: 'error', message }.
*/

'use strict';

(() => {
  // (spv3-worker.js's own functions: its classic script shares this scope)
  const S = typeof importScripts === 'function' ? (importScripts('spv3-worker.js'), {
    zipEntries, entrySource, classifyPath, withoutRoot, RemoteFile, resolveLink, hashStream, hashStored, readRecord,
    writeRecord, storageFolder, fileAt, roomLeft, workerCount, isMap, inflated, copyJobs, lower, safeRelative,
    messageOf, dosStamp, view, crc32, zipFiles, folderFiles, checkSpv34, unpackedStream, isPacked,
  }) : require('./spv3-worker.js');

  const NEWS_URL = 'https://raw.githubusercontent.com/Masterz1337/SPV3.4/main/news.json';
  const RELEASES_URL = 'https://github.com/Masterz1337/SPV3.4/releases/latest';
  const DEFAULT_API = 'https://oceapi.watanoge.com';
  const OUT_FOLDER = 'spv34_maps';
  const INSTALLED = 'spv34_installed.txt';
  const PACKAGE_CACHE = 'spv34_packages.json';
  const DOWNLOADS_AT_ONCE = 3;
  // (a download kept as Blobs of this size, which the browser may keep on disk)
  const BLOB_PART = 16 * 1024 * 1024;
  const PACKED_TO_DEFLATED = 1.06;
  const PACKED_TO_PLAIN = 0.45;

  // ---------- the list

  function hostOf(url) {
    try {
      const parsed = new URL(url);
      return parsed.protocol === 'https:' ? parsed.host.toLowerCase() : '';
    } catch {
      return '';
    }
  }

  function isMediaFirePage(url) {
    const host = hostOf(url);
    return (host === 'www.mediafire.com' || host === 'mediafire.com') && /^\/file(_premium)?\//.test(new URL(url).pathname);
  }

  function goodEntry(entry) {
    return entry && typeof entry.path === 'string' && S.safeRelative(entry.path.replace(/\\/g, '/')) &&
      /^[0-9a-f]{64}$/i.test(entry.sha256 || '') && Number.isSafeInteger(entry.size) && entry.size >= 0;
  }

  function entryOf(entry) {
    return { path: entry.path.replace(/\\/g, '/'), sha256: entry.sha256.toLowerCase(), size: entry.size,
      url: typeof entry.url === 'string' ? entry.url : '' };
  }

  // The list as it is used here: what is not as UPDATES.md has it is left out.
  function checkedNews(news) {
    if (!news || typeof news !== 'object') throw new Error("SPV3.4's update list is empty right now: try again later.");
    const text = (value) => (typeof value === 'string' ? value : '');
    return {
      message: text(news.message),
      link: /^https:\/\//.test(text(news.message_link)) ? news.message_link : '',
      notes: text(news.update_notes),
      page: /^https:\/\//.test(text(news.update_page)) ? news.update_page : RELEASES_URL,
      files: (Array.isArray(news.files) ? news.files : []).filter(goodEntry).map(entryOf),
      packages: (Array.isArray(news.packages) ? news.packages : [])
        .filter((pack) => pack && typeof pack.name === 'string' && Number.isSafeInteger(pack.size) && Array.isArray(pack.files))
        .map((pack) => ({
          name: pack.name,
          url: text(pack.url),
          size: pack.size,
          sha256: /^[0-9a-f]{64}$/i.test(pack.sha256 || '') ? pack.sha256.toLowerCase() : '',
          files: pack.files.filter(goodEntry).map(entryOf),
        })),
    };
  }

  async function readNews() {
    let response;
    try {
      response = await fetch(NEWS_URL, { cache: 'no-store', credentials: 'omit' });
    } catch (error) {
      throw new Error(`Could not read SPV3.4's update list from GitHub (${error.message}).`);
    }
    if (!response.ok) throw new Error(`SPV3.4's update list could not be read (GitHub answered HTTP ${response.status}).`);
    let news;
    try {
      news = JSON.parse(await response.text());
    } catch {
      throw new Error("SPV3.4's update list has a mistake in it right now (not JSON): try again later.");
    }
    return checkedNews(news);
  }

  // Where a file of the list comes from: { kind: 'file', url (GitHub's) or
  // page (MediaFire's) }, { kind: 'package', page, size, sha256 }, or {
  // kind: 'manual', page }: a GitHub release's file ("url": ""), which a
  // browser may not read from another site.
  function fileSource(file, news) {
    if (hostOf(file.url) === 'raw.githubusercontent.com') return { kind: 'file', name: file.path, url: file.url };
    if (isMediaFirePage(file.url)) return { kind: 'file', name: file.path, page: file.url };
    return { kind: 'manual', name: file.path, page: file.url || news.page };
  }

  function packageSource(pack, news) {
    if (isMediaFirePage(pack.url)) return { kind: 'package', name: pack.name, page: pack.url, size: pack.size, sha256: pack.sha256 };
    return { kind: 'manual', name: pack.name, page: pack.url || news.page };
  }

  // The files the game reads, by their place in spv34_maps (lower case): {
  // dest, path (the list's), sha256, size, from }. One the list names twice
  // is taken where it is named first: its own files, then the packages in
  // their order (UPDATES.md has each file in one place only).
  function wantedFiles(news) {
    const wanted = new Map();
    const add = (entry, from) => {
      const dest = S.classifyPath(entry.path);
      if (!dest || wanted.has(S.lower(dest))) return;
      wanted.set(S.lower(dest), { dest, path: entry.path, sha256: entry.sha256, size: entry.size, from });
    };
    for (const file of news.files) add(file, fileSource(file, news));
    for (const pack of news.packages) {
      const from = packageSource(pack, news);
      for (const file of pack.files) add(file, from);
    }
    return wanted;
  }

  // The newest date in the list's names and addresses (2026-12-15), for the
  // zip's name.
  function newsDate(news) {
    const dates = [...news.packages.map((pack) => pack.name), ...news.files.map((file) => file.url)]
      .map((text) => (/(\d{4}-\d{2}-\d{2})/.exec(text) || [])[1]).filter(Boolean).sort();
    return dates.length ? dates[dates.length - 1] : new Date().toISOString().slice(0, 10);
  }

  // ---------- the packages, read on MediaFire

  // (one address a package a run: a RemoteFile asks again when it expires)
  const packages = new Map();

  function remotePackage(from, api) {
    if (!packages.has(from.page)) {
      packages.set(from.page, S.resolveLink(api, from.page)
        .then((url) => new S.RemoteFile({ url, total: from.size, source: from.page, api }))
        .catch((error) => { packages.delete(from.page); throw error; }));
    }
    return packages.get(from.page);
  }

  async function readCache() {
    try {
      const root = await navigator.storage.getDirectory();
      const cache = JSON.parse(await (await (await root.getFileHandle(PACKAGE_CACHE)).getFile()).text());
      return cache && cache.format === 1 && cache.packages ? cache.packages : {};
    } catch {
      return {};
    }
  }

  // (those the list no longer names go)
  async function writeCache(entries, news) {
    try {
      const keep = new Set(news.packages.map((pack) => pack.sha256).filter(Boolean));
      const kept = Object.fromEntries(Object.entries(entries).filter(([key]) => keep.has(key)));
      const root = await navigator.storage.getDirectory();
      const writable = await (await root.getFileHandle(PACKAGE_CACHE, { create: true })).createWritable();
      await writable.write(JSON.stringify({ format: 1, packages: kept }));
      await writable.close();
    } catch {
      // (Safari has no writable streams here: read again next time)
    }
  }

  const directories = new Map();

  // A package's zip directory: [{ name, method, compressedSize, size, crc,
  // localOffset }], read once (kept by the package's SHA-256, which names
  // its bytes).
  function packageDirectory(from, context) {
    const key = from.sha256 || from.page;
    if (!directories.has(key)) {
      directories.set(key, (async () => {
        const cache = await readCache();
        if (from.sha256 && Array.isArray(cache[from.sha256])) return cache[from.sha256];
        context.status(`Reading the list of files in ${from.name}…`);
        const entries = (await S.zipEntries(await remotePackage(from, context.api)))
          .map(({ name, method, compressedSize, size, crc, localOffset }) => ({ name, method, compressedSize, size, crc, localOffset }));
        if (from.sha256) await writeCache({ ...await readCache(), [from.sha256]: entries }, context.news);
        return entries;
      })().catch((error) => { directories.delete(key); throw error; }));
    }
    return directories.get(key);
  }

  function entryFor(entries, path) {
    const wanted = S.lower(path);
    return entries.find((entry) => S.lower(entry.name) === wanted) ||
      entries.find((entry) => S.lower(S.withoutRoot(entry.name)) === wanted) || null;
  }

  // ---------- what differs

  // have: the copy's files, by their place in lower case: { dest, size, crc
  // (a number, or null), sha256 (or none), hash() (its SHA-256, worked out) }.
  // options: api, quick, leftOut (a Set of places not wanted), status(text).
  // { news, changes: [{ key, dest, state ('new', 'changed'), item, entry
  // (its package's) }], manual, learned (a Map of place to the list's
  // SHA-256 for files found to be the list's), unsure, download }
  async function makePlan(have, options) {
    const news = await readNews();
    const context = { api: options.api, news, status: options.status };
    const wanted = wantedFiles(news);
    const changes = [];
    const manual = [];
    const learned = new Map();
    // (the files found to be the list's, by their place: their SHA-256, for
    // the record a build's zip carries)
    const verified = new Map();
    let unsure = 0;
    for (const [key, item] of wanted) {
      const mine = have.get(key);
      let state;
      if (!mine) {
        if (options.leftOut && options.leftOut.has(key)) continue;
        state = 'new';
      } else if (mine.size !== item.size) {
        state = 'changed';
      } else if (mine.sha256) {
        state = mine.sha256 === item.sha256 ? 'same' : 'changed';
      } else if (options.quick) {
        state = 'same';
        unsure++;
      } else {
        if (item.from.kind === 'package' && typeof mine.crc === 'number') {
          const entry = entryFor(await packageDirectory(item.from, context), item.path);
          if (entry && entry.size === item.size) state = entry.crc === mine.crc ? 'same' : 'changed';
        }
        if (!state) {
          options.status(`Checking ${item.dest}…`);
          state = await mine.hash() === item.sha256 ? 'same' : 'changed';
        }
      }
      if (state === 'same') {
        if (!mine.sha256 && !options.quick) learned.set(key, item.sha256);
        if (!options.quick) verified.set(key, item.sha256);
        continue;
      }
      if (item.from.kind === 'manual') { manual.push({ dest: item.dest, state, name: item.from.name, page: item.from.page }); continue; }
      changes.push({ key, dest: mine ? mine.dest : item.dest, state, item, entry: null });
    }
    let download = 0;
    for (const change of changes) {
      if (options.quick || change.item.from.kind !== 'package') { download += change.item.size; continue; }
      const entry = entryFor(await packageDirectory(change.item.from, context), change.item.path);
      if (!entry || entry.size !== change.item.size || (entry.method !== 0 && entry.method !== 8)) {
        throw new Error(`${change.item.from.name} does not hold ${change.item.path} as SPV3.4's update list says: try again later.`);
      }
      change.entry = entry;
      download += entry.compressedSize;
    }
    return { news, changes, manual, learned, verified, unsure, download, quick: !!options.quick };
  }

  // What the page shows of a plan.
  function summary(plan) {
    return {
      message: plan.news.message,
      link: plan.news.link,
      notes: plan.news.notes,
      date: newsDate(plan.news),
      changes: plan.changes.map((change) => ({ dest: change.dest, state: change.state, size: change.item.size,
        download: change.entry ? change.entry.compressedSize : change.item.size, from: change.item.from.name })),
      manual: plan.manual,
      download: plan.download,
      unsure: plan.unsure,
      quick: plan.quick,
    };
  }

  // ---------- this browser's copy

  async function browserCopy() {
    let root;
    try {
      root = await S.storageFolder(false);
    } catch {
      throw new Error('SPV3.4 is not in this browser: add its zip on the Game data page, or choose the files below.');
    }
    const stamp = await S.fileAt(root, INSTALLED);
    if (!stamp) throw new Error("This browser's copy of SPV3.4 did not finish: add its zip again on the Game data page.");
    const stampText = await stamp.text();
    const leftOutLine = /^left_out=(.*)$/m.exec(stampText);
    const leftOut = new Set(leftOutLine ? leftOutLine[1].split(',').filter(Boolean).map((name) => S.lower(`${name}.yelo`)) : []);
    const record = await S.readRecord(root);
    const have = new Map();
    for (const [dest, entry] of Object.entries(record)) {
      have.set(S.lower(dest), {
        dest, size: entry.size, crc: entry.crc, sha256: entry.sha256 || null,
        hash: async () => S.hashStored(await S.fileAt(root, dest)),
        output: async () => {
          const file = await S.fileAt(root, dest);
          if (!file) throw new Error(`${dest} is gone from this browser: add SPV3.4 again.`);
          const packed = S.isMap(dest) && await S.isPacked(file);
          return { method: 0, compressedSize: entry.size, size: entry.size, crc: entry.crc,
            ...(packed ? { unpack: file } : { data: file }) };
        },
      });
    }
    return { root, record, have, leftOut, leftOutLine: leftOutLine ? leftOutLine[0] : '' };
  }

  // A change as a job of spv3-worker.js's copyJobs.
  async function remoteJob(change, api) {
    const { item } = change;
    const { from } = item;
    if (from.kind === 'package') {
      return {
        dest: change.dest, size: item.size, crc: change.entry.crc, sha256: item.sha256,
        room: S.isMap(change.dest) ? change.entry.compressedSize * PACKED_TO_DEFLATED : item.size,
        file: await remotePackage(from, api), entry: change.entry, replace: true,
      };
    }
    const url = from.url || await S.resolveLink(api, from.page);
    return {
      dest: change.dest, size: item.size, crc: null, sha256: item.sha256,
      room: S.isMap(change.dest) ? item.size * PACKED_TO_PLAIN : item.size,
      file: new S.RemoteFile({ url, total: item.size, source: from.page || null, api }), entry: null, plain: true, replace: true,
    };
  }

  async function updateBrowser(message, post) {
    const api = message.api || DEFAULT_API;
    const status = (text) => post({ type: 'status', text });
    const copy = await browserCopy();
    status("Reading SPV3.4's update list…");
    const plan = await makePlan(copy.have, { api, leftOut: copy.leftOut, status });
    // (the files found to be the list's: the next look needs no download)
    if (plan.learned.size) {
      for (const [dest, entry] of Object.entries(copy.record)) {
        const sha256 = plan.learned.get(S.lower(dest));
        if (sha256) entry.sha256 = sha256;
      }
      await S.writeRecord(copy.root, copy.record);
    }
    if (!plan.changes.length) return { ...summary(plan), updated: 0 };
    const changed = new Set(plan.changes.map((change) => change.key));
    const jobs = Object.entries(copy.record).filter(([dest]) => !changed.has(S.lower(dest)))
      .map(([dest, entry]) => ({ dest, size: entry.size, crc: entry.crc, room: entry.stored, file: null }));
    for (const change of plan.changes) jobs.push(await remoteJob(change, api));
    status(`Downloading ${plan.changes.length} files…`);
    const result = await S.copyJobs(copy.root, jobs, {
      room: await S.roomLeft(), fit: false, workers: S.workerCount(4), verb: 'Updating', progress: post,
    });
    // (the levels left out for room before stay named so)
    if (copy.leftOutLine) {
      const stamp = await S.fileAt(copy.root, INSTALLED);
      const text = stamp ? await stamp.text() : '';
      if (!/^left_out=/m.test(text)) {
        const writable = await (await copy.root.getFileHandle(INSTALLED, { create: true })).createWritable();
        await writable.write(text + copy.leftOutLine + '\n');
        await writable.close();
      }
    }
    return { ...summary(plan), updated: plan.changes.length, files: result.files, bytes: result.bytes };
  }

  // ---------- a zip the player chose

  async function entryStream(file, entry) {
    const source = await S.entrySource(file, entry);
    const stream = file.slice(source.offset, source.offset + source.size).stream();
    return source.method === 8 ? S.inflated(stream) : stream;
  }

  // One of spv3-worker.js's jobs (zipFiles', folderFiles') as an item of
  // makePlan's `have`: output() its file for the zip a build makes ({ method,
  // compressedSize, size, crc (null: not known), data (its bytes as they go
  // in) or unpack (a packed map, unpacked as it goes in) }).
  function jobItem(job) {
    const item = { dest: job.dest, size: job.size, crc: typeof job.crc === 'number' ? job.crc : null, sha256: null };
    if (job.entry) {
      item.hash = async () => (await S.hashStream(await entryStream(job.file, job.entry), job.size)).sha256;
      item.output = async () => {
        const source = await S.entrySource(job.file, job.entry);
        return { method: source.method, compressedSize: source.size, size: job.size, crc: job.entry.crc,
          data: job.file.slice(source.offset, source.offset + source.size) };
      };
    } else if (job.packed) {
      item.hash = () => S.hashStored(job.file);
      item.output = async () => ({ method: 0, compressedSize: job.size, size: job.size, crc: null, unpack: job.file });
    } else {
      item.hash = async () => (await S.hashStream(job.file.stream(), job.size)).sha256;
      item.output = async () => ({ method: 0, compressedSize: job.size, size: job.size, crc: null, data: job.file });
    }
    return item;
  }

  // Whether these jobs are SPV3.4's: its own program's settings
  // (controls/spv3.4_extras, in its base zip and kept in a spv34_maps), or
  // its menus, resource maps and a map only it has.
  function isSpv34(jobs) {
    if (jobs.some((job) => /^controls\/spv3\.4_extras\./i.test(job.dest))) return true;
    try {
      S.checkSpv34(jobs.map((job) => job.dest), 'These files');
      return true;
    } catch {
      return false;
    }
  }

  // The source's files the game reads, as makePlan's `have`: { have,
  // leftOut, browser (this browser's copy) }. A zip or folder that is not
  // SPV3.4's is refused.
  async function sourceCopy(source) {
    if (!source || source.kind === 'browser') {
      const copy = await browserCopy();
      return { have: copy.have, leftOut: copy.leftOut, browser: copy };
    }
    let jobs;
    if (source.kind === 'zip') {
      jobs = await S.zipFiles(source.file);
      // (a release zip names its settings file .dll and .ini: the .ini alone is kept)
      if (!jobs.some((job) => /^controls\/spv3\.4_extras\./i.test(job.dest))) {
        const entries = await S.zipEntries(source.file);
        if (entries.some((entry) => /^controls\/spv3\.4_extras\./i.test(S.withoutRoot(entry.name)))) {
          jobs.push({ dest: 'controls/spv3.4_extras.', marker: true });
        }
      }
    } else if (source.kind === 'folder') {
      jobs = await S.folderFiles(source.files, source.paths);
      const paths = source.paths || [...source.files].map((file) => file.webkitRelativePath || file.name);
      if (paths.some((path) => /(^|\/)controls\/spv3\.4_extras\./i.test(path))) {
        jobs.push({ dest: 'controls/spv3.4_extras.', marker: true });
      }
    } else {
      throw new Error(`Unknown source ${source.kind}.`);
    }
    if (!isSpv34(jobs)) {
      throw new Error(`This ${source.kind} is not SPV3.4's: choose SPV3.4's base zip or its full one, or a spv34_maps made before.`);
    }
    const have = new Map();
    for (const job of jobs) if (!job.marker) have.set(S.lower(job.dest), jobItem(job));
    return { have, leftOut: null, browser: null };
  }

  // A message's source (the older form's mode and zip too).
  function sourceOf(message) {
    if (message.source) return message.source;
    if (message.zip) return { kind: 'zip', file: message.zip };
    return { kind: 'browser' };
  }

  // The hashes a check learned of this browser's files, kept in its record.
  async function keepLearned(copy, plan) {
    if (!copy || !plan.learned.size) return;
    for (const [dest, entry] of Object.entries(copy.record)) {
      const sha256 = plan.learned.get(S.lower(dest));
      if (sha256) entry.sha256 = sha256;
    }
    await S.writeRecord(copy.root, copy.record).catch(() => {});
  }

  // A download as a Blob (kept in parts the browser may put on disk).
  async function blobOf(remote, count) {
    const parts = [];
    let pending = [];
    let pendingSize = 0;
    const reader = remote.stream().getReader();
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      pending.push(value);
      pendingSize += value.length;
      count(value.length);
      if (pendingSize >= BLOB_PART) { parts.push(new Blob(pending)); pending = []; pendingSize = 0; }
    }
    if (pending.length) parts.push(new Blob(pending));
    const blob = new Blob(parts);
    if (blob.size !== remote.size) throw new Error('A download came out short: try again.');
    return blob;
  }

  // A change downloaded and checked, as a file of the zip to make: { name,
  // method, crc, compressedSize, size, data }.
  async function downloaded(change, api, count) {
    const { item } = change;
    const name = `${OUT_FOLDER}/${change.dest}`;
    if (item.from.kind === 'package') {
      const file = await remotePackage(item.from, api);
      const { entry } = change;
      const source = await S.entrySource(file, entry);
      const data = await blobOf(file.slice(source.offset, source.offset + source.size), count);
      const stream = source.method === 8 ? S.inflated(data.stream()) : data.stream();
      const { sha256, crc } = await S.hashStream(stream, item.size);
      if (sha256 !== item.sha256 || crc !== entry.crc) {
        throw new Error(`${item.path} from ${item.from.name} is not the file SPV3.4's update list names (its SHA-256 differs).`);
      }
      return { name, method: source.method, crc, compressedSize: source.size, size: item.size, data };
    }
    const url = item.from.url || await S.resolveLink(api, item.from.page);
    const data = await blobOf(new S.RemoteFile({ url, total: item.size, source: item.from.page || null, api }), count);
    const { sha256, crc } = await S.hashStream(data.stream(), item.size);
    if (sha256 !== item.sha256) throw new Error(`${item.path} is not the file SPV3.4's update list names (its SHA-256 differs).`);
    return { name, method: 0, crc, compressedSize: item.size, size: item.size, data };
  }

  // A zip's records for one file (its name, method, crc, compressedSize,
  // size): the local header (a CRC of null written as 0, to be filled in),
  // and its central one at `offset`, zip64 where offsets pass `limit`.
  const encoder = new TextEncoder();

  function localHeader(file, stamp) {
    if (file.size >= 0xFFFFFFFF || file.compressedSize >= 0xFFFFFFFF) throw new Error(`${file.name} is too large for this zip.`);
    const nameBytes = encoder.encode(file.name);
    const local = new Uint8Array(30 + nameBytes.length);
    const localView = S.view(local);
    localView.setUint32(0, 0x04034B50, true);
    localView.setUint16(4, 20, true);
    localView.setUint16(6, 0x0800, true);
    localView.setUint16(8, file.method, true);
    localView.setUint16(10, stamp.time, true);
    localView.setUint16(12, stamp.date, true);
    localView.setUint32(14, file.crc || 0, true);
    localView.setUint32(18, file.compressedSize, true);
    localView.setUint32(22, file.size, true);
    localView.setUint16(26, nameBytes.length, true);
    local.set(nameBytes, 30);
    return local;
  }

  function centralHeader(file, stamp, offset, limit) {
    const nameBytes = encoder.encode(file.name);
    const far = offset >= limit;
    const central = new Uint8Array(46 + nameBytes.length + (far ? 12 : 0));
    const centralView = S.view(central);
    centralView.setUint32(0, 0x02014B50, true);
    centralView.setUint16(4, 45, true);
    centralView.setUint16(6, far ? 45 : 20, true);
    centralView.setUint16(8, 0x0800, true);
    centralView.setUint16(10, file.method, true);
    centralView.setUint16(12, stamp.time, true);
    centralView.setUint16(14, stamp.date, true);
    centralView.setUint32(16, file.crc, true);
    centralView.setUint32(20, file.compressedSize, true);
    centralView.setUint32(24, file.size, true);
    centralView.setUint16(28, nameBytes.length, true);
    centralView.setUint16(30, far ? 12 : 0, true);
    centralView.setUint32(42, far ? 0xFFFFFFFF : offset, true);
    central.set(nameBytes, 46);
    if (far) {
      centralView.setUint16(46 + nameBytes.length, 0x0001, true);
      centralView.setUint16(48 + nameBytes.length, 8, true);
      centralView.setBigUint64(50 + nameBytes.length, BigInt(offset), true);
    }
    return central;
  }

  // The zip's end: its directory's records, then zip64's where needed.
  function zipEnd(count, directorySize, offset, limit) {
    const ends = [];
    const zip64 = offset >= limit || directorySize >= limit || count >= 0xFFFF;
    if (zip64) {
      const record = new Uint8Array(56);
      const recordView = S.view(record);
      recordView.setUint32(0, 0x06064B50, true);
      recordView.setBigUint64(4, 44n, true);
      recordView.setUint16(12, 45, true);
      recordView.setUint16(14, 45, true);
      recordView.setBigUint64(24, BigInt(count), true);
      recordView.setBigUint64(32, BigInt(count), true);
      recordView.setBigUint64(40, BigInt(directorySize), true);
      recordView.setBigUint64(48, BigInt(offset), true);
      const locator = new Uint8Array(20);
      const locatorView = S.view(locator);
      locatorView.setUint32(0, 0x07064B50, true);
      locatorView.setBigUint64(8, BigInt(offset + directorySize), true);
      locatorView.setUint32(16, 1, true);
      ends.push(record, locator);
    }
    const end = new Uint8Array(22);
    const endView = S.view(end);
    endView.setUint32(0, 0x06054B50, true);
    endView.setUint16(8, Math.min(count, 0xFFFF), true);
    endView.setUint16(10, Math.min(count, 0xFFFF), true);
    endView.setUint32(12, zip64 ? 0xFFFFFFFF : directorySize, true);
    endView.setUint32(16, zip64 ? 0xFFFFFFFF : offset, true);
    ends.push(end);
    return ends;
  }

  // A zip of these files (their data as they go in it: stored or deflated,
  // their CRCs known), as a Blob of its headers around them: zip64 where its
  // offsets pass 4 GB (`limit`: a test's lower one).
  function zipBlob(files, limit = 0xFFFFFFFF) {
    const stamp = S.dosStamp(new Date());
    const parts = [];
    const directory = [];
    let offset = 0;
    for (const file of files) {
      const local = localHeader(file, stamp);
      parts.push(local, file.data);
      directory.push(centralHeader(file, stamp, offset, limit));
      offset += local.length + file.compressedSize;
    }
    const directorySize = directory.reduce((sum, record) => sum + record.length, 0);
    return new Blob([...parts, ...directory, ...zipEnd(files.length, directorySize, offset, limit)], { type: 'application/zip' });
  }

  // A file's bytes as they go in the zip, and its CRC once they have gone by:
  // { stream, crc() }.
  function fileBytes(file) {
    if (file.unpack) {
      let crc = null;
      return { stream: S.unpackedStream(file.unpack, (value) => { crc = value; }), crc: () => crc };
    }
    if (file.crc !== null) return { stream: file.data.stream(), crc: () => file.crc };
    let crc = 0;
    const counted = file.data.stream().pipeThrough(new TransformStream({
      transform(chunk, controller) { crc = S.crc32(crc, chunk); controller.enqueue(chunk); },
    }));
    return { stream: counted, crc: () => crc };
  }

  // A file's CRC as it went by, checked against the one it was known by.
  function finalCrc(file, bytes) {
    const crc = bytes.crc();
    if (crc === null) throw new Error(`${file.name} came out short.`);
    if (file.crc !== null && crc !== file.crc) throw new Error(`${file.name} is damaged (its CRC differs).`);
    return crc;
  }

  // The files as zipBlob takes them: a packed map unpacked into a Blob (in
  // parts the browser may keep on disk), the CRCs not known worked out.
  async function blobReady(file, progress) {
    if (!file.unpack && file.crc !== null) return file;
    const bytes = fileBytes(file);
    const reader = bytes.stream.getReader();
    const parts = [];
    let pending = [];
    let pendingSize = 0;
    let size = 0;
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      size += value.length;
      progress(file.name, value.length);
      if (!file.unpack) continue;
      pending.push(value);
      pendingSize += value.length;
      if (pendingSize >= BLOB_PART) { parts.push(new Blob(pending)); pending = []; pendingSize = 0; }
    }
    if (size !== file.compressedSize) throw new Error(`${file.name} came out ${size} bytes, not ${file.compressedSize}.`);
    if (pending.length) parts.push(new Blob(pending));
    return { ...file, crc: finalCrc(file, bytes), data: file.unpack ? new Blob(parts) : file.data, unpack: null };
  }

  // The zip written to a file the player chose (a FileSystemWritableFileStream),
  // each file read as it goes in: a CRC not known is written once it is.
  async function writeZip(writable, files, progress, limit = 0xFFFFFFFF) {
    const stamp = S.dosStamp(new Date());
    const directory = [];
    let offset = 0;
    const at = async (position, data) => writable.write({ type: 'write', position, data });
    for (const file of files) {
      const local = localHeader(file, stamp);
      const start = offset;
      await at(start, local);
      let position = start + local.length;
      const bytes = fileBytes(file);
      const reader = bytes.stream.getReader();
      for (;;) {
        const { done, value } = await reader.read();
        if (done) break;
        await at(position, value);
        position += value.length;
        progress(file.name, value.length);
      }
      if (position - start - local.length !== file.compressedSize) {
        throw new Error(`${file.name} came out ${position - start - local.length} bytes, not ${file.compressedSize}.`);
      }
      const crc = finalCrc(file, bytes);
      if (file.crc === null) {
        const value = new Uint8Array(4);
        S.view(value).setUint32(0, crc, true);
        await at(start + 14, value);
      }
      directory.push(centralHeader({ ...file, crc }, stamp, start, limit));
      offset = position;
    }
    const directorySize = directory.reduce((sum, record) => sum + record.length, 0);
    let position = offset;
    for (const record of [...directory, ...zipEnd(files.length, directorySize, offset, limit)]) {
      await at(position, record);
      position += record.length;
    }
    // (a file written over: nothing of before past the zip's end)
    if (typeof writable.truncate === 'function') await writable.truncate(position);
  }

  // The jobs, `most` at a time, in order of size (the largest first).
  async function eachAtOnce(items, most, run) {
    const waiting = items.slice().sort((a, b) => b.item.size - a.item.size);
    const results = [];
    let failure = null;
    await Promise.all(Array.from({ length: Math.min(most, waiting.length) }, async () => {
      while (waiting.length && !failure) {
        try {
          results.push(await run(waiting.shift()));
        } catch (error) {
          failure = failure || error;
        }
      }
    }));
    if (failure) throw failure;
    return results;
  }

  async function build(message, post) {
    const api = message.api || DEFAULT_API;
    const status = (text) => post({ type: 'status', text });
    const source = sourceOf(message);
    status(source.kind === 'browser' ? "Reading this browser's SPV3.4…" : `Reading the ${source.kind}…`);
    const copy = await sourceCopy(source);
    // (update: false, the source's files as they are: no list, no downloads)
    let plan = null;
    if (message.update !== false) {
      status("Reading SPV3.4's update list…");
      plan = await makePlan(copy.have, { api, status, leftOut: copy.leftOut });
      await keepLearned(copy.browser, plan);
    }
    const changes = plan ? plan.changes : [];
    const changed = new Set(changes.map((change) => change.key));
    const files = [];
    for (const [key, mine] of copy.have) {
      if (!changed.has(key)) files.push({ name: `${OUT_FOLDER}/${mine.dest}`, ...await mine.output() });
    }
    let done = 0;
    let lastReport = 0;
    const download = plan ? plan.download : 0;
    const report = (file, count) => {
      done += count;
      const now = Date.now();
      if (now - lastReport < 150) return;
      lastReport = now;
      post({ type: 'progress', file, done: Math.min(done, download), total: download, verb: 'Downloading' });
    };
    files.push(...await eachAtOnce(changes, DOWNLOADS_AT_ONCE,
      (change) => downloaded(change, api, (count) => report(change.dest, count))));
    // (the record of the files known to be the list's: the game's own check,
    // port/linux/game/spv3_update.c, reads it rather than reading each map)
    const record = {};
    for (const [key, mine] of copy.have) {
      const sha256 = changed.has(key) ? null : (plan && plan.verified.get(key)) || mine.sha256;
      if (sha256) record[mine.dest] = { size: mine.size, stored: mine.size, sha256 };
    }
    for (const change of changes) record[change.dest] = { size: change.item.size, stored: change.item.size, sha256: change.item.sha256 };
    const maps = files.filter((file) => /\.yelo$/i.test(file.name) && !/\/ui\.yelo$/i.test(file.name)).length;
    const date = plan ? newsDate(plan.news) : '';
    const stampBytes = encoder.encode(`SPV3.4 extracted=${files.length} maps=${maps} (web ${date ? `update ${date}` : 'copy'})\n`);
    const stampCrc = S.crc32(0, stampBytes);
    files.push({ name: `${OUT_FOLDER}/${INSTALLED}`, method: 0, crc: stampCrc, compressedSize: stampBytes.length,
      size: stampBytes.length, data: new Blob([stampBytes]) });
    if (Object.keys(record).length) {
      const recordBytes = encoder.encode(JSON.stringify({ format: 1, files: record }, null, 1) + '\n');
      files.push({ name: `${OUT_FOLDER}/spv34_files.json`, method: 0, crc: S.crc32(0, recordBytes),
        compressedSize: recordBytes.length, size: recordBytes.length, data: new Blob([recordBytes]) });
    }
    files.sort((a, b) => a.name.localeCompare(b.name));
    const name = date ? `${OUT_FOLDER}_${date}.zip` : `${OUT_FOLDER}.zip`;
    const result = { ...(plan ? summary(plan) : {}), updated: changes.length, files: files.length, name };
    // (what is written: the bytes of each file as it goes in)
    const total = files.reduce((sum, file) => sum + file.compressedSize, 0);
    let written = 0;
    const saving = (file, count) => {
      written += count;
      const now = Date.now();
      if (now - lastReport < 150) return;
      lastReport = now;
      post({ type: 'progress', file: file.replace(`${OUT_FOLDER}/`, ''), done: Math.min(written, total), total,
        verb: message.handle ? 'Saving' : 'Reading' });
    };
    if (!message.handle) {
      const ready = [];
      for (const file of files) ready.push(await blobReady(file, saving));
      const blob = zipBlob(ready);
      return { ...result, bytes: blob.size, blob };
    }
    const writable = await message.handle.createWritable();
    try {
      await writeZip(writable, files, saving);
      await writable.close();
    } catch (error) {
      await writable.abort().catch(() => {});
      throw error;
    }
    return { ...result, bytes: total, saved: true };
  }

  // ---------- the messages

  async function answer(message, post) {
    const api = message.api || DEFAULT_API;
    const status = (text) => post({ type: 'status', text });
    if (message.type === 'check') {
      const source = message.mode === 'zip' ? { kind: 'zip', file: message.zip } : sourceOf(message);
      status(source.kind === 'browser' ? "Reading this browser's SPV3.4…" : `Reading the ${source.kind}…`);
      const copy = await sourceCopy(source);
      status("Reading SPV3.4's update list…");
      const plan = await makePlan(copy.have, { api, leftOut: copy.leftOut, quick: !!message.quick, status });
      await keepLearned(copy.browser, plan);
      return { type: 'plan', ...summary(plan) };
    }
    if (message.type === 'inspect') {
      // (a zip or folder the player chose, read for what it holds: nothing downloaded)
      const { have } = await sourceCopy(sourceOf(message));
      const dests = [...have.values()].map((item) => item.dest);
      return { type: 'inspected', files: dests.length,
        maps: dests.filter((dest) => /\.yelo$/i.test(dest) && S.lower(dest) !== 'ui.yelo').length };
    }
    if (message.type === 'update') return { type: 'done', ...await updateBrowser(message, post) };
    if (message.type === 'build') return { type: 'done', ...await build(message, post) };
    throw new Error(`Unknown message ${message.type}.`);
  }

  if (typeof importScripts === 'function') {
    onmessage = async (event) => {
      try {
        postMessage(await answer(event.data, (data) => postMessage(data)));
      } catch (error) {
        if (error && error.room) { postMessage({ type: 'room', room: error.room.room, needed: error.room.needed }); return; }
        postMessage({ type: 'error', message: S.messageOf(error) });
      }
    };
  }

  // (for the tests: port/web/tests)
  if (typeof module !== 'undefined') {
    module.exports = { checkedNews, wantedFiles, makePlan, zipBlob, writeZip, sourceCopy, newsDate, entryFor, summary, build, updateBrowser,
      answer, NEWS_URL };
  }
})();
