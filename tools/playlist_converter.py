#!/usr/bin/env python3
"""Offline audio/video to validated FootballNX menu-playlist MP3.

Run without arguments for the Windows GUI. The same converter is used by the
GUI, CLI, tests, and frozen executable; it never modifies source media.
"""

from __future__ import annotations

import argparse
from collections import deque
from dataclasses import asdict, dataclass
import json
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from typing import Callable

VERSION = "1.0.0"
APP_NAME = "FootballNX Playlist Converter"
PROFILE = "MP3 · 48 kHz · Stereo · 192 kb/s"
CREATE_NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)


class ConversionError(Exception):
    """Readable conversion failure, with optional decoder detail."""


class Cancelled(ConversionError):
    pass


@dataclass
class ConversionResult:
    source: str
    status: str
    output: str = ""
    message: str = ""
    seconds: float = 0.0
    bytes: int = 0


def find_ffmpeg(override: str | Path | None = None) -> Path:
    """Prefer our pinned executable; never download a codec at runtime."""
    if override is not None:
        candidate = Path(override).expanduser().resolve()
        if not candidate.is_file():
            raise ConversionError("FFmpeg tidak ditemukan: " + str(candidate))
        return candidate
    root = Path(getattr(sys, "_MEIPASS", Path(__file__).resolve().parent))
    bundled = root / "bin" / ("ffmpeg.exe" if os.name == "nt" else "ffmpeg")
    if bundled.is_file():
        return bundled
    found = shutil.which("ffmpeg")
    if found:
        return Path(found)
    # A source checkout may use this optional developer dependency. The release
    # builder instead supplies a specific, licensed FFmpeg executable.
    if not getattr(sys, "frozen", False):
        try:
            import imageio_ffmpeg

            return Path(imageio_ffmpeg.get_ffmpeg_exe())
        except (ImportError, RuntimeError):
            pass
    raise ConversionError("FFmpeg tidak tersedia. Ekstrak ulang paket converter.")


def _stop(process: subprocess.Popen) -> None:
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)


def _run(
    args: list[str],
    cancel: threading.Event,
    progress: Callable[[float], None],
    *,
    idle_timeout: float = 120.0,
) -> tuple[str, float]:
    """Drain both pipes and poll cancellation even if a decoder is silent."""
    if cancel.is_set():
        raise Cancelled("Dibatalkan.")
    try:
        process = subprocess.Popen(
            args,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
            creationflags=CREATE_NO_WINDOW,
        )
    except OSError as exc:
        raise ConversionError("Tidak dapat menjalankan decoder: " + str(exc)) from exc
    events: queue.Queue[tuple[str, str | None]] = queue.Queue()

    def read_pipe(name: str, pipe) -> None:
        try:
            for line in iter(pipe.readline, ""):
                events.put((name, line.rstrip()))
        finally:
            pipe.close()
            events.put((name, None))

    readers = [
        threading.Thread(target=read_pipe, args=("out", process.stdout), daemon=True),
        threading.Thread(target=read_pipe, args=("err", process.stderr), daemon=True),
    ]
    for reader in readers:
        reader.start()
    tail: deque[str] = deque(maxlen=24)
    latest = time.monotonic()
    seconds = 0.0
    ended = 0
    try:
        while ended < 2 or process.poll() is None:
            if cancel.is_set():
                raise Cancelled("Dibatalkan.")
            try:
                name, line = events.get(timeout=0.05)
            except queue.Empty:
                if time.monotonic() - latest > idle_timeout:
                    raise ConversionError("Decoder tidak merespons. File mungkin rusak.")
                continue
            latest = time.monotonic()
            if line is None:
                ended += 1
            elif name == "err":
                tail.append(line)
            elif line.startswith("out_time_us="):
                try:
                    seconds = max(seconds, int(line.split("=", 1)[1]) / 1_000_000)
                    progress(seconds)
                except ValueError:
                    pass
        code = process.wait()
        detail = "\n".join(tail).strip()
        if code:
            if "matches no streams" in detail or "does not contain any stream" in detail:
                raise ConversionError("File tidak memiliki audio yang dapat dikonversi.")
            if "Permission denied" in detail or "No space left" in detail:
                raise ConversionError("Tidak dapat menulis hasil. Periksa izin dan ruang penyimpanan.")
            if "Invalid data found" in detail or "Error opening input" in detail:
                raise ConversionError("Format tidak didukung atau file rusak.\n" + detail[-1600:])
            raise ConversionError("Audio gagal diproses.\n" + (detail[-1600:] or f"Decoder exit {code}."))
        return detail, seconds
    finally:
        _stop(process)
        for reader in readers:
            reader.join(timeout=2)


