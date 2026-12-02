'use strict';

/* ==========================================================
   MAI Core dashboard
   ========================================================== */

const IMG_W = 128, IMG_H = 160;
const FRAME_BYTES = IMG_W * IMG_H * 2;          // 40960
const MAX_GIF_FRAMES = 1200;


/* ---------- pure helpers (also used by the tests) ---------- */

function fmtBytes(n) {
  if (!Number.isFinite(n) || n < 0) return '-';
  const u = ['B', 'KB', 'MB', 'GB', 'TB'];
  let i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return (i === 0 ? String(Math.round(n)) : n.toFixed(n >= 100 ? 0 : 1)) + ' ' + u[i];
}

function fmtUptime(sec) {
  sec = Math.max(0, Math.floor(sec));
  const d = Math.floor(sec / 86400), h = Math.floor(sec % 86400 / 3600),
        m = Math.floor(sec % 3600 / 60), s = sec % 60;
  if (d) return `${d}d ${h}h`;
  if (h) return `${h}h ${String(m).padStart(2, '0')}m`;
  if (m) return `${m}m ${String(s).padStart(2, '0')}s`;
  return `${s}s`;
}

/* thumb cache: path -> canvas */
const thumbCache = {};

function loadThumb(f) {
  if (f.type !== 'image' && f.type !== 'gif') return null;
  if (thumbCache[f.path]) return thumbCache[f.path];
  const c = document.createElement('canvas');
  c.width = 32; c.height = 40;
  c.style.width = '32px'; c.style.height = '40px';
  c.className = 'f-thumb';
  fetch('/api/thumb?path=' + enc(f.path) + '&w=32&h=40', { cache: 'no-store' })
    .then(r => r.ok ? r.arrayBuffer() : null)
    .then(ab => {
      if (!ab) return;
      const bytes = new Uint8Array(ab);
      const ctx = c.getContext('2d');
      const img = ctx.createImageData(32, 40);
      for (let i = 0; i < 32 * 40; i++) {
        const v = bytes[2 * i] | (bytes[2 * i + 1] << 8);
        const r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
        img.data[4 * i]     = (r << 3) | (r >> 2);
        img.data[4 * i + 1] = (g << 2) | (g >> 4);
        img.data[4 * i + 2] = (b << 3) | (b >> 2);
        img.data[4 * i + 3] = 255;
      }
      ctx.putImageData(img, 0, 0);
    })
    .catch(() => {});
  thumbCache[f.path] = c;
  return c;
}

/* a ready-made .bin: 'image' (40960 / 40964 bytes), 'gif' (multiple of 40960) or null */
function routeBin(size) {
  if (size === 40960 || size === 40964) return 'image';
  if (size > FRAME_BYTES && size % FRAME_BYTES === 0) return 'gif';
  return null;
}

function cleanName(name, ext) {
  let base = name.replace(/\.[^.]+$/, '').replace(/[^A-Za-z0-9 _()-]/g, '_').trim().slice(0, 40).trim();
  if (!base) base = 'file';
  return base + '.' + ext;
}

/* RGBA pixels -> RGB565 little-endian bytes (what the ESP32 reads) */
function rgbaToRGB565(rgba, w, h) {
  const out = new Uint8Array(w * h * 2);
  for (let i = 0, j = 0; i < w * h * 4; i += 4, j += 2) {
    const v = ((rgba[i] & 0xF8) << 8) | ((rgba[i + 1] & 0xFC) << 3) | (rgba[i + 2] >> 3);
    out[j] = v & 0xFF;
    out[j + 1] = v >> 8;
  }
  return out;
}

/* RGB565 little-endian bytes -> RGBA pixels */
function rgb565ToRGBA(bytes, offset, w, h) {
  const out = new Uint8ClampedArray(w * h * 4);
  for (let i = 0; i < w * h; i++) {
    const v = bytes[offset + 2 * i] | (bytes[offset + 2 * i + 1] << 8);
    const r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    out[4 * i]     = (r << 3) | (r >> 2);
    out[4 * i + 1] = (g << 2) | (g >> 4);
    out[4 * i + 2] = (b << 3) | (b >> 2);
    out[4 * i + 3] = 255;
  }
  return out;
}

if (typeof module !== 'undefined' && module.exports) {
  module.exports = { fmtBytes, fmtUptime, routeBin, cleanName, rgbaToRGB565, rgb565ToRGBA };
}

