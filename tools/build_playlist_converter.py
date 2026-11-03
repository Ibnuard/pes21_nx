#!/usr/bin/env python3
"""Package the Windows converter with the project's source-built LGPL backend.

Example (after scripts/build-playlist-audio-backend.sh):
  python tools/build_playlist_converter.py --backend-build D:/path/no-spaces \
      --upstream-archives local-debug/playlist-converter-v125/upstream \
      --output D:/PESNX-Cache/Deliveries/FootballNX-Playlist-Converter-v1.0.0
"""

from __future__ import annotations

import argparse
import hashlib
import importlib.metadata
import json
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PINS = {
    "ffmpeg-n7.1.tar.gz": ("7ddad2d992bd250a6c56053c26029f7e728bebf0f37f80cf3f8a0e6ec706431a", "https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/refs/tags/n7.1"),
    "lame-3.100.tar.gz": ("ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e", "https://downloads.sourceforge.net/project/lame/lame/3.100/lame-3.100.tar.gz"),
}


def sha(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def write_icon(path: Path):
    from PIL import Image, ImageDraw

    image = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    draw.rounded_rectangle((8, 8, 248, 248), radius=50, fill="#082c68")
    draw.rounded_rectangle((30, 30, 226, 226), radius=34, outline="#37cfed", width=5)
    draw.polygon([(106, 66), (186, 48), (186, 160), (170, 160), (170, 82), (122, 94), (122, 178), (106, 178)], fill="white")
    draw.ellipse((67, 160, 123, 197), fill="white")
    draw.ellipse((131, 143, 187, 179), fill="white")
    image.save(path, format="ICO", sizes=[(16, 16), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend-build", type=Path, required=True)
    parser.add_argument("--upstream-archives", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--work", type=Path, default=ROOT / "local-debug/playlist-converter-v125/package")
    parser.add_argument("--toolchain", type=Path, default=Path("C:/w64devkit"))
    args = parser.parse_args()
    backend = args.backend_build.resolve()
    output = args.output.resolve()
    work = args.work.resolve()
    if output.exists() and any(output.iterdir()):
        parser.error("Output must be empty; existing release files are preserved.")
    ffmpeg = backend / "FFmpeg-n7.1/ffmpeg.exe"
    version = subprocess.check_output([str(ffmpeg), "-version"], text=True, encoding="utf-8")
    license_text = subprocess.check_output([str(ffmpeg), "-L"], text=True, encoding="utf-8", stderr=subprocess.DEVNULL)
    if "ffmpeg version 7.1" not in version or "--enable-gpl" in version or "--enable-nonfree" in version or "Lesser General Public" not in license_text:
        parser.error("Use the specified LGPL-only source build, not an unrelated binary.")
    for name, (expected, _url) in PINS.items():
        if sha(args.upstream_archives / name) != expected:
            parser.error("Upstream archive hash differs: " + name)
    work.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)
    licenses, sources = output / "licenses", output / "source"
    licenses.mkdir()
    sources.mkdir()
    for name in PINS:
        shutil.copy2(args.upstream_archives / name, sources / name)
    for source, target in (
        (ROOT / "LICENSE", licenses / "FootballNX-MIT.txt"),
        (backend / "FFmpeg-n7.1/COPYING.LGPLv2.1", licenses / "FFmpeg-LGPL-2.1.txt"),
        (backend / "FFmpeg-n7.1/LICENSE.md", licenses / "FFmpeg-LICENSE.md"),
        (backend / "lame-3.100/COPYING", licenses / "LAME-COPYING.txt"),
        (Path(sys.base_prefix) / "LICENSE.txt", licenses / "Python-LICENSE.txt"),
        (Path(sys.base_prefix) / "tcl/tk8.6/license.terms", licenses / "Tcl-Tk-license.terms"),
        (Path(importlib.metadata.distribution("pyinstaller").locate_file("pyinstaller-" + importlib.metadata.version("pyinstaller") + ".dist-info/COPYING.txt")), licenses / "PyInstaller-COPYING.txt"),
        (args.toolchain / "COPYING.MinGW-w64-runtime.txt", licenses / "MinGW-w64-runtime.txt"),
        (args.upstream_archives / "GCC-COPYING.RUNTIME", licenses / "GCC-Runtime-Exception.txt"),
        (backend / "FFmpeg-n7.1/COPYING.GPLv3", licenses / "GCC-GPL-3.txt"),
        (args.upstream_archives / "OpenSSL-LICENSE.txt", licenses / "OpenSSL-LICENSE.txt"),
        (args.upstream_archives / "GCC-COPYING.RUNTIME", sources / "GCC-COPYING.RUNTIME"),
        (args.upstream_archives / "OpenSSL-LICENSE.txt", sources / "OpenSSL-LICENSE.txt"),
        (ROOT / "LICENSE", sources / "LICENSE"),
        (ROOT / "tools/playlist_converter.py", sources / "tools/playlist_converter.py"),
        (ROOT / "tools/build_playlist_converter.py", sources / "tools/build_playlist_converter.py"),
        (ROOT / "scripts/build-playlist-audio-backend.sh", sources / "scripts/build-playlist-audio-backend.sh"),
        (ROOT / "tests/test_playlist_converter.py", sources / "tests/test_playlist_converter.py"),
        (ROOT / "docs/PLAYLIST_CONVERTER.md", sources / "docs/PLAYLIST_CONVERTER.md"),
        (ROOT / "docs/PLAYLIST_CONVERTER.md", output / "DEVELOPER-NOTES.md"),
    ):
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    (sources / "ffmpeg-version.txt").write_text(version, encoding="utf-8")
    if (backend / "FFmpeg-n7.1/ffbuild/config.log").exists():
        # Keep effective flags for a source rebuild, not transient build logs.
        configure = (backend / "FFmpeg-n7.1/ffbuild/config.mak").read_text(encoding="utf-8")
        flags = next(line for line in configure.splitlines() if line.startswith("FFMPEG_CONFIGURATION="))
        (sources / "ffmpeg-configuration.txt").write_text(flags + "\n", encoding="utf-8")
    (output / "THIRD-PARTY-NOTICES.txt").write_text(
        "FootballNX Playlist Converter 1.0.0\n\n"
        "Converter source: MIT (source/tools/playlist_converter.py; licenses/FootballNX-MIT.txt).\n"
        "FFmpeg 7.1: LGPL 2.1 or later. Built from the unmodified n7.1 source,\n"
        "without GPL/nonfree components, with native audio decoders and LAME 3.100.\n"
        "FFmpeg and LAME are separate subprocess software, not linked into Python.\n"
        "Complete unmodified FFmpeg/LAME source archives and our build script\n"
        "are included in source/. Build flags and source hashes are recorded there.\n"
        "LAME 3.100: GNU Library General Public License, version 2 or later.\n"
        "FFmpeg upstream: https://ffmpeg.org/ and https://github.com/FFmpeg/FFmpeg/tree/n7.1\n"
        "LAME upstream: https://lame.sourceforge.io/ and https://sourceforge.net/projects/lame/files/lame/3.100/\n\n"
        "Python " + sys.version.split()[0] + ": PSF license and bundled notices (licenses/Python-LICENSE.txt).\n"
        "Tcl/Tk 8.6: BSD-style license (licenses/Tcl-Tk-license.terms).\n"
        "PyInstaller " + importlib.metadata.version("pyinstaller") + ": GPL with the bootloader exception;\n"
        "the exception permits distribution of this MIT application. Full terms in\n"
        "licenses/PyInstaller-COPYING.txt; source: https://github.com/pyinstaller/pyinstaller\n"
        "MinGW-w64 CRT notices: licenses/MinGW-w64-runtime.txt.\n"
        "GCC runtime: GPL 3 with GCC Runtime Library Exception 3.1; both texts\n"
        "are in licenses/. Source: https://gcc.gnu.org/git/?p=gcc.git\n"
        "Python OpenSSL 3.0.13 runtime: Apache 2.0; licenses/OpenSSL-LICENSE.txt.\n"
        "Source: https://github.com/openssl/openssl/tree/openssl-3.0.13\n"
        "The generated program icon is project-authored. No music or game payloads\n"
        "are included. Keep this notice, licenses/ and source/ with redistributed ZIPs.\n",
        encoding="utf-8",
    )
    (output / "BACA-DULU.txt").write_text(
        "FOOTBALLNX PLAYLIST CONVERTER 1.0.0 — WINDOWS 10/11 64-BIT\n\n"
        "1. Jalankan FootballNX-Playlist-Converter.exe. Tidak perlu install Python.\n"
        "2. Tambah satu atau beberapa file audio/video, lalu pilih folder hasil.\n"
        "3. Klik Convert to MP3. Tunggu sampai status Siap.\n"
        "4. Salin file hasil ke SD: switch/pes21_nx/playlist/\n"
        "5. Aktifkan Custom Playlist di Settings. Jika sudah ON, ubah OFF lalu ON.\n\n"
        "Output: MP3 asli, 48 kHz, stereo, 192 kb/s. Semua hasil diperiksa dengan\n"
        "decode penuh sebelum disimpan. File asli tidak diubah; hasil diberi akhiran\n"
        "- FNX. Nama yang sudah ada tidak ditimpa. Tidak ada upload atau koneksi API.\n\n"
        "Format umum: MP4/M4A/AAC, MP3, WAV, FLAC, OGG, Opus, WMA, MKV/WebM/MOV.\n"
        "Format dideteksi dari isi, termasuk AAC yang salah diberi ekstensi .mp3.\n"
        "File tanpa audio, rusak, berproteksi, atau codec yang tidak didukung akan\n"
        "ditandai Gagal; file lain dalam antrean tetap dikerjakan. Video dengan\n"
        "beberapa track memakai audio pertama. Converter tidak bisa membuat audio\n"
        "dari dokumen/gambar dan tidak memulihkan kualitas sumber yang sudah rendah.\n\n"
        "Gunakan hasil di folder playlist langsung, bukan subfolder. Game membaca\n"
        "maksimal 128 lagu. BGM custom untuk menu; berhenti saat pertandingan.\n\n"
        "Otomasi: jalankan dengan --convert FILE1 FILE2 --output FOLDER --report hasil.json\n"
        "EXE tidak membuka console. Gunakan report JSON dan tunggu proses selesai.\n"
        "Kode keluar: 0 semua berhasil, 1 ada file gagal/dibatalkan, 2 error setup.\n\n"
        "Paket menyertakan source dan lisensi. Lihat THIRD-PARTY-NOTICES.txt.\n",
        encoding="utf-8",
    )
    icon = work / "playlist.ico"
    write_icon(icon)
    version_file = work / "version-info.txt"
    version_file.write_text(
        "VSVersionInfo(ffi=FixedFileInfo(filevers=(1,0,0,0), prodvers=(1,0,0,0), mask=0x3f, flags=0, OS=0x40004, fileType=1, subtype=0, date=(0,0)), kids=[StringFileInfo([StringTable('040904B0', [StringStruct('FileDescription','FootballNX Playlist Converter'), StringStruct('ProductName','FootballNX Playlist Converter'), StringStruct('FileVersion','1.0.0'), StringStruct('ProductVersion','1.0.0'), StringStruct('OriginalFilename','FootballNX-Playlist-Converter.exe')])]), VarFileInfo([VarStruct('Translation',[1033,1200])])])\n",
        encoding="utf-8",
    )
    command = [sys.executable, "-m", "PyInstaller", "--noconfirm", "--clean", "--onefile", "--windowed", "--noupx", "--name", "FootballNX-Playlist-Converter", "--distpath", str(output), "--workpath", str(work / "pyinstaller"), "--specpath", str(work), "--icon", str(icon), "--version-file", str(version_file), "--add-binary", str(ffmpeg) + ";bin", "--exclude-module", "imageio_ffmpeg", str(ROOT / "tools/playlist_converter.py")]
    with (work / "pyinstaller.log").open("w", encoding="utf-8") as log:
        subprocess.run(command, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT, check=True)
    manifest = {
        "application": "FootballNX Playlist Converter", "version": "1.0.0",
        "source_archives": {name: {"sha256": pin[0], "url": pin[1]} for name, pin in PINS.items()},
        "ffmpeg_sha256": sha(ffmpeg), "python": sys.version,
        "pyinstaller": importlib.metadata.version("pyinstaller"),
        "files": {str(path.relative_to(output)).replace("\\", "/"): {"bytes": path.stat().st_size, "sha256": sha(path)} for path in sorted(output.rglob("*")) if path.is_file()},
    }
    (output / "VERIFICATION.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    archive = output.parent / (output.name + ".zip")
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zip_out:
        for path in sorted(output.rglob("*")):
            if path.is_file():
                zip_out.write(path, str(path.relative_to(output)))
    with zipfile.ZipFile(archive) as zipped:
        assert zipped.testzip() is None
    print(json.dumps({"exe": str(output / "FootballNX-Playlist-Converter.exe"), "zip": str(archive), "zip_sha256": sha(archive)}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