def validate_mp3_profile(path: Path) -> None:
    """Check actual MPEG frames, not the filename or an FFmpeg output label."""
    size = path.stat().st_size
    with path.open("rb") as stream:
        header = stream.read(10)
        start = 0
        if header[:3] == b"ID3":
            if len(header) != 10 or any(part & 0x80 for part in header[6:10]):
                raise ConversionError("Hasil MP3 memiliki header ID3 tidak valid.")
            start = 10 + sum(value << (7 * (3 - i)) for i, value in enumerate(header[6:10]))
            if header[3] == 4 and header[5] & 0x10:
                start += 10
        # Two consecutive MPEG-1 Layer III frames, 192 kbit/s, 48 kHz, stereo.
        # A 48 kHz frame has 576 bytes at this bitrate (plus optional padding).
        for _ in range(2):
            if start + 4 > size:
                raise ConversionError("Hasil MP3 kosong atau terpotong.")
            stream.seek(start)
            frame = int.from_bytes(stream.read(4), "big")
            if (
                frame >> 21 != 0x7FF
                or (frame >> 19) & 3 != 3
                or (frame >> 17) & 3 != 1
                or (frame >> 12) & 15 != 11
                or (frame >> 10) & 3 != 1
                or (frame >> 6) & 3 == 3
            ):
                raise ConversionError("Hasil tidak sesuai profil MP3 FootballNX.")
            start += 576 + ((frame >> 9) & 1)


def _publish(temp: Path, source: Path, directory: Path, cancel: threading.Event) -> Path:
    """Exclusive creation prevents overwriting originals, even in the same folder."""
    # The Switch scanner stores UTF-8 filenames in 256 bytes. Leave room for
    # collision suffixes, without splitting a multibyte character.
    stem = source.stem.encode("utf-8")[:210].decode("utf-8", errors="ignore").rstrip(" .") or "Audio"
    for index in range(1, 100_000):
        suffix = " - FNX" if index == 1 else f" - FNX ({index})"
        output = directory / (stem + suffix + ".mp3")
        if cancel.is_set():
            raise Cancelled("Dibatalkan.")
        try:
            target = output.open("xb")
        except FileExistsError:
            continue
        try:
            with target, temp.open("rb") as src:
                while data := src.read(1024 * 1024):
                    if cancel.is_set():
                        raise Cancelled("Dibatalkan.")
                    target.write(data)
            return output
        except BaseException:
            output.unlink(missing_ok=True)
            raise
    raise ConversionError("Terlalu banyak hasil dengan nama yang sama.")