/* everything below needs a browser */
if (typeof document !== 'undefined') {

const $ = (s, root = document) => root.querySelector(s);
const $$ = (s, root = document) => Array.from(root.querySelectorAll(s));

function h(tag, props = {}, ...kids) {
  const n = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (k === 'class') n.className = v;
    else if (k === 'text') n.textContent = v;
    else if (k.startsWith('on')) n.addEventListener(k.slice(2), v);
    else n.setAttribute(k, v);
  }
  for (const kid of kids) n.append(kid);
  return n;
}

const state = {
  status: null,
  token: localStorage.getItem('mai_token') || '',
  tab: 'images',
  files: [],
  total: 0,
  q: '',
  loading: false,
  online: false,
  busyLed: false,
};


/* ---------- toasts ---------- */

function toast(msg, kind = '') {
  const t = h('div', { class: 'toast ' + kind, text: msg });
  $('#toasts').append(t);
  setTimeout(() => t.remove(), kind === 'err' ? 6000 : 3000);
}


/* ---------- API ---------- */

async function askToken() {
  const t = prompt('This device needs an API token:');
  if (t === null) return false;
  state.token = t.trim();
  localStorage.setItem('mai_token', state.token);
  return true;
}

async function api(path, opts = {}, retry = true) {
  const headers = Object.assign({}, opts.headers || {});
  if (state.token) headers['X-Token'] = state.token;

  let res;
  try {
    res = await fetch(path, Object.assign({}, opts, { headers, cache: 'no-store' }));
  } catch (e) {
    setOnline(false);
    throw new Error('Device not reachable');
  }

  let data = null;
  try { data = await res.json(); } catch (e) { /* not JSON */ }

  if (res.status === 401 && retry && await askToken()) return api(path, opts, false);
  if (!res.ok || (data && data.ok === false)) {
    throw new Error((data && data.error) || res.statusText || 'Request failed');
  }
  return data;
}

const enc = encodeURIComponent;


/* ---------- status ---------- */

function setOnline(on) {
  state.online = on;
  const chip = $('#chipConn');
  chip.classList.toggle('ok', on);
  chip.classList.toggle('err', !on);
  $('span', chip).textContent = on ? 'Online' : 'Offline';
}

function setBar(el, pct, warnAt = 90) {
  el.style.width = Math.max(0, Math.min(100, pct)) + '%';
  el.classList.toggle('warn', pct >= warnAt);
}

const SCREEN_NAMES = {
  menu: 'On the menu', images: 'Browsing images', gifs: 'Browsing GIFs', info: 'Info screen',
  clock: 'Clock screen', wait: 'Wait screen', 'audio-menu': 'Browsing audio', audio: 'Playing audio',
  media: 'Showing a file', slideshow: 'Slideshow',
};

function baseName(p) { return p ? p.slice(p.lastIndexOf('/') + 1) : ''; }

