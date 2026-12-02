export const MAX_FILES = 128;
export const MAX_INPUT_BYTES = 128 * 1024 * 1024;
export const MAX_RESULTS_BYTES = 192 * 1024 * 1024;

export function outputName(input, used = new Set()) {
  let stem = input.replace(/\.[^.]*$/, '').replace(/[<>:"/\\|?*\u0000-\u001f]/g, '_');
  const encoder = new TextEncoder();
  let bounded = '';
  for (const char of stem) {
    if (encoder.encode(bounded + char).length > 210) break;
    bounded += char;
  }
  stem = bounded.replace(/[ .]+$/, '') || 'Audio';
  for (let i = 1; ; i++) {
    const name = `${stem} - FNX${i === 1 ? '' : ` (${i})`}.mp3`;
    if (!used.has(name.toLowerCase())) return name;
  }
}

export function validateProfile(data) {
  let offset = 0;
  if (data[0] === 73 && data[1] === 68 && data[2] === 51) {
    if (data.length < 10 || [...data.subarray(6, 10)].some(n => n & 128)) {
      throw new Error('Header MP3 tidak valid.');
    }
    offset = 10 + [...data.subarray(6, 10)].reduce((size, n) => size * 128 + n, 0);
    if (data[3] === 4 && data[5] & 16) offset += 10;
  }
  for (let i = 0; i < 2; i++) {
    if (offset + 4 > data.length) throw new Error('Hasil MP3 kosong atau terpotong.');
    const frame = new DataView(data.buffer, data.byteOffset + offset, 4).getUint32(0);
    if (frame >>> 21 !== 0x7ff || (frame >>> 19 & 3) !== 3 ||
        (frame >>> 17 & 3) !== 1 || (frame >>> 12 & 15) !== 11 ||
        (frame >>> 10 & 3) !== 1 || (frame >>> 6 & 3) === 3) {
      throw new Error('Hasil bukan MP3 stereo 48 kHz / 192 kb/s.');
    }
    offset += 576 + (frame >>> 9 & 1);
  }
  if (offset > data.length) throw new Error('Frame MP3 terpotong.');
}

export function inputProblem(file) {
  if (!file.size) return 'File kosong.';
  if (file.size > MAX_INPUT_BYTES) return 'Maksimal 128 MB per file di versi web.';
  return '';
}

export function formatSize(bytes) {
  return bytes < 1024 * 1024 ? `${Math.max(1, Math.round(bytes / 1024))} KB` : `${(bytes / 1024 / 1024).toFixed(1)} MB`;
}

export function errorMessage(error, logs = []) {
  const detail = `${error?.message || error}\n${logs.join('\n')}`;
  if (/matches no streams|does not contain any stream/i.test(detail)) return 'File ini tidak memiliki audio.';
  if (/memory|out of bounds|allocation/i.test(detail)) return 'Memori browser tidak cukup. Coba file lebih kecil atau converter EXE.';
  if (/fetch|network|load|import/i.test(detail)) return 'Mesin konversi belum termuat. Periksa koneksi internet, lalu coba lagi.';
  if (/timeout|batas waktu/i.test(detail)) return 'Proses terlalu lama. Coba file lebih kecil atau converter EXE.';
  if (/Invalid data|Error opening|Decoder|decoding|Invalid argument/i.test(detail)) return 'Audio rusak atau formatnya belum didukung. File lain tetap bisa diproses.';
  return error instanceof Error ? error.message : 'Audio gagal diproses. Coba file lain atau converter EXE.';
}
