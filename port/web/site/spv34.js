/*
SPV34.JS

The launcher's SPV3.4 page (index.html's #spv3), three steps:

1. Your files: a disc image of the game and SPV3.4's files, owned. What
   this browser has counts (the Game data page's disc and SPV3); otherwise
   the player chooses them, and they are only checked here (the image by
   xiso-worker.js, SPV3.4's zip or folder by spv34-update-worker.js),
   nothing copied. A spv34_maps zip or folder made before will do too.
2. Updates: SPV3.4's own update list against those files, and what an
   update would bring. Update, or use the current files. (Up to date, on to
   3 at once.)
3. Play or download: the version, and this browser's copy. Install on web
   (the disc image too, when it is not here yet) or Update web, while this
   browser's copy is not the newest; and Download zip, a spv34_maps for any
   other device's game folder, from the files of step 1, updated or as
   they are.

spv34-update-worker.js says how the updates come (nothing of SPV3.4 is
hosted here). As the launcher starts, a quick look (no download) shows an
Update SPV3.4 button beside Play when the list has newer files.

It uses app.js's own (a classic script before it): $, params, formatBytes,
beginStorageTask, importData, spv3Task, refreshSpv3, refreshStorage, logLine
and the state it keeps (dataReady, spv3Ready, spv3LeftOut,
launcherStorageActive, gameStarted). ?oceapi=<address> asks another
community server (a test's).
*/

'use strict';