function renderStatus(s) {
  $('#ver').textContent = 'v' + s.version;
  $('#footVer').textContent = 'v' + s.version + ' - ' + s.chip;
  $('#chipHost').textContent = s.wifi.connected ? s.wifi.host + ' - ' + s.wifi.ip : s.ap.ip;

  $('#stUptime').textContent = fmtUptime(s.uptime);
  $('#stChip').textContent = `${s.chip} - ${s.cpu} MHz - ${Math.round(s.flashKB / 1024)} MB flash`;

  const freeKB = Math.round(s.heap.free / 1024), totalKB = Math.round(s.heap.total / 1024);
  $('#stRam').textContent = freeKB + ' KB free';
  $('#stRamSub').textContent = `lowest ${Math.round(s.heap.min / 1024)} KB - of ${totalKB} KB`;
  setBar($('#barRam'), 100 - (s.heap.free / s.heap.total) * 100, 92);

  if (s.wifi.connected) {
    $('#stWifi').textContent = s.wifi.ssid;
    $('#stWifiSub').textContent = `${s.wifi.ip} - ${s.wifi.rssi} dBm`;
  } else {
    $('#stWifi').textContent = 'Hotspot only';
    $('#stWifiSub').textContent = `${s.ap.ssid} - ${s.ap.ip}`;
  }

  if (s.sd.ready && s.sd.total > 0) {
    $('#stSd').textContent = fmtBytes(s.sd.used) + ' used';
    $('#stSdSub').textContent = `${fmtBytes(s.sd.free)} free of ${fmtBytes(s.sd.total)}`;
    setBar($('#barSd'), (s.sd.used / s.sd.total) * 100, 90);
  } else {
    $('#stSd').textContent = s.sd.ready ? '-' : 'No card';
    $('#stSdSub').textContent = '';
    setBar($('#barSd'), 0);
  }

  // now showing
  const ss = s.slideshow, md = s.media;
  if (ss.active) {
    $('#nowTitle').textContent = `Slideshow - ${ss.type}`;
    $('#nowSub').textContent = `Slide ${ss.index + 1} of ${ss.total} - every ${ss.interval}s${ss.shuffle ? ' - shuffle' : ''}`;
  } else if (md.file) {
    $('#nowTitle').textContent = baseName(md.file);
    $('#nowSub').textContent = md.kind === 'gif' ? (md.playing ? 'GIF is playing' : 'GIF') : 'Picture on the screen';
  } else {
    $('#nowTitle').textContent = 'Idle';
    $('#nowSub').textContent = SCREEN_NAMES[s.screen] || 'On the menu';
  }

  // device card
  $('#infoNet').textContent = s.wifi.connected ? s.wifi.ssid : 'not connected';
  $('#infoHost').textContent = s.wifi.connected ? `${s.wifi.host} / ${s.wifi.ip}` : '-';
  $('#infoAp').textContent = `${s.ap.ssid} / ${s.ap.ip} (${s.ap.clients} connected)`;
  $('#infoMac').textContent = s.wifi.mac;

  $('#ledRow').hidden = !s.features.led;
  if (!state.busyLed) $('#ledToggle').checked = !!s.ledOn;
  $('#btnToken').hidden = !s.auth;

  // audio (only when the firmware has it)
  const audioOn = !!s.features.audio;
  $('#audioBox').hidden = !audioOn;
  $('#tabAudio').hidden = !audioOn;
  $('#wavHint').hidden = !audioOn;
  if (audioOn && s.audio) {
    $('#audioNow').textContent = s.audio.playing ? 'Playing: ' + s.audio.file : 'Nothing playing';
    if (document.activeElement !== $('#audioVol')) {
      $('#audioVol').value = s.audio.volume;
      $('#audioVolLabel').textContent = s.audio.volume;
    }
    setBar($('#barAudio'), s.audio.progress);
  }
  if (!audioOn && state.tab === 'audio') selectTab('images');
}

async function refreshStatus() {
  try {
    state.status = await api('/api/status');
    renderStatus(state.status);
    setOnline(true);
  } catch (e) {
    setOnline(false);
  }
}


/* ---------- files ---------- */

const ICONS = { image: '\u{1F5BC}', gif: '\u2728', audio: '\u{1F3B5}', other: '\u{1F4C4}' };

function selectTab(tab) {
  state.tab = tab;
  $$('.tab').forEach(b => b.classList.toggle('active', b.dataset.tab === tab));
  loadFiles(true);
}

async function loadFiles(reset = true) {
  if (state.loading) return;
  state.loading = true;
  if (reset) { state.files = []; state.total = 0; }

  const folder = state.tab;
  const qs = new URLSearchParams({ folder, offset: String(state.files.length), limit: '200' });
  if (state.q) qs.set('q', state.q);

  try {
    const d = await api('/api/files?' + qs);
    if (folder !== state.tab) return;
    state.files = state.files.concat(d.items);
    state.total = d.total;
    renderFiles();
  } catch (e) {
    toast(e.message, 'err');
  } finally {
    state.loading = false;
  }
}

function fileInfo(f) {
  if (f.type === 'gif') return `${fmtBytes(f.size)} - ${Math.round(f.size / FRAME_BYTES)} frames`;
  if (f.type === 'image') return `${fmtBytes(f.size)} - ${f.size === 40964 ? 'landscape' : 'portrait'}`;
  return fmtBytes(f.size);
}

