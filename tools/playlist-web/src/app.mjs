import { AudioEngine } from './engine.mjs';
import { MAX_FILES, MAX_RESULTS_BYTES, inputProblem, outputName, formatSize, errorMessage } from './profile.mjs';

const $ = id => document.getElementById(id);
const engine = new AudioEngine();
let files = [], busy = false, cancelled = false, active = null, zipWorker = null;
let nextId = 1;

function notice(message = '') { $('notice').textContent = message; $('notice').hidden = !message; }
function status(title, detail = '', mode = '') {
  $('status-text').textContent = title;
  $('status-detail').textContent = detail;
  $('status-dot').className = `status-dot ${mode}`;
}
function pending() { return files.filter(file => file.state !== 'ready' && !file.invalid); }
function ready() { return files.filter(file => file.state === 'ready'); }
function updateControls() {
  $('file-count').textContent = String(files.length).padStart(2, '0');
  $('queue-empty').hidden = files.length > 0;
  $('add-button').disabled = busy || files.length >= MAX_FILES;
  $('file-input').disabled = busy;
  $('clear-button').disabled = busy || !files.length;
  $('convert-button').hidden = busy;
  $('convert-button').disabled = !pending().length;
  $('cancel-button').hidden = !busy;
  $('zip-button').hidden = !ready().length || busy;
  document.querySelectorAll('[data-remove]').forEach(button => { button.disabled = busy; });
}
function trackView(file) {
  const row = document.createElement('li');
  row.className = `track ${file.state}`;
  row.id = `track-${file.id}`;
  const number = document.createElement('span');
  number.className = 'track-number'; number.textContent = String(files.indexOf(file) + 1).padStart(2, '0');
  const main = document.createElement('div'); main.className = 'track-main';
  const name = document.createElement('div'); name.className = 'track-name'; name.textContent = file.source.name; name.title = file.source.name;
  const meta = document.createElement('div'); meta.className = 'track-meta';
  const size = document.createElement('span'); size.textContent = formatSize(file.source.size);
  const state = document.createElement('span'); state.className = 'track-state'; state.textContent = file.message;
  meta.append(size, state); main.append(name, meta);
  const actions = document.createElement('div'); actions.className = 'track-actions';
  if (file.state === 'ready') {
    const play = document.createElement('button'); play.className = 'icon-button'; play.textContent = '▷'; play.title = 'Dengarkan hasil'; play.setAttribute('aria-label', `Dengarkan ${file.name}`);
    play.addEventListener('click', () => {
      let audio = main.querySelector('audio');
      if (!audio) { audio = document.createElement('audio'); audio.controls = true; audio.preload = 'none'; audio.src = file.url; audio.setAttribute('aria-label', `Preview ${file.name}`); main.append(audio); }
      document.querySelectorAll('audio').forEach(other => { if (other !== audio) other.pause(); });
      if (audio.paused) audio.play().catch(() => {}); else audio.pause();
    });
    const download = document.createElement('a'); download.href = file.url; download.download = file.name; download.className = 'icon-button'; download.textContent = '↓'; download.title = 'Unduh MP3'; download.setAttribute('aria-label', `Unduh ${file.name}`);
    actions.append(play, download);
  }
  const remove = document.createElement('button'); remove.textContent = '×'; remove.className = 'icon-button'; remove.dataset.remove = file.id; remove.title = 'Hapus dari antrean'; remove.setAttribute('aria-label', `Hapus ${file.source.name}`); remove.disabled = busy;
  remove.addEventListener('click', () => { if (busy) return; if (file.url) URL.revokeObjectURL(file.url); files = files.filter(item => item !== file); render(); if (!files.length) status('Siap saat kamu siap.', 'Tambahkan file untuk mulai.'); });
  actions.append(remove); row.append(number, main, actions); return row;
}
function render() { $('queue').replaceChildren(...files.map(trackView)); updateControls(); }
function refresh(file) { $(`track-${file.id}`)?.replaceWith(trackView(file)); updateControls(); }
function addFiles(list) {
  if (busy) return;
  let skipped = 0;
  const seen = new Set(files.map(item => `${item.source.name}:${item.source.size}:${item.source.lastModified}`));
  for (const source of list) {
    const key = `${source.name}:${source.size}:${source.lastModified}`;
    if (seen.has(key)) continue;
    if (files.length >= MAX_FILES) { skipped++; continue; }
    const invalid = inputProblem(source);
    files.push({ id: nextId++, source, state: invalid ? 'error' : 'pending', message: invalid || 'Menunggu', invalid });
    seen.add(key);
  }
  notice(skipped ? `${skipped} file tidak ditambahkan. Batas antrean adalah 128 lagu.` : '');
  render();
  status(`${files.length} file di antrean.`, 'Klik Convert ke MP3 untuk memulai.');
}
function showProgress(file, event, index, count) {
  if (cancelled) return;
  const labels = { load: 'Menyiapkan mesin konversi', read: 'Membaca file', convert: 'Mengonversi', verify: 'Memverifikasi MP3' };
  const label = labels[event.stage] || 'Memproses';
  const percent = Math.round((event.ratio || 0) * 100);
  const detail = event.stage === 'load' ? 'Pemuatan awal sekitar 32 MB. Lagu tetap di perangkatmu.' : `${index + 1}/${count} · ${file.source.name}`;
  status(label + (event.stage === 'convert' || event.stage === 'verify' ? ` · ${percent}%` : ''), detail, 'busy');
  $('progress').hidden = false;
  if (event.stage === 'read') $('progress').removeAttribute('value'); else $('progress').value = percent;
  file.message = label;
  const line = $(`track-${file.id}`)?.querySelector('.track-state'); if (line) line.textContent = label;
}
async function convert() {
  if (busy || !pending().length) return;
  busy = true; cancelled = false; notice(); updateControls();
  const batch = pending();
  try {
    await engine.load(event => showProgress(batch[0], event, 0, batch.length));
    for (let index = 0; index < batch.length && !cancelled; index++) {
      const file = batch[index];
      const usedBytes = ready().reduce((sum, item) => sum + item.blob.size, 0);
      if (usedBytes >= MAX_RESULTS_BYTES) { notice('Antrean hasil mencapai 192 MB. Unduh dan hapus hasil sebelum lanjut.'); break; }
      active = file; file.state = 'active'; file.message = 'Menyiapkan'; refresh(file);
      try {
        const blob = await engine.convert(file.source, event => showProgress(file, event, index, batch.length));
        if (cancelled) break;
        if (usedBytes + blob.size > MAX_RESULTS_BYTES) throw new Error('Ruang hasil browser mencapai 192 MB. Unduh dan hapus hasil sebelumnya, lalu coba lagi.');
        file.name = outputName(file.source.name, new Set(ready().map(item => item.name.toLowerCase())));
        file.blob = blob; file.url = URL.createObjectURL(blob); file.state = 'ready'; file.message = `Siap · ${formatSize(blob.size)}`;
      } catch (error) {
        file.state = cancelled ? 'cancelled' : 'error'; file.message = cancelled ? 'Dibatalkan · bisa dicoba lagi' : error.message;
      } finally {
        if (cancelled && file.state === 'active') { file.state = 'cancelled'; file.message = 'Dibatalkan · bisa dicoba lagi'; }
        refresh(file); active = null;
      }
    }
  } catch (error) {
    if (!cancelled) notice(errorMessage(error));
  } finally {
    busy = false; active = null; $('progress').hidden = true; updateControls();
    const count = ready().length;
    status(cancelled ? 'Konversi dibatalkan.' : count ? `${count} MP3 siap untuk playlist.` : 'Belum ada hasil MP3.', count ? 'Unduh hasil sebelum menutup halaman.' : 'Periksa antrean, lalu klik Convert untuk mencoba lagi.', count ? 'ready' : '');
  }
}
async function downloadZip() {
  if (busy || !ready().length) return;
  busy = true; cancelled = false; updateControls(); notice();
  status('Menyiapkan ZIP…', 'Hasil MP3 tetap bisa diunduh satu per satu.', 'busy');
  try {
    const blob = await new Promise((resolve, reject) => {
      const worker = new Worker(new URL('./zip-worker.mjs', import.meta.url), { type: 'module' });
      zipWorker = { worker, reject };
      worker.onmessage = ({ data }) => data.error ? reject(new Error(data.error)) : resolve(data.blob);
      worker.onerror = () => reject(new Error('ZIP gagal dibuat. Unduh MP3 satu per satu.'));
      worker.postMessage(ready().map(file => ({ name: file.name, blob: file.blob })));
    });
    const url = URL.createObjectURL(blob);
    const link = document.createElement('a'); link.href = url; link.download = 'FootballNX-Playlist.zip'; document.body.append(link); link.click(); link.remove();
    setTimeout(() => URL.revokeObjectURL(url), 60000);
    status('ZIP siap diunduh.', 'Ekstrak ZIP, lalu salin MP3 ke folder playlist di SD card.', 'ready');
  } catch (error) { if (!cancelled) notice(error.message); status(cancelled ? 'Pembuatan ZIP dibatalkan.' : 'Unduh MP3 satu per satu.', 'Hasil konversi tetap tersedia.'); }
  finally { zipWorker?.worker.terminate(); zipWorker = null; busy = false; updateControls(); }
}
$('add-button').addEventListener('click', () => $('file-input').click());
$('file-input').addEventListener('change', event => { addFiles(event.target.files); event.target.value = ''; });
$('clear-button').addEventListener('click', () => { if (busy) return; files.forEach(file => { if (file.url) URL.revokeObjectURL(file.url); }); files = []; notice(); render(); status('Siap saat kamu siap.', 'Tambahkan file untuk mulai.'); });
$('convert-button').addEventListener('click', convert);
$('cancel-button').addEventListener('click', () => { cancelled = true; engine.cancel(); if (zipWorker) { zipWorker.worker.terminate(); zipWorker.reject(new Error('Dibatalkan.')); } status('Membatalkan…', 'Hasil yang sudah selesai tetap tersedia.'); });
$('zip-button').addEventListener('click', downloadZip);
for (const [button, dialog] of [['help-button', 'help-dialog'], ['about-button', 'about-dialog']]) {
  $(button).addEventListener('click', () => $(dialog).showModal());
  $(dialog).addEventListener('click', event => { if (event.target === $(dialog)) { const box = $(dialog).getBoundingClientRect(); if (event.clientX < box.left || event.clientX > box.right || event.clientY < box.top || event.clientY > box.bottom) $(dialog).close(); } });
}
for (const type of ['dragover', 'drop']) window.addEventListener(type, event => { event.preventDefault(); });
$('drop-zone').addEventListener('dragover', event => { event.preventDefault(); if (!busy) $('drop-zone').classList.add('dragover'); });
$('drop-zone').addEventListener('dragleave', () => $('drop-zone').classList.remove('dragover'));
$('drop-zone').addEventListener('drop', event => { event.preventDefault(); $('drop-zone').classList.remove('dragover'); addFiles(event.dataTransfer.files); });
window.addEventListener('beforeunload', event => { if (busy || ready().length) { event.preventDefault(); event.returnValue = ''; } });
window.addEventListener('pagehide', () => { engine.dispose(); zipWorker?.worker.terminate(); });
if (location.protocol === 'file:') notice('Buka converter lewat alamat web HTTP/HTTPS. File HTML yang dibuka langsung tidak dapat menjalankan mesin konversi.');
render();