(() => {
  const API = (params.get('oceapi') || 'https://oceapi.watanoge.com').replace(/\/+$/, '');
  const saveToFile = typeof window.showSaveFilePicker === 'function';
  const STEPS = ['own', 'updates', 'use'];

  let busy = false;
  let step = 'own';
  // the disc image chosen (when this browser has none), and whether it checked out
  let isoFile = null;
  let isoGood = false;
  // SPV3.4's files chosen: { kind: 'zip', file } or { kind: 'folder', files },
  // checked (sourceGood); without them, this browser's copy is the source
  let chosen = null;
  let sourceGood = false;
  // the update list against the source, and against this browser's copy
  // (the same plan when the source is this browser's)
  let plan = null;
  let webPlan = null;
  // which source `plan` is of (sourceKey), to drop it when the source changes
  let planKey = '';
  // step 2's answer: 'update' or 'current'
  let choice = 'update';
  let webInstalled = false;
  // a failed check's words (no check again on its own until the player acts),
  // and what to say once the next check ends
  let message = '';
  let notice = '';

  // ---------- state

  function source() {
    if (chosen && sourceGood) return chosen;
    return spv3Ready ? { kind: 'browser' } : null;
  }

  function sourceKey() {
    const now = source();
    if (!now) return '';
    if (now.kind === 'zip') return `zip:${now.file.name}:${now.file.size}:${now.file.lastModified}`;
    if (now.kind === 'folder') return `folder:${now.files.length}:${now.paths[0]}`;
    return `browser:${spv3LeftOut}`;
  }

  function owned() {
    return (dataReady || isoGood) && !!source();
  }

  function onPage() {
    return location.hash === '#spv3';
  }

  // ---------- showing

  function showText(text) {
    $('spv34-progress-rows').hidden = !text;
    $('spv34-bar').parentElement.hidden = true;
    $('spv34-text').textContent = text || '';
  }

  function showProgress(data) {
    $('spv34-progress-rows').hidden = false;
    $('spv34-bar').parentElement.hidden = false;
    $('spv34-bar').style.width = (100 * data.done / (data.total || 1)).toFixed(1) + '%';
    $('spv34-text').textContent = `${data.verb || 'Downloading'} ${data.file}: ${formatBytes(data.done)} of ${formatBytes(data.total)}`;
  }

  function setRow(id, text, good, bad) {
    $(id + '-status').textContent = text;
    const row = $(id + '-row');
    row.classList.toggle('good', !!good);
    row.classList.toggle('bad', !!bad);
  }

  function files(count) {
    return `${count} file${count === 1 ? '' : 's'}`;
  }

  // One message to the update worker: its last answer (plan, done,
  // inspected, room or error), the status and progress shown as they come.
  function run(request, quiet) {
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
      worker.postMessage({ ...request, api: API });
    });
  }

  function showNews(result) {
    $('spv34-news-state').textContent = result.date ? `List of ${result.date}` : 'Read';
    $('spv34-news').textContent = [result.message, result.notes].filter(Boolean).join('\n\n');
  }

  // What an update brings, a row a file.
  function showChanges(result) {
    const rows = result ? result.changes.map((change) => {
      const item = document.createElement('li');
      const name = document.createElement('span');
      name.textContent = change.dest;
      const detail = document.createElement('span');
      detail.className = 'detail';
      detail.textContent = `${change.state === 'new' ? 'New' : 'Changed'} · ${formatBytes(change.download)} from ${change.from}`;
      item.append(name, detail);
      return item;
    }) : [];
    for (const manual of result ? result.manual : []) {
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
    $('spv34-changes').replaceChildren(...rows);
  }

  // The Play page: Update SPV3.4 beside Play (then Play anyways, app.js's)
  // while this browser's copy is behind; nothing said when it is not.
  function showHome(result) {
    const count = result && result.changes.length;
    window.spv34Outdated = !!count;
    if (window.showPlayLabel) window.showPlayLabel();
    $('spv34-home-update').hidden = !count;
    $('spv34-home-text').hidden = !count;
    $('spv34-home-text').textContent = count ?
      `An SPV3.4 update is out${result.date ? ` (${result.date})` : ''}: ${files(count)}` +
      (result.quick ? '.' : `, ${formatBytes(result.download)} to download.`) : '';
  }

  function showSteps() {
    const at = STEPS.indexOf(step);
    for (const item of $('spv34-steps').children) {
      const index = STEPS.indexOf(item.dataset.step);
      item.classList.toggle('current', index === at);
      item.classList.toggle('done', index < at);
      item.classList.toggle('reachable', reachable(item.dataset.step) && index !== at);
      if (index === at) item.setAttribute('aria-current', 'step'); else item.removeAttribute('aria-current');
    }
    for (const name of STEPS) $(`spv34-step-${name}`).hidden = name !== step;
  }

  // A step the stepper goes to when pressed: the files always, the others
  // once there is a check's answer.
  function reachable(name) {
    return !busy && (name === 'own' || (!!plan && owned()));
  }

  // Step 1's rows: what this browser has (no button), or what was chosen
  // (Select file…, then Change…).
  function showOwn() {
    if (dataReady) setRow('spv34-iso', 'In this browser', true);
    else if (isoGood) setRow('spv34-iso', isoFile.name, true);
    else if (isoFile) setRow('spv34-iso', $('spv34-iso-status').textContent, false, !busy);
    else setRow('spv34-iso', '');
    if (chosen && sourceGood) {
      setRow('spv34-source', $('spv34-source-status').textContent, true);
    } else if (chosen) {
      setRow('spv34-source', $('spv34-source-status').textContent, false, !busy);
    } else if (spv3Ready) {
      setRow('spv34-source', spv3LeftOut ? `In this browser, without ${spv3LeftOut} levels` : 'In this browser', true);
    } else {
      setRow('spv34-source', '');
    }
    $('spv34-iso-label').firstChild.textContent = isoFile ? 'Change… ' : 'Select file… ';
    $('spv34-source-pick').textContent = chosen ? 'Change…' : 'Select file…';
  }

  function planLine(result) {
    const count = result.changes.length;
    const manual = result.manual.length ? ` ${result.manual.length} more by hand (below).` : '';
    if (!count) return 'Up to date.' + manual;
    return `${files(count)} to update (${formatBytes(result.download)}).` + manual;
  }

  function showUpdates() {
    if (!plan) return;
    showNews(plan);
    showChanges(plan);
    $('spv34-plan').textContent = planLine(plan);
  }

  // Step 3: the version, this browser's copy, and what can be done.
  function showUse() {
    const behind = plan && plan.changes.length && choice === 'current';
    const date = plan && plan.date ? `the list of ${plan.date}` : 'the newest';
    const byHand = plan && plan.manual.length ? ` (${plan.manual.length} by hand)` : '';
    $('spv34-version').textContent = !plan ? '' : behind ?
      `${files(plan.changes.length)} behind ${date}` : `Up to date with ${date}${byHand}`;
    $('spv34-version-row').classList.toggle('good', !!plan && !behind);

    let web;
    let action = '';
    if (!webInstalled) {
      web = spv3Ready ? 'SPV3.4 here, the disc image not yet' : dataReady ? 'Disc image here, SPV3.4 not yet' : 'Not installed';
      action = 'Install on web';
    } else if (!webPlan) {
      web = 'Installed';
    } else if (webPlan.changes.length) {
      web = `Installed: ${files(webPlan.changes.length)} behind`;
      action = 'Update web';
    } else {
      web = spv3LeftOut ? `Up to date, without ${spv3LeftOut} levels` : 'Up to date';
    }
    $('spv34-web-status').textContent = web;
    $('spv34-web-row').classList.toggle('good', webInstalled && !!webPlan && !webPlan.changes.length);
    $('spv34-web').textContent = action;
    $('spv34-web').hidden = !action;

    $('spv34-use-help').textContent = 'For another device, unzip the zip into the game folder, beside maps.';
  }

  function controls() {
    const blocked = busy || launcherStorageActive || gameStarted;
    $('spv34-iso-label').classList.toggle('disabled', busy);
    $('spv34-iso-input').disabled = busy;
    $('spv34-iso-label').hidden = dataReady;
    $('spv34-source-pick').disabled = busy;
    $('spv34-source-pick').hidden = spv3Ready && !chosen;
    $('spv34-take').disabled = busy || !plan;
    $('spv34-keep').disabled = busy || !plan;
    $('spv34-take').hidden = !!plan && !plan.changes.length;
    $('spv34-keep').textContent = plan && !plan.changes.length ? 'Continue' : 'Use current files';
    $('spv34-web').disabled = blocked;
    $('spv34-download').disabled = busy || !source();
    $('spv34-home-update').disabled = blocked;
  }

  function render() {
    showSteps();
    showOwn();
    showUpdates();
    showUse();
    controls();
  }

  // ---------- the steps

  // Where the page stands now: step 1 until the files are owned; the check
  // of step 2 run once they are and the page is open.
  function settle() {
    webInstalled = !!(dataReady && spv3Ready);
    // (mid-way, what changes is looked at once it ends)
    if (busy) { render(); return; }
    const key = sourceKey();
    if (key !== planKey) {
      plan = null;
      planKey = '';
    }
    if (!spv3Ready) webPlan = null;
    if (!owned()) step = 'own';
    else if (!plan && step !== 'own') step = 'own';
    render();
    if (!busy && owned() && !plan && onPage() && !message) check();
  }

  async function check() {
    busy = true;
    step = 'updates';
    plan = null;
    $('spv34-news-state').textContent = 'Looking…';
    $('spv34-news').textContent = '';
    $('spv34-plan').textContent = '';
    showChanges(null);
    render();
    const now = source();
    const key = sourceKey();
    const result = await run({ type: 'check', source: now });
    let web = null;
    // (this browser's copy too, when the files chosen are others)
    if (result.type === 'plan' && now.kind !== 'browser' && spv3Ready) {
      const answer = await run({ type: 'check', source: { kind: 'browser' } }, true);
      if (answer.type === 'plan') web = answer;
    }
    busy = false;
    if (result.type !== 'plan') {
      message = result.message || 'The check failed.';
      logLine('spv3.4 check: ' + message);
      step = 'own';
      showText(message);
      render();
      return;
    }
    message = '';
    plan = result;
    planKey = key;
    webPlan = now.kind === 'browser' ? result : web;
    if (webPlan) showHome(webPlan);
    showText(notice);
    notice = '';
    // (nothing to choose when there is nothing newer)
    if (!result.changes.length) choose('current');
    else render();
  }

  function choose(what) {
    choice = what;
    step = 'use';
    render();
  }

  $('spv34-take').addEventListener('click', () => choose('update'));
  $('spv34-keep').addEventListener('click', () => choose('current'));
  $('spv34-steps').addEventListener('click', (event) => {
    const item = event.target.closest('li');
    if (!item || !item.classList.contains('reachable')) return;
    step = item.dataset.step;
    showText(message);
    render();
  });

  // (zip or folder: app.js's small dialog, whose press opens the chooser)
  $('spv34-source-pick').addEventListener('click', () => pickKind('SPV3.4 files', "SPV3.4's zip or folder, or a spv34_maps one.",
    ['Zip…', 'Folder…'], [$('spv34-zip-input'), $('spv34-folder-input')]));

  // ---------- step 1: the files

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
    message = '';
    $('spv34-iso-status').textContent = 'Checking…';
    render();
    const result = await checkImage(file);
    busy = false;
    if (isoFile !== file) return;
    isoGood = result.type === 'checked';
    $('spv34-iso-status').textContent = isoGood ? `${file.name}: ${result.files} maps, checked` :
      result.message || 'Not a disc image of Halo: Combat Evolved';
    settle();
  });

  async function chooseSource(picked, what) {
    chosen = picked;
    sourceGood = false;
    busy = true;
    message = '';
    $('spv34-source-status').textContent = 'Checking…';
    render();
    const result = await run({ type: 'inspect', source: picked }, true);
    busy = false;
    if (chosen !== picked) return;
    sourceGood = result.type === 'inspected';
    $('spv34-source-status').textContent = sourceGood ? `${what}: ${result.maps} maps, checked` :
      result.message || "Not SPV3.4's files";
    settle();
  }

  $('spv34-zip-input').addEventListener('change', (event) => {
    const file = event.target.files[0];
    event.target.value = '';
    if (file) chooseSource({ kind: 'zip', file }, file.name);
  });

  $('spv34-folder-input').addEventListener('change', (event) => {
    const list = [...event.target.files];
    event.target.value = '';
    if (!list.length) return;
    // (the paths sent as well: a File sent to a worker may lose its own)
    const paths = list.map((file) => file.webkitRelativePath || file.name);
    chooseSource({ kind: 'folder', files: list, paths }, paths[0].split('/')[0]);
  });

  // ---------- step 3: this browser's copy

  // Brings this browser's copy up to date: the answer of the update.
  async function updateWeb() {
    const release = await beginStorageTask('spv34-text');
    if (!release) return { type: 'error', message: 'Another copy is under way (or the game is open): try again once it ends.' };
    if (navigator.storage && navigator.storage.persist) await navigator.storage.persist().catch(() => false);
    showText("Reading SPV3.4's update list…");
    const result = await run({ type: 'update' });
    await release();
    await refreshSpv3();
    await refreshStorage();
    if (result.type === 'done') {
      logLine(`spv3.4 update: ${result.updated} files`);
      return result;
    }
    if (result.type === 'room') {
      return { type: 'error', message: `The browser lets this site keep ${formatBytes(result.room)} more, and the update ` +
        `needs ${formatBytes(result.needed)}: free some space (Settings and data shows what this site keeps), then try again.` };
    }
    logLine('spv3.4 update: ' + result.message);
    return result;
  }

  // Install on web: the disc image when it is not here, SPV3.4 from the
  // files chosen when it is not here, then the update when step 2 took it;
  // or Update web.
  async function installWeb() {
    const wasInstalled = webInstalled;
    busy = true;
    render();
    const failed = (text) => { showText(text); return false; };
    const steps = async () => {
      if (!dataReady) {
        if (!isoGood) return failed('Choose your disc image first.');
        showText('Copying the disc image…');
        const result = await importData({ type: 'image', file: isoFile }, showProgress);
        if (!result || result.type !== 'done') return failed((result && result.message) || 'Another copy is under way: try again once it ends.');
      }
      // (Update web; or Install on web, the update taken in step 2)
      let updating = !!webPlan && webPlan.changes.length > 0 && (wasInstalled || choice === 'update');
      if (!spv3Ready) {
        if (!chosen || !sourceGood) return failed("Choose SPV3.4's files first.");
        updating = choice === 'update' && !!plan && plan.changes.length > 0;
        showText('Adding SPV3.4…');
        // (a base zip is not all of SPV3.4: taken as it is when the update follows)
        const result = await spv3Task({ ...(chosen.kind === 'zip' ? { type: 'zip', file: chosen.file } :
          { type: 'folder', files: chosen.files, paths: chosen.paths }), partial: updating }, showProgress);
        if (!result || result.type !== 'done') {
          return failed((result && (result.text || result.message)) || 'Another copy is under way: try again once it ends.');
        }
      }
      if (updating) {
        const result = await updateWeb();
        if (result.type !== 'done') return failed(result.message || 'The update failed.');
      }
      // (this browser's copy is the source now)
      chosen = null;
      sourceGood = false;
      return true;
    };
    const good = await steps();
    busy = false;
    await refreshSpv3();
    if (!good) { render(); return; }
    // (what this browser has now, checked again)
    plan = null;
    planKey = '';
    webPlan = null;
    notice = 'Installed: choose SPV3.4 on the Launchpad.';
    showText(notice);
    settle();
  }

  $('spv34-web').addEventListener('click', installWeb);
  $('spv34-home-update').addEventListener('click', async () => {
    location.hash = '#spv3';
    busy = true;
    render();
    const result = await updateWeb();
    busy = false;
    plan = null;
    planKey = '';
    webPlan = null;
    if (result.type !== 'done') { message = result.message || 'The update failed.'; showText(message); }
    else { showHome(null); showText(''); }
    settle();
  });

  // ---------- step 3: the zip for another device

  // (the file to save to is asked first: the press that may ask has passed
  // by the time the downloads end)
  $('spv34-download').addEventListener('click', async () => {
    const now = source();
    if (!now) return;
    const update = choice === 'update' && !!plan && plan.changes.length > 0;
    let handle = null;
    if (saveToFile) {
      try {
        handle = await window.showSaveFilePicker({
          suggestedName: update && plan.date ? `spv34_maps_${plan.date}.zip` : 'spv34_maps.zip',
          types: [{ description: 'Zip', accept: { 'application/zip': ['.zip'] } }],
        });
      } catch (error) {
        if (error && error.name !== 'AbortError') showText(error.message);
        return;
      }
    }
    busy = true;
    render();
    const bar = $('spv34-save');
    for (const link of bar.querySelectorAll('a')) URL.revokeObjectURL(link.href);
    bar.replaceChildren();
    bar.hidden = true;
    const result = await run({ type: 'build', source: now, update, handle });
    busy = false;
    render();
    if (result.type !== 'done') {
      showText(result.message || 'Making the zip failed.');
      logLine('spv3.4 build: ' + result.message);
      return;
    }
    const what = `${files(result.files)}` + (result.updated ? `, ${result.updated} of them downloaded` : '');
    if (result.saved) {
      showText(`Saved (${what}).`);
      return;
    }
    const link = document.createElement('a');
    link.className = 'button primary';
    link.href = URL.createObjectURL(result.blob);
    link.download = result.name;
    link.textContent = `Save ${result.name} (${formatBytes(result.bytes)})`;
    bar.replaceChildren(link);
    bar.hidden = false;
    showText(`Ready (${what}).`);
  });

  // ---------- app.js's

  // (each visit: a failed check tried again, and an update not taken asked again)
  window.addEventListener('hashchange', () => {
    if (onPage() && !busy) {
      message = '';
      if (step === 'use' && plan && plan.changes.length) step = 'updates';
    }
    settle();
  });
  window.spv34Refresh = () => settle();
  // (the launcher's start: a quick look for the Play page's button, which
  // downloads nothing but the list)
  window.spv34Startup = async () => {
    settle();
    if (!dataReady || !spv3Ready) return;
    const result = await run({ type: 'check', source: { kind: 'browser' }, quick: true }, true);
    if (result.type !== 'plan') {
      logLine('spv3.4 quick check: ' + result.message);
      return;
    }
    if (!webPlan) showHome(result);
  };
  render();
})();