function renderFiles() {
  const list = $('#fileList');
  list.replaceChildren();

  const sorted = state.files.slice().sort((a, b) => a.name.localeCompare(b.name, undefined, { numeric: true, sensitivity: 'base' }));

  if (!sorted.length) {
    list.append(h('li', { class: 'empty', text: state.q ? 'No files match your search.' : 'No files here yet. Upload some below.' }));
  }

  for (const f of sorted) {
    const actions = h('div', { class: 'f-actions' });

    if (f.type === 'image' || f.type === 'gif') {
      actions.append(h('button', { class: 'btn sm primary', text: '\u25B6 Show', onclick: () => playFile(f) }));
      actions.append(h('button', { class: 'btn sm', text: 'Preview', onclick: () => showPreview(f) }));
    } else if (f.type === 'audio') {
      actions.append(h('button', { class: 'btn sm primary', text: '\u25B6 Play', onclick: () => playFile(f) }));
    }
    actions.append(h('a', { class: 'btn sm', text: 'Download', href: f.path, download: f.name }));
    actions.append(h('button', { class: 'btn sm', text: 'Rename', onclick: () => renameFile(f) }));
    actions.append(h('button', { class: 'btn sm danger', text: 'Delete', onclick: () => deleteFile(f) }));

    const ico = (f.type === 'image' || f.type === 'gif')
      ? loadThumb(f)
      : h('div', { class: 'f-ico', text: ICONS[f.type] || ICONS.other });

    list.append(h('li', { class: 'file' },
      ico,
      h('div', { class: 'f-main' },
        h('div', { class: 'f-name', text: f.name, title: f.name }),
        h('div', { class: 'f-sub', text: fileInfo(f) })),
      actions));
  }

  $('#fileCount').textContent = state.total ? `${state.files.length} of ${state.total} files` : '';
  $('#btnMore').hidden = !(state.files.length < state.total);
}

async function playFile(f) {
  try {
    if (f.type === 'audio') await api('/api/audio/play?file=' + enc(f.path));
    else await api('/api/media/play?file=' + enc(f.path));
    toast('Sent to the device', 'ok');
    setTimeout(refreshStatus, 700);
  } catch (e) { toast(e.message, 'err'); }
}

async function deleteFile(f) {
  if (!confirm(`Delete ${f.name}?`)) return;
  try {
    await api('/api/delete?file=' + enc(f.path));
    state.files = state.files.filter(x => x.path !== f.path);
    state.total = Math.max(0, state.total - 1);
    renderFiles();
    toast('Deleted ' + f.name, 'ok');
    refreshStatus();
  } catch (e) { toast(e.message, 'err'); }
}

async function renameFile(f) {
  const dot = f.name.lastIndexOf('.');
  const stem = dot > 0 ? f.name.slice(0, dot) : f.name;
  const to = prompt('New name (the extension stays):', stem);
  if (!to || to.trim() === stem) return;
  try {
    await api(`/api/rename?from=${enc(f.path)}&to=${enc(to.trim())}`);
    toast('Renamed', 'ok');
    loadFiles(true);
  } catch (e) { toast(e.message, 'err'); }
}


/* ---------- preview ---------- */

async function fetchFirstBytes(url, n) {
  const res = await fetch(url, { cache: 'no-store' });
  if (!res.ok) throw new Error('Could not read the file (HTTP ' + res.status + ')');
  const reader = res.body.getReader();
  const out = new Uint8Array(n);
  let got = 0;
  while (got < n) {
    const { done, value } = await reader.read();
    if (done) break;
    const take = Math.min(value.length, n - got);
    out.set(value.subarray(0, take), got);
    got += take;
  }
  try { await reader.cancel(); } catch (e) { /* already closed */ }
  return out.subarray(0, got);
}

async function showPreview(f) {
  const dlg = $('#dlg'), cv = $('#dlgCanvas');
  $('#dlgTitle').textContent = f.name;
  $('#dlgInfo').textContent = 'Loading...';
  dlg.showModal();

  try {
    const isGif = f.type === 'gif';
    const want = isGif ? FRAME_BYTES : f.size;
    const bytes = await fetchFirstBytes(f.path, want);

    let w = IMG_W, hgt = IMG_H, offset = 0;
    if (!isGif && f.size === 40964) { w = 160; hgt = 128; offset = 4; }
    if (bytes.length < offset + w * hgt * 2) throw new Error('File is shorter than expected');

    cv.width = w;
    cv.height = hgt;
    const img = new ImageData(rgb565ToRGBA(bytes, offset, w, hgt), w, hgt);
    cv.getContext('2d').putImageData(img, 0, 0);
    $('#dlgInfo').textContent = isGif ? `First frame - ${Math.round(f.size / FRAME_BYTES)} frames in total`
      : (f.size === 40964 ? 'Landscape picture (the device rotates it)' : 'Portrait picture');
  } catch (e) {
    $('#dlgInfo').textContent = e.message;
  }
}


/* ---------- conversion (in the browser) ---------- */

