# FootballNX Playlist Web

Static HTML/CSS/ES modules. Audio conversion, full decode verification, preview,
and ZIP creation run in browser workers. No backend, upload API, analytics,
database, account, or secret is required by the application.

```powershell
npm ci
npm test
npm run build
npm run preview
```

Open the printed localhost URL. Deploy **the contents of `dist/`** to any
ordinary HTTP(S) static host; relative URLs also support a subdirectory.
The preview server only serves files and is not part of the deployed app.
Opening `index.html` using `file://` cannot run module workers.

The small MIT JavaScript wrapper, fonts and ZIP library are copied from pinned
npm packages during build. Only when the user presses Convert, the browser
downloads the single-thread `@ffmpeg/core@0.12.10` ESM JavaScript and WASM
(about 32 MB) from jsDelivr. It does not need cross-origin isolation headers.
An internet connection is necessary for engine loading; this is not an offline
PWA. Only version-pinned engine GET requests leave the app; media is never
uploaded. No API is contacted for selecting, converting or downloading media.

The generated MP3 profile matches the Windows converter: MPEG-1 Layer III,
48 kHz, two channels, 192 kb/s CBR, ID3v2.3. The first audio stream is used;
video/cover art/metadata are excluded. The app checks actual MPEG headers and
decodes the complete output before publishing a download. Input extensions
are not trusted; AAC/MP4 named `.mp3` still works if its content is supported.

Limits: 128 MiB per input, 128 files, 192 MiB retained outputs. The engine
processes one file at a time, frees temporary input/output after each file,
and terminates its worker on cancellation. The output cap is checked after
encoding as well: a large result is rejected, and temporary memory released.
Use the desktop converter for oversized inputs. Browser resources and codecs
still limit which media can be processed. Pending selections and results are
memory-only and disappear when the tab is closed or refreshed.

The main action stays at the bottom of the viewport on desktop and mobile.
Adding files never starts conversion. Errors are isolated per file; completed
files are skipped when retrying. Cancellation retains previous successes.
ZIP generation uses a separate worker with stored MP3 entries (no redundant
compression), and cancellation also terminates that worker.

`npm test` covers profile validation and filenames. `npm run test:browser`
performs real Chromium conversions using synthetic media, verifies download
profiles and full native decode, cancellation/retry, no auto conversion, ZIP,
and desktop/mobile layout. It requires Chrome, Python with imageio-ffmpeg,
and internet for the initial pinned WASM download.
