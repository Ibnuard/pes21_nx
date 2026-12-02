import { FFmpeg } from '../vendor/ffmpeg/index.js';
import { validateProfile, errorMessage } from './profile.mjs';

// Single-thread WASM needs neither SharedArrayBuffer nor special host headers.
// The only remote requests are GETs for these version-pinned engine assets.
const CORE = 'https://cdn.jsdelivr.net/npm/@ffmpeg/core@0.12.10/dist/esm/';
const COMMON = ['-hide_banner', '-loglevel', 'warning', '-xerror', '-nostats',
  '-protocol_whitelist', 'file,pipe', '-err_detect', 'explode', '-threads', '1'];

export class AudioEngine {
  constructor() {
    this.ffmpeg = null;
    this.urls = [];
    this.controller = null;
    this.touch = () => {};
    this.logs = [];
    this.progress = () => {};
    this.stage = '';
    this.seconds = 0;
  }

  async guarded(operation, limit = 180000) {
    let timer;
    const previous = this.touch;
    const timeout = new Promise((_, reject) => {
      this.touch = () => {
        clearTimeout(timer);
        timer = setTimeout(() => {
          this.ffmpeg?.terminate();
          this.ffmpeg = null;
          reject(new Error('Proses melewati batas waktu.'));
        }, limit);
      };
      this.touch();
    });
    try { return await Promise.race([operation(), timeout]); }
    finally { clearTimeout(timer); this.touch = previous; }
  }

  async load(progress) {
    this.progress = progress;
    if (this.ffmpeg?.loaded) return;
    if (!globalThis.WebAssembly || !globalThis.Worker) throw new Error('Browser ini belum mendukung konversi. Buka di Chrome, Edge, Firefox, atau Safari terbaru.');
    this.controller = new AbortController();
    const signal = this.controller.signal;
    this.ffmpeg = new FFmpeg();
    const ffmpeg = this.ffmpeg;
    ffmpeg.on('log', ({ message }) => {
      this.touch();
      this.logs.push(message);
      if (this.logs.length > 30) this.logs.shift();
    });
    ffmpeg.on('progress', ({ progress: ratio, time }) => {
      this.touch();
      this.seconds = Math.max(this.seconds, time / 1000000 || 0);
      this.progress({ stage: this.stage, ratio: Math.max(0, Math.min(.99, ratio || 0)), seconds: this.seconds });
    });
    try {
      progress({ stage: 'load', ratio: 0 });
      await this.guarded(async () => {
        if (!this.urls.length) {
          for (const [name, type] of [['ffmpeg-core.js', 'text/javascript'], ['ffmpeg-core.wasm', 'application/wasm']]) {
            const response = await fetch(CORE + name, { signal, credentials: 'omit', referrerPolicy: 'no-referrer' });
            if (!response.ok) throw new Error('Engine fetch failed.');
            const reader = response.body.getReader();
            const parts = [];
            let received = 0;
            const total = Number(response.headers.get('content-length'));
            for (;;) {
              const { done, value } = await reader.read();
              if (done) break;
              parts.push(value);
              received += value.byteLength;
              this.touch();
              progress({ stage: 'load', ratio: total ? Math.min(.95, received / total) : 0, bytes: received });
            }
            this.urls.push(URL.createObjectURL(new Blob(parts, { type })));
          }
        }
        signal.throwIfAborted();
        await ffmpeg.load({ coreURL: this.urls[0], wasmURL: this.urls[1] });
      });
    } catch (error) {
      ffmpeg.terminate();
      this.ffmpeg = null;
      this.urls.forEach(url => URL.revokeObjectURL(url));
      this.urls = [];
      throw error;
    }
  }

  async convert(file, progress) {
    await this.load(progress);
    const ffmpeg = this.ffmpeg;
    this.progress = progress;
    this.logs = [];
    // Internal paths never contain a user's filename or URL.
    const input = 'input.media', output = 'output.mp3';
    try {
      this.stage = 'read';
      progress({ stage: 'read', ratio: 0 });
      await this.guarded(async () => ffmpeg.writeFile(input, new Uint8Array(await file.arrayBuffer())));
      this.stage = 'convert';
      this.seconds = 0;
      progress({ stage: this.stage, ratio: 0 });
      const code = await this.guarded(() => ffmpeg.exec([...COMMON, '-i', input, '-map', '0:a:0',
        '-vn', '-sn', '-dn', '-map_metadata', '-1', '-c:a', 'libmp3lame', '-ar', '48000',
        '-ac', '2', '-b:a', '192k', '-id3v2_version', '3', '-write_xing', '1', '-f', 'mp3', output], 600000));
      if (code) throw new Error('Audio gagal dikonversi atau melewati batas waktu.');
      const data = await this.guarded(() => ffmpeg.readFile(output));
      validateProfile(data);
      this.stage = 'verify';
      this.seconds = 0;
      progress({ stage: this.stage, ratio: 0 });
      const verified = await this.guarded(() => ffmpeg.exec([...COMMON, '-i', output, '-map', '0:a:0',
        '-vn', '-sn', '-dn', '-c:a', 'pcm_s16le', '-f', 'null', '-'], 600000));
      if (verified) throw new Error('Hasil MP3 gagal diverifikasi.');
      return new Blob([data], { type: 'audio/mpeg' });
    } catch (error) {
      throw new Error(errorMessage(error, this.logs));
    } finally {
      if (ffmpeg.loaded) await Promise.allSettled([ffmpeg.deleteFile(input), ffmpeg.deleteFile(output)]);
    }
  }

  cancel() {
    this.controller?.abort();
    this.ffmpeg?.terminate();
    this.ffmpeg = null;
  }

  dispose() {
    this.cancel();
    this.urls.forEach(url => URL.revokeObjectURL(url));
    this.urls = [];
  }
}