function readOptions() {
  return {
    fit: $('#optFit').value,
    orient: $('#optOrient').value,
    frameMs: Math.max(20, Number($('#optFrameMs').value) || 80),
  };
}

function newCanvas(w, hgt) {
  const c = document.createElement('canvas');
  c.width = w;
  c.height = hgt;
  return c;
}

/* draw `source` into a tw x th canvas using crop / fit / stretch */
function fitCanvas(source, sw, sh, tw, th, mode) {
  const c = newCanvas(tw, th);
  const g = c.getContext('2d', { willReadFrequently: true });
  g.fillStyle = '#000';
  g.fillRect(0, 0, tw, th);

  if (mode === 'stretch') {
    g.drawImage(source, 0, 0, sw, sh, 0, 0, tw, th);
  } else if (mode === 'fit') {
    const s = Math.min(tw / sw, th / sh);
    const dw = sw * s, dh = sh * s;
    g.drawImage(source, 0, 0, sw, sh, (tw - dw) / 2, (th - dh) / 2, dw, dh);
  } else {
    const s = Math.max(tw / sw, th / sh);
    const cw = tw / s, ch = th / s;
    g.drawImage(source, (sw - cw) / 2, (sh - ch) / 2, cw, ch, 0, 0, tw, th);
  }
  return c;
}

/* 160x128 canvas -> 128x160 canvas, turned 90 degrees (for landscape GIF frames) */
function rotate90(src, clockwise) {
  const c = newCanvas(src.height, src.width);
  const g = c.getContext('2d', { willReadFrequently: true });
  if (clockwise) { g.translate(c.width, 0); g.rotate(Math.PI / 2); }
  else           { g.translate(0, c.height); g.rotate(-Math.PI / 2); }
  g.drawImage(src, 0, 0);
  return c;
}

function rotate180(src) {
  const c = newCanvas(src.width, src.height);
  const g = c.getContext('2d', { willReadFrequently: true });
  g.translate(c.width, c.height);
  g.rotate(Math.PI);
  g.drawImage(src, 0, 0);
  return c;
}

function canvasToRGB565(c) {
  const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
  return rgbaToRGB565(d, c.width, c.height);
}

async function convertImageFile(file, opts) {
  const bmp = await createImageBitmap(file);
  const land = opts.orient !== 'portrait';
  let c = fitCanvas(bmp, bmp.width, bmp.height, land ? 160 : 128, land ? 128 : 160, opts.fit);
  if (bmp.close) bmp.close();

  if (!land) return new Blob([canvasToRGB565(c)]);

  if (opts.orient === 'ccw') c = rotate180(c);          // the device always rotates clockwise
  return new Blob([new Uint8Array([160, 0, 128, 0]), canvasToRGB565(c)]);
}

function frameBytes(image, opts) {
  const land = opts.orient !== 'portrait';
  const w = image.displayWidth || image.width, hgt = image.displayHeight || image.height;
  let c = fitCanvas(image, w, hgt, land ? 160 : 128, land ? 128 : 160, opts.fit);
  if (land) c = rotate90(c, opts.orient === 'cw');
  return canvasToRGB565(c);
}

const tick = () => new Promise(r => setTimeout(r, 0));

async function convertGifFile(file, opts, item) {
  if (!('ImageDecoder' in window)) {
    throw new Error('GIF conversion needs Chrome or Edge. Use all_to_bin.py instead.');
  }

  const dec = new ImageDecoder({ data: await file.arrayBuffer(), type: 'image/gif' });
  await dec.tracks.ready;
  const count = dec.tracks.selectedTrack.frameCount;

  const frames = [];
  let t = 0, nextT = 0;

  for (let i = 0; i < count && frames.length < MAX_GIF_FRAMES; i++) {
    const { image } = await dec.decode({ frameIndex: i });
    const dur = Math.max((image.duration || 100000) / 1000, 10);

    if (t >= nextT) {
      frames.push(frameBytes(image, opts));
      nextT += opts.frameMs;
    }
    image.close();
    t += dur;

    if (i % 4 === 0) {
      item.status(`Converting GIF... ${i + 1}/${count}`);
      await tick();
    }
  }
  dec.close();

  if (!frames.length) throw new Error('No frames could be read from that GIF');
  const blob = new Blob(frames);

  const free = state.status && state.status.sd ? state.status.sd.free : Infinity;
  if (blob.size > free) throw new Error(`The converted GIF is ${fmtBytes(blob.size)} but the card has ${fmtBytes(free)} free`);
  return blob;
}


