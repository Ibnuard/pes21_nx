# FootballNX Playlist Converter 1.0.0

## Browser version

The companion [Playlist Web](../tools/playlist-web/README.md) is a static
HTML/JS site with local WebAssembly conversion, MP3 verification, previews,
and ZIP downloads. It uses the same output audio profile below without an
upload API or conversion backend. Engine loading requires internet; media
is processed only on the user's device. Limits are 128 MiB per file, 128
files, and 192 MiB retained output. The converter EXE remains suitable for
larger inputs.

On 3 November 2026, Chrome desktop tests verified actual WAV and mislabeled
AAC/MP4 conversion with independent full native decoding, silent/corrupt input
handling, ZIP contents, cancel/retry, and no conversion before confirmation.
Controls fit 1024x576, 390x844 and 320x568 viewports. Recorded external traffic
consisted only of GET requests for the two pinned jsDelivr engine files;
there were no uploads or browser script errors. These are desktop Chrome
checks, not physical Android/iOS validation.

## Windows version

The Windows x64 converter turns supported local audio/video files into actual
MPEG-1 Layer III audio: 48 kHz, stereo, constant 192 kbit/s. This is the MP3
profile validated for the menu playlist in [v122](CUSTOM_PLAYLIST_V122.md).
It handles MP4/AAC content incorrectly named `.mp3` by probing the contents.
Renaming a suffix is never used as conversion.

## User workflow

1. Extract the converter ZIP and run `FootballNX-Playlist-Converter.exe`.
2. Add audio/video files and choose the output folder.
3. Select **Convert to MP3** and wait for **Siap**.
4. Copy the resulting MP3 files into `switch/pes21_nx/playlist/` on the SD card.
5. Enable Custom Playlist in Settings, or switch OFF then ON to rescan.

The Windows executable includes Python, Tk and the audio decoder. It works
offline without an installed codec pack or Python. Conversion handles the
first audio stream in a file. Common inputs include AAC/M4A/MP4, MP3, WAV,
FLAC, Vorbis/OGG, Opus, WMA and audio in MKV/WebM/MOV/AVI containers. Support
depends on the actual codec. Documents, silent videos, damaged files and
protected media do not become playable audio and receive a clear failure.
Converting cannot restore audio detail lost by an earlier lossy encode.

The GUI supports a queue, per-file progress, cancellation, result status and
an output-folder shortcut. It remains responsive while a worker runs the
decoder. Cancel and window close stop the child process and discard unfinished
output; completed conversions remain available. A failed file does not stop
the rest of the queue.

Sources are never modified. Outputs use `Original name - FNX.mp3`, followed
by a number when necessary. Exclusive creation protects existing files,
including when the output folder is the source folder. Names are bounded to
the game's 256-byte UTF-8 filename buffer. The game scans up to 128 MP3 files
from the playlist directory itself, not nested directories.

## Conversion and verification boundary

`tools/playlist_converter.py` is shared by the GUI and CLI. It invokes FFmpeg
without a command shell, so Unicode, spaces and shell punctuation in paths are
literal filenames. Only local file/pipe protocols are enabled. No uploads,
web downloads or backend APIs are used at runtime.

The first pass decodes audio and encodes MP3 using LAME; cover art and other
streams are omitted. A second pass checks actual MPEG headers and fully
decodes the result with error escalation. Only valid, nonempty output is
published. Temporary files are removed on failure or cancellation. The
verification checks file compatibility and decode integrity, not the artistic
quality of the original recording or a guarantee for every Switch setup.

Both process output pipes are drained, decoder errors are bounded, and a
120-second no-progress watchdog handles a stalled child. Decoder subprocesses
use `CREATE_NO_WINDOW` on Windows. The GUI remains on the main thread; its
worker communicates through a queue and never manipulates Tk widgets.

The CLI is useful for automation and for checking the frozen executable:

```powershell
$run = Start-Process -FilePath '.\FootballNX-Playlist-Converter.exe' `
  -ArgumentList '--convert "D:\Music\track.m4a" --output "D:\Music\FNX" --report "D:\Music\result.json"' `
  -Wait -PassThru -WindowStyle Hidden
$run.ExitCode
```