def convert_file(
    source: str | Path,
    directory: str | Path,
    ffmpeg: str | Path,
    *,
    cancel: threading.Event | None = None,
    progress: Callable[[str, float], None] | None = None,
) -> ConversionResult:
    cancel = cancel or threading.Event()
    progress = progress or (lambda stage, seconds: None)
    source = Path(source).expanduser().resolve()
    directory = Path(directory).expanduser().resolve()
    temporary: Path | None = None
    try:
        if cancel.is_set():
            raise Cancelled("Dibatalkan.")
        if not source.is_file():
            raise ConversionError("File sumber tidak ditemukan.")
        if not source.stat().st_size:
            raise ConversionError("File sumber kosong.")
        directory.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(prefix=".fnx-", suffix=".part.mp3", dir=directory, delete=False) as staging:
            temporary = Path(staging.name)
        common = [str(ffmpeg), "-hide_banner", "-nostdin", "-loglevel", "warning", "-xerror",
                  "-progress", "pipe:1", "-nostats", "-protocol_whitelist", "file,pipe",
                  "-err_detect", "explode", "-threads", "2"]
        progress("convert", 0.0)
        _, encoded_seconds = _run(
            common + ["-i", str(source), "-map", "0:a:0", "-vn", "-sn", "-dn",
                      "-map_metadata", "-1", "-c:a", "libmp3lame", "-ar", "48000", "-ac", "2",
                      "-b:a", "192k", "-id3v2_version", "3", "-write_xing", "1",
                      "-f", "mp3", "-y", str(temporary)],
            cancel, lambda seconds: progress("convert", seconds),
        )
        validate_mp3_profile(temporary)
        progress("verify", 0.0)
        _, decoded_seconds = _run(
            common + ["-i", str(temporary), "-map", "0:a:0", "-vn", "-sn", "-dn", "-c:a", "pcm_s16le", "-f", "null", "-"],
            cancel, lambda seconds: progress("verify", seconds),
        )
        if decoded_seconds <= 0 or encoded_seconds <= 0:
            raise ConversionError("File tidak menghasilkan audio.")
        output = _publish(temporary, source, directory, cancel)
        return ConversionResult(str(source), "ok", str(output), "Siap untuk playlist", decoded_seconds, output.stat().st_size)
    except Cancelled as exc:
        return ConversionResult(str(source), "cancelled", message=str(exc))
    except (ConversionError, OSError) as exc:
        return ConversionResult(str(source), "error", message=str(exc))
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def convert_batch(sources: list[str | Path], directory: str | Path, ffmpeg: str | Path,
                  *, cancel: threading.Event | None = None, notify: Callable | None = None) -> list[ConversionResult]:
    cancel = cancel or threading.Event()
    notify = notify or (lambda *args: None)
    results = []
    for index, source in enumerate(sources):
        notify("start", index, str(source))
        result = convert_file(source, directory, ffmpeg, cancel=cancel,
                              progress=lambda stage, seconds: notify("progress", index, (stage, seconds)))
        results.append(result)
        notify("result", index, result)
    return results


