'use strict';

const PAGE_SIZE = 40;
let refreshRunning = false;
let fileOffset = 0;

const $ = (id) => document.getElementById(id);

async function apiRequest(url, options = {}) {
  const response = await fetch(url, { cache: 'no-store', ...options });
  if (!response.ok) {
    let detail = `${response.status} ${response.statusText}`;
    try {
      const body = await response.json();
      if (body.error) detail = body.error;
    } catch (_) {}
    throw new Error(detail);
  }
  return response;
}

function formatSize(bytes) {
  const size = Number(bytes) || 0;
  if (size >= 1024 ** 3) return `${(size / 1024 ** 3).toFixed(2)} GB`;
  if (size >= 1024 ** 2) return `${(size / 1024 ** 2).toFixed(2)} MB`;
  if (size >= 1024) return `${(size / 1024).toFixed(1)} KB`;
  return `${size} B`;
}

function makeElement(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

async function updateSystem() {
  try {
    const system = await (await apiRequest('/api/system')).json();
    $('system').textContent = `CPU ${system.cpu} MHz · Free heap ${formatSize(system.ram)} · Flash ${formatSize(system.flash * 1024)} · Uptime ${system.uptime}s`;
    $('connectionStatus').textContent = 'ONLINE';
  } catch (error) {
    $('system').textContent = `Unavailable: ${error.message}`;
    $('connectionStatus').textContent = 'API ERROR';
  }
}

async function updateNetwork() {
  try {
    const network = await (await apiRequest('/api/network')).json();
    $('network').textContent = `SSID ${network.ssid} · IP ${network.ip} · Signal ${network.rssi} dBm`;
  } catch (error) {
    $('network').textContent = `Unavailable: ${error.message}`;
  }
}

async function updateStorage() {
  try {
    const storage = await (await apiRequest('/api/storage')).json();
    if (!storage.ready) {
      $('storageStats').textContent = 'SD card unavailable';
      $('storageBar').style.width = '0%';
      return;
    }
    const percent = storage.total > 0 ? Math.min(100, (storage.used / storage.total) * 100) : 0;
    $('storageStats').textContent = `${formatSize(storage.used)} used · ${formatSize(storage.free)} free · ${formatSize(storage.total)} total`;
    $('storageBar').style.width = `${percent.toFixed(1)}%`;
  } catch (error) {
    $('storageStats').textContent = `Unavailable: ${error.message}`;
  }
}

async function fetchFilesPage(offset) {
  const response = await apiRequest(`/api/files?offset=${offset}&limit=${PAGE_SIZE}`);
  const page = await response.json();
  if (!Array.isArray(page)) throw new Error('Invalid /api/files response');
  return page;
}

function makeFileCard(file, showControls) {
  const card = makeElement('article', 'file-card');
  const icon = file.type === 'gif' ? '🎞' : file.type === 'image' ? '🖼' : file.type === 'audio' ? '♫' : '📄';
  card.appendChild(makeElement('div', 'file-title', `${icon} ${file.name}`));
  card.appendChild(makeElement('div', 'file-meta', `${file.type.toUpperCase()} · ${formatSize(file.size)} · ${file.path}`));

  if (showControls) {
    const actions = makeElement('div', 'file-actions');
    if (file.type === 'image' || file.type === 'gif') {
      const play = makeElement('button', 'button button-secondary', '▶ Play');
      play.type = 'button';
      play.addEventListener('click', () => playMedia(file.path));
      actions.appendChild(play);
    }
    if (file.type === 'audio') {
      const audio = makeElement('button', 'button button-secondary', '♫ Audio disabled');
      audio.type = 'button';
      audio.disabled = true;
      actions.appendChild(audio);
    }
    const remove = makeElement('button', 'button button-danger', 'Delete');
    remove.type = 'button';
    remove.addEventListener('click', () => deleteFile(file.path));
    actions.appendChild(remove);
    card.appendChild(actions);
  }
  return card;
}

async function updateFiles() {
  try {
    const files = await fetchFilesPage(fileOffset);
    // If the final item on a page was deleted, step back to the previous page.
    if (files.length === 0 && fileOffset > 0) {
      fileOffset = Math.max(0, fileOffset - PAGE_SIZE);
      return updateFiles();
    }

    const mediaFiles = files.filter((file) => file.type === 'image' || file.type === 'gif');
    const mediaList = $('mediaList');
    const fileList = $('files');
    mediaList.replaceChildren();
    fileList.replaceChildren();

    if (mediaFiles.length === 0) mediaList.appendChild(makeElement('p', 'muted compact', 'No images or GIFs on this page.'));
    for (const file of mediaFiles) mediaList.appendChild(makeFileCard(file, true));

    if (files.length === 0) fileList.appendChild(makeElement('p', 'muted compact', 'No files found on the SD card.'));
    for (const file of files) fileList.appendChild(makeFileCard(file, true));

    const first = files.length ? fileOffset + 1 : 0;
    const last = fileOffset + files.length;
    $('filePageInfo').textContent = files.length ? `Files ${first}–${last}` : 'No files';
    $('previousPageButton').disabled = fileOffset === 0;
    $('nextPageButton').disabled = files.length < PAGE_SIZE;
  } catch (error) {
    $('mediaList').textContent = `Could not load media: ${error.message}`;
    $('files').textContent = `Could not load files: ${error.message}`;
    $('filePageInfo').textContent = 'Page unavailable';
    $('previousPageButton').disabled = fileOffset === 0;
    $('nextPageButton').disabled = true;
  }
}

async function updateMediaStatus() {
  try {
    const status = await (await apiRequest('/api/media/status')).json();
    if (status.playing) {
      $('mediaStatus').textContent = `Playing ${status.type}: ${status.file}`;
    } else if (status.type === 'image' && status.file) {
      $('mediaStatus').textContent = `Showing image: ${status.file}`;
    } else {
      $('mediaStatus').textContent = 'No media is currently displayed.';
    }
  } catch (error) {
    $('mediaStatus').textContent = `Status unavailable: ${error.message}`;
  }
}

async function playMedia(path) {
  try {
    await apiRequest(`/api/media/play?file=${encodeURIComponent(path)}`, { method: 'POST' });
    $('mediaStatus').textContent = `Play request queued: ${path}`;
    await new Promise((resolve) => setTimeout(resolve, 180));
    await updateMediaStatus();
  } catch (error) {
    alert(`Could not play media: ${error.message}`);
  }
}

async function stopMedia() {
  try {
    await apiRequest('/api/media/stop', { method: 'POST' });
    $('mediaStatus').textContent = 'Stop request queued.';
    await new Promise((resolve) => setTimeout(resolve, 120));
    await updateMediaStatus();
  } catch (error) {
    alert(`Could not stop media: ${error.message}`);
  }
}

async function uploadFile() {
  const input = $('uploadFile');
  const folder = $('uploadFolder').value;
  const file = input.files && input.files[0];
  if (!file) {
    alert('Choose a file first.');
    return;
  }
  if (file.size > 8 * 1024 * 1024) {
    alert('The current firmware upload limit is 8 MiB.');
    return;
  }

  const form = new FormData();
  form.append('file', file, file.name);
  $('uploadButton').disabled = true;
  $('uploadStatus').textContent = `Uploading ${file.name}…`;
  try {
    await apiRequest(`/api/upload?folder=${encodeURIComponent(folder)}`, { method: 'POST', body: form });
    $('uploadStatus').textContent = `Uploaded ${file.name} to ${folder}.`;
    input.value = '';
    await updateFiles();
    await updateStorage();
  } catch (error) {
    $('uploadStatus').textContent = `Upload failed: ${error.message}`;
  } finally {
    $('uploadButton').disabled = false;
  }
}

async function deleteFile(path) {
  if (!confirm(`Delete ${path}?`)) return;
  try {
    await apiRequest(`/api/delete?file=${encodeURIComponent(path)}`, { method: 'POST' });
    await new Promise((resolve) => setTimeout(resolve, 150));
    await updateFiles();
    await updateStorage();
  } catch (error) {
    alert(`Delete failed: ${error.message}`);
  }
}

async function toggleLED() {
  try {
    await apiRequest('/api/led', { method: 'POST' });
  } catch (error) {
    alert(`LED command failed: ${error.message}`);
  }
}

async function restartDevice() {
  if (!confirm('Restart MAI Core?')) return;
  try {
    await apiRequest('/api/restart', { method: 'POST' });
    $('connectionStatus').textContent = 'RESTARTING';
  } catch (error) {
    alert(`Restart command failed: ${error.message}`);
  }
}

async function updateAll() {
  if (refreshRunning) return;
  refreshRunning = true;
  try {
    await Promise.all([updateSystem(), updateNetwork(), updateStorage(), updateFiles(), updateMediaStatus()]);
  } finally {
    refreshRunning = false;
  }
}

$('stopMediaButton').addEventListener('click', stopMedia);
$('refreshButton').addEventListener('click', updateAll);
$('previousPageButton').addEventListener('click', () => { fileOffset = Math.max(0, fileOffset - PAGE_SIZE); updateFiles(); });
$('nextPageButton').addEventListener('click', () => { fileOffset += PAGE_SIZE; updateFiles(); });
$('uploadButton').addEventListener('click', uploadFile);
$('ledButton').addEventListener('click', toggleLED);
$('restartButton').addEventListener('click', restartDevice);

updateAll();
setInterval(updateAll, 5000);
