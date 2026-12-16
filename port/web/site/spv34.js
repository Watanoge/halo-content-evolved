/*
SPV34.JS

The launcher's SPV3.4 page (index.html's #spv3): SPV3.4 brought up to date
from its own update list by spv34-update-worker.js, which says how.

- In this browser: once the game's maps (the disc image) and SPV3.4 are
  here (the Game data page), Check for updates and Update the SPV3.4
  install. As the page starts, a quick look (no download) shows an
  Update SPV3.4 button beside Play when the list has newer files.
- For another device: a disc image and SPV3.4's zip, chosen and read where
  they are (the image is checked by xiso-worker.js, nothing copied), make a
  zip of spv34_maps for any build's game folder.

It uses app.js's own (a classic script before it): $, params, formatBytes,
beginStorageTask, refreshSpv3, refreshStorage, logLine and the state it
keeps (dataReady, spv3Ready, spv3LeftOut, launcherStorageActive,
gameStarted). ?oceapi=<address> asks another community server (a test's).
*/

'use strict';

(() => {
  const API = (params.get('oceapi') || 'https://oceapi.watanoge.com').replace(/\/+$/, '');
  const saveToFile = typeof window.showSaveFilePicker === 'function';
  let busy = false;
  let installed = false;
  let isoFile = null;
  let isoGood = false;
  let zipFile = null;

  function controls() {
    const blocked = busy || launcherStorageActive || gameStarted;
    $('spv34-browser-check').disabled = blocked || !installed;
    $('spv34-browser-update').disabled = blocked || !installed;
    $('spv34-home-update').disabled = blocked;
    for (const id of ['spv34-iso', 'spv34-zip']) {
      $(id + '-label').classList.toggle('disabled', busy);
      $(id + '-input').disabled = busy;
    }
    $('spv34-files-check').disabled = busy || !(isoGood && zipFile);
    $('spv34-build').disabled = busy || !(isoGood && zipFile);
  }

  function showText(text) {
    $('spv34-progress').hidden = false;
    $('spv34-bar').style.width = '0';
    $('spv34-text').textContent = text;
  }

  function showProgress(data) {
    $('spv34-progress').hidden = false;
    $('spv34-bar').style.width = (100 * data.done / (data.total || 1)).toFixed(1) + '%';
    $('spv34-text').textContent = `${data.verb || 'Downloading'} ${data.file}: ${formatBytes(data.done)} of ${formatBytes(data.total)}`;
  }

  // One message to the update worker: its last answer (plan, done, room or
  // error), the status and progress shown as they come.
  function run(message, quiet) {
    return new Promise((resolve) => {
      let worker;
      try {
        worker = new Worker('spv34-update-worker.js');
      } catch (error) {
        resolve({ type: 'error', message: error.message });
        return;
      }
      worker.onmessage = (event) => {
        const { data } = event;
        if (data.type === 'status') { if (!quiet) showText(data.text); return; }
        if (data.type === 'progress') { if (!quiet) showProgress(data); return; }
        worker.terminate();
        resolve(data);
      };
      worker.onerror = (event) => {
        worker.terminate();
        resolve({ type: 'error', message: event.message || 'The SPV3.4 update stopped.' });
      };
      worker.postMessage({ ...message, api: API });
    });
  }

  function showNews(plan) {
    $('spv34-news-state').textContent = plan.date ? `List of ${plan.date}` : 'Read';
    $('spv34-news').textContent = [plan.message, plan.notes].filter(Boolean).join('\n\n');
  }

  function planText(plan) {
    const files = plan.changes.length;
    const manual = plan.manual.length ? ` ${plan.manual.length} more can only be downloaded by hand (below).` : '';
    if (!files) return (plan.quick && plan.unsure ? 'Up to date, as far as a quick look tells.' : 'Up to date.') + manual;
    // (a quick look knows the files' sizes, not their packages': no download size)
    return `${files} file${files === 1 ? '' : 's'} to update` +
      (plan.quick ? ': Check for updates tells the download.' : `: ${formatBytes(plan.download)} to download.`) + manual;
  }

  // The plan's files, a row each.
  function showChanges(list, plan) {
    const rows = plan ? plan.changes.map((change) => {
      const item = document.createElement('li');
      const name = document.createElement('span');
      name.textContent = change.dest;
      const detail = document.createElement('span');
      detail.className = 'detail';
      detail.textContent = `${change.state === 'new' ? 'New' : 'Changed'} · ${formatBytes(change.download)} from ${change.from}`;
      item.append(name, detail);
      return item;
    }) : [];
    for (const manual of plan ? plan.manual : []) {
      const item = document.createElement('li');
      const name = document.createElement('span');
      name.textContent = manual.dest;
      const detail = document.createElement('a');
      detail.className = 'detail';
      detail.href = manual.page;
      detail.target = '_blank';
      detail.rel = 'noopener';
      detail.textContent = `${manual.state === 'new' ? 'New' : 'Changed'}: download ${manual.name} by hand ↗`;
      item.append(name, detail);
      rows.push(item);
    }
    $(list).replaceChildren(...rows);
  }

  function showHome(plan) {
    const files = plan && plan.changes.length;
    $('spv34-home-update').hidden = !files;
    $('spv34-home-text').hidden = !files;
    $('spv34-home-text').textContent = files ?
      `An SPV3.4 update is out${plan.date ? ` (${plan.date})` : ''}: ${files} file${files === 1 ? '' : 's'}` +
      (plan.quick ? '.' : `, ${formatBytes(plan.download)} to download.`) : '';
  }

  // ---------- this browser's copy

  function refresh() {
    installed = !!(dataReady && spv3Ready);
    if (!busy) {
      $('spv34-browser-status').textContent = installed ? (spv3LeftOut ? `Installed, without ${spv3LeftOut} levels` : 'Installed') :
        spv3Ready ? 'No disc image yet' : 'Not installed';
    }
    controls();
  }

  async function browserCheck() {
    busy = true;
    controls();
    showText("Reading SPV3.4's update list…");
    const result = await run({ type: 'check', mode: 'browser' });
    busy = false;
    controls();
    if (result.type === 'plan') {
      showNews(result);
      showChanges('spv34-changes', result);
      showHome(result);
      showText(planText(result));
    } else {
      showText(result.message || 'The check failed.');
      logLine('spv3.4 check: ' + result.message);
    }
  }

  async function browserUpdate() {
    const release = await beginStorageTask('spv34-text');
    if (!release) { showText('Another copy is under way (or the game is open): try again once it ends.'); return; }
    busy = true;
    controls();
    if (navigator.storage && navigator.storage.persist) await navigator.storage.persist().catch(() => false);
    showText("Reading SPV3.4's update list…");
    const result = await run({ type: 'update' });
    busy = false;
    await release();
    if (result.type === 'done') {
      showNews(result);
      showChanges('spv34-changes', null);
      showHome(null);
      showText(result.updated ? `Updated ${result.updated} file${result.updated === 1 ? '' : 's'}: SPV3.4 is up to date.` :
        planText(result));
      logLine(`spv3.4 update: ${result.updated} files`);
    } else if (result.type === 'room') {
      showText(`The browser lets this site keep ${formatBytes(result.room)} more, and the update needs ` +
        `${formatBytes(result.needed)}: free some space (Settings and data shows what this site keeps), then try again.`);
    } else {
      showText(result.message || 'The update failed.');
      logLine('spv3.4 update: ' + result.message);
    }
    await refreshSpv3();
    await refreshStorage();
    refresh();
  }

  $('spv34-browser-check').addEventListener('click', browserCheck);
  $('spv34-browser-update').addEventListener('click', browserUpdate);
  $('spv34-home-update').addEventListener('click', () => {
    location.hash = '#spv3';
    browserUpdate();
  });

  // ---------- files for another device

  function checkImage(file) {
    return new Promise((resolve) => {
      const worker = new Worker('xiso-worker.js');
      worker.onmessage = (event) => { worker.terminate(); resolve(event.data); };
      worker.onerror = (event) => { worker.terminate(); resolve({ type: 'error', message: event.message }); };
      worker.postMessage({ type: 'check', file });
    });
  }

  $('spv34-iso-input').addEventListener('change', async (event) => {
    const file = event.target.files[0];
    event.target.value = '';
    if (!file) return;
    isoFile = file;
    isoGood = false;
    busy = true;
    controls();
    $('spv34-iso-status').textContent = 'Checking…';
    const result = await checkImage(file);
    busy = false;
    isoGood = result.type === 'checked' && isoFile === file;
    $('spv34-iso-status').textContent = isoGood ? `${file.name}: ${result.files} maps, checked (not copied).` :
      result.message || 'Not a disc image of Halo: Combat Evolved.';
    controls();
  });

  $('spv34-zip-input').addEventListener('change', (event) => {
    const file = event.target.files[0];
    event.target.value = '';
    if (!file) return;
    zipFile = file;
    $('spv34-zip-status').textContent = `${file.name} (${formatBytes(file.size)})`;
    showChanges('spv34-files-changes', null);
    controls();
  });

  $('spv34-files-check').addEventListener('click', async () => {
    busy = true;
    controls();
    showText('Reading the zip…');
    const result = await run({ type: 'check', mode: 'zip', zip: zipFile });
    busy = false;
    controls();
    if (result.type === 'plan') {
      showNews(result);
      showChanges('spv34-files-changes', result);
      showText(planText(result).replace('to update', 'to download into the new zip'));
    } else {
      showText(result.message || 'The check failed.');
    }
  });

  // (the file to save to is asked first: the press that may ask has passed
  // by the time the downloads end)
  $('spv34-build').addEventListener('click', async () => {
    let handle = null;
    if (saveToFile) {
      try {
        handle = await window.showSaveFilePicker({
          suggestedName: 'spv34_maps.zip',
          types: [{ description: 'Zip', accept: { 'application/zip': ['.zip'] } }],
        });
      } catch (error) {
        if (error && error.name !== 'AbortError') showText(error.message);
        return;
      }
    }
    busy = true;
    controls();
    const bar = $('spv34-save');
    for (const link of bar.querySelectorAll('a')) URL.revokeObjectURL(link.href);
    bar.replaceChildren();
    bar.hidden = true;
    showText('Reading the zip…');
    const result = await run({ type: 'build', zip: zipFile, handle });
    busy = false;
    controls();
    if (result.type !== 'done') {
      showText(result.message || 'Making the zip failed.');
      logLine('spv3.4 build: ' + result.message);
      return;
    }
    showNews(result);
    showChanges('spv34-files-changes', null);
    const what = `${result.files} files, ${result.updated} of them downloaded`;
    if (result.saved) {
      showText(`Saved (${what}). Unzip it into the game's folder, so that spv34_maps sits beside maps.`);
      return;
    }
    const link = document.createElement('a');
    link.className = 'button primary';
    link.href = URL.createObjectURL(result.blob);
    link.download = result.name;
    link.textContent = `Save ${result.name} (${formatBytes(result.bytes)})`;
    bar.replaceChildren(link);
    bar.hidden = false;
    showText(`Ready (${what}): save it, then unzip it into the game's folder, so that spv34_maps sits beside maps.`);
  });

  // ---------- app.js's

  window.spv34Refresh = refresh;
  // (the page's start: a quick look, which downloads nothing but the list)
  window.spv34Startup = async () => {
    refresh();
    if (!installed) {
      // (the news line alone, read as the worker reads the list)
      try {
        const news = await (await fetch('https://raw.githubusercontent.com/Masterz1337/SPV3.4/main/news.json',
          { cache: 'no-store', credentials: 'omit' })).json();
        const dates = (news.packages || []).map((pack) => (/(\d{4}-\d{2}-\d{2})/.exec(pack.name || '') || [])[1]).filter(Boolean).sort();
        showNews({ message: news.message || '', notes: news.update_notes || '', date: dates.pop() || '' });
      } catch {
        $('spv34-news-state').textContent = 'Could not be read';
      }
      return;
    }
    const result = await run({ type: 'check', mode: 'browser', quick: true }, true);
    if (result.type !== 'plan') {
      $('spv34-news-state').textContent = 'Could not be read';
      logLine('spv3.4 quick check: ' + result.message);
      return;
    }
    showNews(result);
    showHome(result);
    if (!busy) showText(planText(result));
  };
  refresh();
})();