class ConverterWindow:
    """Tk widgets stay on the UI thread; all decoding runs in one worker."""

    def __init__(self, root, ffmpeg: Path):
        import tkinter as tk
        from tkinter import ttk

        self.tk = tk
        self.ttk = ttk
        self.root = root
        self.ffmpeg = ffmpeg
        self.files: list[Path] = []
        self.results: list[ConversionResult] = []
        self.events: queue.Queue = queue.Queue()
        self.cancel = threading.Event()
        self.worker: threading.Thread | None = None
        self.busy = False
        self.closing = False
        self.output = tk.StringVar(value=str(Path.home() / "Music" / "FootballNX Playlist"))
        self.status = tk.StringVar(value="Tambahkan audio atau video untuk memulai.")
        self.counter = tk.StringVar(value="0 file")
        self.detail = tk.StringVar(value="")
        root.title(f"{APP_NAME} {VERSION}")
        root.geometry("940x680")
        root.minsize(820, 600)
        root.configure(background="#edf2f8")
        root.protocol("WM_DELETE_WINDOW", self.close)
        style = ttk.Style(root)
        style.theme_use("clam")
        style.configure("TButton", font=("Segoe UI", 10), padding=(15, 10))
        style.configure("Primary.TButton", background="#105fe3", foreground="white", borderwidth=0, font=("Segoe UI Semibold", 11))
        style.map("Primary.TButton", background=[("active", "#0848bd"), ("disabled", "#aabbd6")])
        style.configure("Treeview", font=("Segoe UI", 10), rowheight=35, background="white", fieldbackground="white", borderwidth=0)
        style.configure("Treeview.Heading", font=("Segoe UI Semibold", 10), padding=(8, 10), background="#f0f4fa")
        style.map("Treeview", background=[("selected", "#d9e8ff")], foreground=[("selected", "#132849")])
        style.configure("TEntry", padding=9, font=("Segoe UI", 10))
        style.configure("Horizontal.TProgressbar", troughcolor="#dce4ef", background="#105fe3", borderwidth=0)
        header = tk.Frame(root, bg="#082c68", padx=30, pady=24)
        header.pack(fill="x")
        tk.Label(header, text="FOOTBALLNX", bg="#082c68", fg="#6bdcf8", font=("Segoe UI Semibold", 10)).pack(anchor="w")
        tk.Label(header, text="Playlist Converter", bg="#082c68", fg="white", font=("Segoe UI Semibold", 25)).pack(anchor="w", pady=(3, 5))
        tk.Label(header, text=PROFILE, bg="#082c68", fg="#d1e3ff", font=("Segoe UI", 11)).pack(anchor="w")
        body = tk.Frame(root, bg="#edf2f8", padx=26, pady=20)
        body.pack(fill="both", expand=True)
        actions = tk.Frame(body, bg="#edf2f8")
        actions.pack(fill="x", pady=(0, 12))
        self.add_button = ttk.Button(actions, text="+  Tambah file", command=self.add_files)
        self.add_button.pack(side="left")
        self.remove_button = ttk.Button(actions, text="Hapus dari daftar", command=self.remove_files)
        self.remove_button.pack(side="left", padx=8)
        tk.Label(actions, textvariable=self.counter, bg="#edf2f8", fg="#41546e", font=("Segoe UI", 10)).pack(side="right")
        table_frame = tk.Frame(body, bg="white")
        table_frame.pack(fill="both", expand=True)
        self.table = ttk.Treeview(table_frame, columns=("file", "state", "result"), show="headings", height=7)
        for name, title, width in (("file", "FILE", 340), ("state", "STATUS", 160), ("result", "HASIL", 250)):
            self.table.heading(name, text=title, anchor="w")
            self.table.column(name, width=width, minwidth=80, anchor="w")
        scroll = ttk.Scrollbar(table_frame, orient="vertical", command=self.table.yview)
        self.table.configure(yscrollcommand=scroll.set)
        scroll.pack(side="right", fill="y")
        self.table.pack(side="left", fill="both", expand=True)
        self.table.tag_configure("ok", foreground="#187343")
        self.table.tag_configure("error", foreground="#b83238")
        self.table.bind("<<TreeviewSelect>>", self.show_detail)
        tk.Label(body, textvariable=self.detail, anchor="w", bg="#edf2f8", fg="#9a2932", font=("Segoe UI", 9), wraplength=850).pack(fill="x", pady=(5, 7))
        tk.Label(body, text="FOLDER HASIL", bg="#edf2f8", fg="#183557", font=("Segoe UI Semibold", 10)).pack(anchor="w")
        destination = tk.Frame(body, bg="#edf2f8")
        destination.pack(fill="x", pady=(6, 15))
        self.folder_entry = ttk.Entry(destination, textvariable=self.output)
        self.folder_entry.pack(side="left", fill="x", expand=True)
        self.browse_button = ttk.Button(destination, text="Pilih folder", command=self.choose_folder)
        self.browse_button.pack(side="right", padx=(10, 0))
        self.bar = ttk.Progressbar(body, mode="determinate", maximum=100)
        self.bar.pack(fill="x")
        tk.Label(body, textvariable=self.status, bg="#edf2f8", fg="#263f5f", font=("Segoe UI", 10), anchor="w").pack(fill="x", pady=(7, 15))
        bottom = tk.Frame(body, bg="#edf2f8")
        bottom.pack(fill="x")
        self.start_button = ttk.Button(bottom, text="Convert to MP3", style="Primary.TButton", command=self.start)
        self.start_button.pack(side="right")
        self.cancel_button = ttk.Button(bottom, text="Batalkan", command=self.request_cancel, state="disabled")
        self.cancel_button.pack(side="right", padx=8)
        self.open_button = ttk.Button(bottom, text="Buka hasil", command=self.open_output)
        self.open_button.pack(side="left")
        ttk.Button(bottom, text="Panduan", command=self.help).pack(side="left", padx=8)
        root.after(80, self.poll)

    def add_files(self):
        from tkinter import filedialog

        chosen = filedialog.askopenfilenames(title="Pilih audio atau video", filetypes=[("Audio / Video", "*.mp3 *.mp4 *.m4a *.aac *.wav *.flac *.ogg *.opus *.wma *.webm *.mkv *.mov *.avi *.aiff *.alac"), ("Semua file", "*.*")])
        self.add_paths(chosen)

    def add_paths(self, chosen):
        known = {str(path).casefold() for path in self.files}
        for item in chosen:
            path = Path(item).resolve()
            if str(path).casefold() not in known:
                self.files.append(path)
                known.add(str(path).casefold())
                self.table.insert("", "end", iid=str(len(self.files) - 1), values=(path.name, "Menunggu", ""))
        self.counter.set(f"{len(self.files)} file")

    def remove_files(self):
        selected = {int(item) for item in self.table.selection()}
        remaining = [path for i, path in enumerate(self.files) if i not in selected]
        self.table.delete(*self.table.get_children())
        self.files = []
        self.results = []
        self.detail.set("")
        self.add_paths(remaining)

    def choose_folder(self):
        from tkinter import filedialog

        chosen = filedialog.askdirectory(title="Folder hasil MP3", initialdir=self.output.get())
        if chosen:
            self.output.set(chosen)

    def show_detail(self, _event=None):
        chosen = self.table.selection()
        index = int(chosen[0]) if chosen else -1
        self.detail.set(self.results[index].message.split("\n")[0] if 0 <= index < len(self.results) and self.results[index].status == "error" else "")

    def start(self):
        from tkinter import messagebox

        if self.busy:
            return
        if not self.files:
            messagebox.showinfo(APP_NAME, "Tambahkan minimal satu file audio atau video.", parent=self.root)
            return
        if not self.output.get().strip():
            messagebox.showinfo(APP_NAME, "Pilih folder hasil terlebih dahulu.", parent=self.root)
            return
        self.busy = True
        self.cancel.clear()
        self.results = []
        self.detail.set("")
        self.bar.configure(value=0)
        for widget in (self.add_button, self.remove_button, self.browse_button, self.folder_entry, self.start_button):
            widget.configure(state="disabled")
        self.cancel_button.configure(state="normal")
        for i, path in enumerate(self.files):
            self.table.item(str(i), values=(path.name, "Menunggu", ""), tags=())
        sources, output = self.files.copy(), self.output.get()

        def work():
            try:
                convert_batch(sources, output, self.ffmpeg, cancel=self.cancel,
                              notify=lambda *event: self.events.put(event))
            except Exception as exc:
                self.events.put(("unexpected", -1, str(exc)))
            finally:
                self.events.put(("done", -1, None))

        self.worker = threading.Thread(target=work, name="playlist-converter", daemon=False)
        self.worker.start()

    def poll(self):
        while True:
            try:
                event, index, payload = self.events.get_nowait()
            except queue.Empty:
                break
            if event == "start":
                self.table.see(str(index))
                self.status.set(f"{index + 1} / {len(self.files)}  ·  {self.files[index].name}")
            elif event == "progress":
                stage, seconds = payload
                label = "Mengonversi" if stage == "convert" else "Memverifikasi"
                self.table.set(str(index), "state", f"{label} · {int(seconds)}s")
            elif event == "result":
                self.results.append(payload)
                state = {"ok": "Siap", "error": "Gagal", "cancelled": "Dibatalkan"}[payload.status]
                result = Path(payload.output).name if payload.output else payload.message.split("\n")[0]
                self.table.item(str(index), values=(self.files[index].name, state, result), tags=(payload.status,))
                self.bar.configure(value=100 * (index + 1) / max(1, len(self.files)))
            elif event == "unexpected":
                self.detail.set("Proses terhenti: " + payload)
            elif event == "done":
                self.busy = False
                for widget in (self.add_button, self.remove_button, self.browse_button, self.folder_entry, self.start_button):
                    widget.configure(state="normal")
                self.cancel_button.configure(state="disabled")
                good = sum(result.status == "ok" for result in self.results)
                bad = sum(result.status == "error" for result in self.results)
                cancelled = sum(result.status == "cancelled" for result in self.results)
                self.status.set(f"Selesai · {good} siap · {bad} gagal" + (f" · {cancelled} dibatalkan" if cancelled else ""))
                if self.closing:
                    self.root.destroy()
                    return
        self.root.after(80, self.poll)

    def request_cancel(self):
        self.cancel.set()
        self.cancel_button.configure(state="disabled")
        self.status.set("Membatalkan dan membersihkan file sementara…")

    def close(self):
        if self.busy:
            self.closing = True
            self.request_cancel()
        else:
            self.root.destroy()

    def open_output(self):
        from tkinter import messagebox

        path = Path(self.output.get()).expanduser()
        if path.is_dir():
            if os.name == "nt":
                os.startfile(path)
            else:
                subprocess.Popen(["open" if sys.platform == "darwin" else "xdg-open", str(path)])
        else:
            messagebox.showinfo(APP_NAME, "Folder hasil belum dibuat. Jalankan konversi terlebih dahulu.", parent=self.root)

    def help(self):
        from tkinter import messagebox

        messagebox.showinfo("Playlist FootballNX", "1. Tambahkan audio atau video, lalu pilih folder hasil.\n2. Klik Convert to MP3 dan tunggu status Siap.\n3. Salin hasil ke SD: switch/pes21_nx/playlist/\n4. Aktifkan Custom Playlist di Settings. Jika sudah ON, ubah OFF lalu ON.\n\nFile asli tetap utuh. Nama hasil mendapat akhiran - FNX. File dengan nama sama tidak ditimpa.\n\nAudio harus bisa dibaca; file rusak, tanpa audio, atau berproteksi tidak dapat dikonversi. Untuk video dengan beberapa audio, digunakan track audio pertama.\n\nBGM custom diputar pada menu dan berhenti saat pertandingan.", parent=self.root)