/* ---------- upload ---------- */

function uploadBlob(blob, name, folder, onProgress) {
  return new Promise((resolve, reject) => {
    const fd = new FormData();
    fd.append('folder', folder);                    // must come before the file
    fd.append('file', blob, name);

    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/upload');
    if (state.token) xhr.setRequestHeader('X-Token', state.token);
    xhr.timeout = 15 * 60 * 1000;

    xhr.upload.onprogress = e => { if (e.lengthComputable) onProgress(e.loaded / e.total); };
    xhr.onload = () => {
      let d = null;
      try { d = JSON.parse(xhr.responseText); } catch (e) { /* not JSON */ }
      if (xhr.status === 200 && d && d.ok) resolve(d);
      else reject(new Error((d && d.error) || `Upload failed (HTTP ${xhr.status})`));
    };
    xhr.onerror = () => reject(new Error('Connection lost during the upload'));
    xhr.ontimeout = () => reject(new Error('The upload timed out'));
    xhr.send(fd);
  });
}

const queue = [];
let running = false;

function addFiles(files) {
  for (const file of files) {
    const bar = h('i');
    const status = h('span', { class: 'q-status', text: 'Waiting...' });
    const li = h('li', { class: 'q-item' },
      h('div', { class: 'q-top' }, h('span', { class: 'q-name', text: file.name, title: file.name }), status),
      h('div', { class: 'bar' }, bar));

    $('#queue').prepend(li);
    queue.push({
      file,
      status: t => { status.textContent = t; },
      progress: p => { bar.style.width = Math.round(p * 100) + '%'; },
      finish: (ok, msg) => { li.classList.add(ok ? 'ok' : 'err'); status.textContent = msg; if (ok) bar.style.width = '100%'; },
    });
  }
  runQueue();
}

async function processFile(item) {
  const f = item.file;
  const ext = (f.name.split('.').pop() || '').toLowerCase();
  const opts = readOptions();
  let blob, name, folder;

  if (ext === 'bin') {
    const kind = routeBin(f.size);
    if (!kind) throw new Error('Not a MAI .bin (pictures are 40960 / 40964 bytes, GIFs a multiple of 40960)');
    blob = f; name = cleanName(f.name, 'bin');
    folder = kind === 'image' ? '/media/images' : '/media/gifs';
  } else if (ext === 'wav') {
    if (!(state.status && state.status.features.audio)) throw new Error('Audio is turned off in the firmware');
    blob = f; name = cleanName(f.name, 'wav'); folder = '/media/audio';
  } else if (['png', 'jpg', 'jpeg', 'webp', 'bmp'].includes(ext)) {
    item.status('Converting...');
    blob = await convertImageFile(f, opts);
    name = cleanName(f.name, 'bin'); folder = '/media/images';
  } else if (ext === 'gif') {
    item.status('Converting GIF...');
    blob = await convertGifFile(f, opts, item);
    name = cleanName(f.name, 'bin'); folder = '/media/gifs';
  } else {
    throw new Error('Unsupported file type');
  }

  item.status('Uploading...');
  const send = () => uploadBlob(blob, name, folder, item.progress);
  let res;
  try {
    res = await send();
  } catch (e) {
    if (e.message === 'unauthorized' && await askToken()) res = await send();
    else throw e;
  }
  item.finish(true, `Saved as ${baseName(res.path)} (${fmtBytes(res.size)})`);
}

async function runQueue() {
  if (running) return;
  running = true;
  while (queue.length) {
    const item = queue.shift();
    try {
      await processFile(item);
    } catch (e) {
      item.finish(false, e.message);
    }
  }
  running = false;
  refreshStatus();
  loadFiles(true);
}


/* ---------- wiring ---------- */

