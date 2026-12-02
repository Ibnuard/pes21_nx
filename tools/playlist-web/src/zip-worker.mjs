import { Zip, ZipPassThrough } from '../vendor/fflate.js';

self.onmessage = async ({ data: files }) => {
  try {
    const parts = [];
    const archive = new Zip((error, data, final) => {
      if (error) throw error;
      parts.push(data);
      if (final) self.postMessage({ blob: new Blob(parts, { type: 'application/zip' }) });
    });
    for (const file of files) {
      const entry = new ZipPassThrough(file.name);
      archive.add(entry);
      const reader = file.blob.stream().getReader();
      for (;;) {
        const { done, value } = await reader.read();
        if (done) break;
        entry.push(value);
      }
      entry.push(new Uint8Array(), true);
    }
    archive.end();
  } catch { self.postMessage({ error: 'ZIP gagal dibuat. Unduh MP3 satu per satu.' }); }
};