def write_report(path: str | Path, results: list[ConversionResult]) -> None:
    report = {"application": APP_NAME, "version": VERSION, "profile": {"codec": "mp3", "sample_rate": 48000, "channels": 2, "bitrate": 192000}, "results": [asdict(result) for result in results]}
    output = Path(path).expanduser().resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    # A report is an explicitly named command-line output, but must not overwrite
    # any source or resulting media (including a renamed JSON source).
    protected = {Path(result.source).resolve() for result in results}
    protected.update(Path(result.output).resolve() for result in results if result.output)
    if output in protected:
        raise ConversionError("Path report tidak boleh sama dengan file media.")
    output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    args = argparse.ArgumentParser(description=f"{APP_NAME}: real MP3, 48 kHz stereo, 192 kb/s.")
    args.add_argument("--version", action="version", version=VERSION)
    args.add_argument("--convert", nargs="+", metavar="FILE", help="Batch conversion without the GUI")
    args.add_argument("--output", type=Path, help="Output directory for --convert")
    args.add_argument("--report", type=Path, help="UTF-8 JSON results (recommended for the windowless EXE)")
    args.add_argument("--ffmpeg", type=Path, help="Use an explicitly supplied FFmpeg executable")
    parsed = args.parse_args(argv)
    if parsed.convert is not None and parsed.output is None:
        args.error("--convert requires --output")
    if parsed.convert is None and (parsed.output or parsed.report):
        args.error("--output and --report require --convert")
    try:
        ffmpeg = find_ffmpeg(parsed.ffmpeg)
        if parsed.convert is not None:
            results = convert_batch(parsed.convert, parsed.output, ffmpeg)
            if parsed.report:
                write_report(parsed.report, results)
            if sys.stdout is not None:
                print(json.dumps([asdict(result) for result in results], ensure_ascii=False, indent=2))
            return 1 if any(result.status != "ok" for result in results) else 0
        import tkinter as tk

        if os.name == "nt":
            try:
                import ctypes

                ctypes.windll.shcore.SetProcessDpiAwareness(1)
            except (AttributeError, OSError):
                pass
        root = tk.Tk()
        ConverterWindow(root, ffmpeg)
        root.mainloop()
        return 0
    except (ConversionError, OSError) as exc:
        if parsed.convert is None:
            from tkinter import messagebox

            messagebox.showerror(APP_NAME, str(exc))
        elif sys.stderr is not None:
            print(str(exc), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