function bind() {
  // tabs, search, paging
  $$('.tab').forEach(b => b.addEventListener('click', () => selectTab(b.dataset.tab)));
  let timer;
  $('#search').addEventListener('input', e => {
    clearTimeout(timer);
    timer = setTimeout(() => { state.q = e.target.value.trim().toLowerCase(); loadFiles(true); }, 300);
  });
  $('#btnMore').addEventListener('click', () => loadFiles(false));

  // screen controls
  $('#btnStop').addEventListener('click', async () => {
    try { await api('/api/media/stop'); toast('Stopped', 'ok'); setTimeout(refreshStatus, 700); }
    catch (e) { toast(e.message, 'err'); }
  });
  $('#btnSlide').addEventListener('click', async () => {
    const qs = new URLSearchParams({
      type: $('#ssType').value,
      interval: String(Math.max(2, Number($('#ssInterval').value) || 6)),
      shuffle: $('#ssShuffle').checked ? '1' : '0',
    });
    try { await api('/api/slideshow/start?' + qs); toast('Slideshow started', 'ok'); setTimeout(refreshStatus, 1200); }
    catch (e) { toast(e.message, 'err'); }
  });

  // device
  $('#ledToggle').addEventListener('change', async e => {
    state.busyLed = true;
    try { await api('/api/led?state=' + (e.target.checked ? 'on' : 'off')); }
    catch (err) { e.target.checked = !e.target.checked; toast(err.message, 'err'); }
    state.busyLed = false;
  });
  $('#btnRefresh').addEventListener('click', () => { refreshStatus(); loadFiles(true); });
  $('#btnRestart').addEventListener('click', async () => {
    if (!confirm('Restart the device?')) return;
    try { await api('/api/restart'); } catch (e) { toast(e.message, 'err'); return; }
    toast('Restarting...', 'ok');
    setOnline(false);
    let tries = 0;
    const wait = setInterval(async () => {
      tries++;
      await refreshStatus();
      if (state.online || tries > 30) { clearInterval(wait); if (state.online) toast('Back online', 'ok'); }
    }, 2000);
  });
  $('#dOta').addEventListener('click', () => $('#dOtaFile').click());
  $('#dOtaFile').addEventListener('change', async () => {
    const f = $('#dOtaFile').files[0]; if (!f) return;
    if (!f.name.toLowerCase().endsWith('.bin')) { toast('Select a .bin firmware file', 'err'); return; }
    if (!confirm('Flash ' + f.name + ' to the device? A bad flash can brick it until USB reflash.')) return;
    try {
      const msg = $('#dOtaMsg'); msg.textContent = 'Uploading...';
      const fd = new FormData(); fd.append('file', f);
      const r = await fetch('/dev/api/ota', { method: 'POST', headers: { 'X-Studio': TOKEN }, body: fd });
      const d = await r.json().catch(() => ({}));
      if (!r.ok || d.ok === false) throw new Error(d.error || ('HTTP ' + r.status));
      msg.textContent = 'Flashed OK - device restarting';
      toast('OTA uploaded, device rebooting', 'ok');
      setTimeout(devRefresh, 3000);
    } catch (e) { $('#dOtaMsg').textContent = ''; toast(e.message, 'err') };
    $('#dOtaFile').value = '';
  });
  $('#btnToken').addEventListener('click', async () => { if (await askToken()) refreshStatus(); });

  // audio
  let volTimer;
  $('#audioVol').addEventListener('input', e => {
    $('#audioVolLabel').textContent = e.target.value;
    clearTimeout(volTimer);
    volTimer = setTimeout(() => api('/api/audio/volume?value=' + e.target.value).catch(err => toast(err.message, 'err')), 200);
  });
  $('#btnAudioStop').addEventListener('click', () => api('/api/audio/stop').catch(e => toast(e.message, 'err')));

  // upload
  const drop = $('#drop'), input = $('#fileInput');
  drop.addEventListener('click', () => input.click());
  drop.addEventListener('keydown', e => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); input.click(); } });
  input.addEventListener('change', () => { addFiles(Array.from(input.files)); input.value = ''; });
  ['dragenter', 'dragover'].forEach(ev => drop.addEventListener(ev, e => { e.preventDefault(); drop.classList.add('over'); }));
  ['dragleave', 'drop'].forEach(ev => drop.addEventListener(ev, e => { e.preventDefault(); drop.classList.remove('over'); }));
  drop.addEventListener('drop', e => addFiles(Array.from(e.dataTransfer.files)));

  // dialog
  $('#dlgClose').addEventListener('click', () => $('#dlg').close());
  $('#dlg').addEventListener('click', e => { if (e.target === $('#dlg')) $('#dlg').close(); });
}

bind();
setOnline(false);
refreshStatus().then(() => loadFiles(true));
setInterval(() => { if (!document.hidden) refreshStatus(); }, 3000);
document.addEventListener('visibilitychange', () => { if (!document.hidden) refreshStatus(); });

}   // end of browser-only code