The EXE is windowed, so use `--report` for UTF-8 JSON results. Exit code 0
means every file succeeded; 1 means at least one conversion failed or was
cancelled; 2 indicates setup/report failure. Running from source prints the
same results to stdout. `--ffmpeg PATH` explicitly chooses a replacement
decoder; the release otherwise uses its bundled build.

## Reproducible audio backend and licenses

The release uses our unmodified **FFmpeg 7.1** source build with native audio
decoders and **LAME 3.100**. GPL and nonfree components are not enabled.
FFmpeg's effective license is LGPL 2.1 or later; LAME ships its own GNU
Library General Public License. The separate FFmpeg process is not linked
into the Python application.

The source archives are pinned, shipped with the release, and obtained from:

| Archive | Upstream | SHA-256 |
|---|---|---|
| `ffmpeg-n7.1.tar.gz` | [FFmpeg n7.1](https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/refs/tags/n7.1) | `7ddad2d992bd250a6c56053c26029f7e728bebf0f37f80cf3f8a0e6ec706431a` |
| `lame-3.100.tar.gz` | [LAME 3.100](https://downloads.sourceforge.net/project/lame/lame/3.100/lame-3.100.tar.gz) | `ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e` |

Extract both archives into a temporary path without spaces, then run
`scripts/build-playlist-audio-backend.sh` with w64devkit's `sh.exe` from that
directory. `FNX_W64DEVKIT` can override the toolchain's `bin` path. This builds
static LAME, FFmpeg and FFprobe; only FFmpeg is bundled in the converter.
The build script records the complete component configuration. No source
patches are applied to FFmpeg or LAME. Source archives and build intermediates
remain ignored local inputs, never game payloads.

The archive directory also contains `GCC-COPYING.RUNTIME` from
[GCC](https://raw.githubusercontent.com/gcc-mirror/gcc/master/COPYING.RUNTIME)
and `OpenSSL-LICENSE.txt` from
[OpenSSL 3.0.13](https://raw.githubusercontent.com/openssl/openssl/openssl-3.0.13/LICENSE.txt)
for the compiled runtime notices. Copies are included in the release `source/`
directory alongside the source archives.

Package using Python 3.12, PyInstaller 6.11.1 and Pillow for the generated
project-authored icon:

```powershell
python tools/build_playlist_converter.py `
  --backend-build D:/PESNX-Cache/Temp/fnx-playlist-backend-v125 `
  --upstream-archives local-debug/playlist-converter-v125/upstream `
  --output D:/PESNX-Cache/Deliveries/FootballNX-Playlist-Converter-v1.0.0
```

The release includes converter source, backend build script, complete pinned
FFmpeg/LAME source archives, effective flags and binary/source hashes. It also
includes Python/Tcl/Tk, PyInstaller bootloader-exception and MinGW-w64 runtime
license notices. Keep the notices, licenses and source directory in any
redistributed ZIP. No user songs, images, game files or keys are included.

## Tests

`tests/test_playlist_converter.py` generates short tones with a developer
FFmpeg fixture and covers actual encoding and decoding, wrong extensions,
video with and without audio, Unicode, filename limits, existing output
protection, cancellation, continued batches, report protection and the Tk
worker workflow. No copyrighted recording is used.

```powershell
$env:FNX_CONVERTER_FFMPEG = 'D:/path/FFmpeg-n7.1/ffmpeg.exe'
$env:FNX_CONVERTER_EXE = 'D:/path/FootballNX-Playlist-Converter.exe'
python -m pytest tests/test_playlist_converter.py -q
```

The optional frozen-executable test uses the actual bundled decoder (no
`--ffmpeg` override), submits the complete synthetic-media batch and fully
decodes every successful output independently. A missing executable fixture
is an explicit skip, not a successful packaged-build verification.

The 1 November 2026 Windows build passed all 17 converter tests, including the
actual windowed EXE batch. A six-second synthetic AAC/MP4 file named `.mp3`
was then converted by that EXE and tested with the actual production
`custom_playlist.c` opener and real host libmpg123. Full decode reached
`MPG123_DONE` with 1,154,684 bytes of 48 kHz stereo signed-16 PCM (6.013979 s).
The existing native-adapter harness consumed 188 paced blocks with zero short
blocks and zero fallback, and restored native music on menu exit. These are
host checks of the decoder and playlist code, not a new physical Switch test.
The release `VERIFICATION.json` records hashes and this verification receipt.
