"""Real synthetic-media checks; no songs or proprietary fixtures are needed."""

import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time

import pytest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("fnx_playlist_converter", ROOT / "tools" / "playlist_converter.py")
converter = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = converter
SPEC.loader.exec_module(converter)


@pytest.fixture(scope="module")
def generator():
    imageio = pytest.importorskip("imageio_ffmpeg", reason="Synthetic integration fixtures need imageio_ffmpeg or a supplied FFmpeg.")
    return imageio.get_ffmpeg_exe()


@pytest.fixture(scope="module")
def ffmpeg():
    return str(converter.find_ffmpeg(os.environ.get("FNX_CONVERTER_FFMPEG")))


def run_encoder(generator, output, extra):
    subprocess.run([generator, "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "sine=frequency=523:duration=1.2:sample_rate=44100", *extra, str(output)], check=True, capture_output=True, creationflags=converter.CREATE_NO_WINDOW)


@pytest.fixture(scope="module")
def media(tmp_path_factory, generator):
    root = tmp_path_factory.mktemp("fnx-unicode-音楽")
    files = {}
    for label, name, flags in (
        ("wav", "suara & (mix).wav", ["-c:a", "pcm_s16le", "-ac", "1"]),
        ("aac_wrong_suffix", "bukan MP3.mp3", ["-c:a", "aac", "-f", "mp4"]),
        ("flac", "lossless.flac", ["-c:a", "flac"]),
        ("ogg", "suara.ogg", ["-c:a", "libvorbis"]),
        ("opus", "stereo.opus", ["-c:a", "libopus"]),
        ("mp3", "original.mp3", ["-c:a", "libmp3lame", "-ar", "44100", "-ac", "1"]),
        ("mp4", "film.mp4", ["-f", "lavfi", "-i", "color=c=blue:s=32x32:d=1.2", "-c:v", "mpeg4", "-c:a", "aac", "-shortest"]),
    ):
        path = root / name
        run_encoder(generator, path, flags)
        files[label] = path
    video = root / "no-audio.mp4"
    subprocess.run([generator, "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=c=black:s=32x32:d=1", "-c:v", "mpeg4", "-an", str(video)], check=True, capture_output=True, creationflags=converter.CREATE_NO_WINDOW)
    files["no_audio"] = video
    return files


@pytest.mark.parametrize("kind", ["wav", "aac_wrong_suffix", "flac", "ogg", "opus", "mp3", "mp4"])
def test_real_formats_content_detection_and_full_decode(kind, media, tmp_path, ffmpeg, generator):
    source = media[kind]
    original_hash = hashlib.sha256(source.read_bytes()).hexdigest()
    stages = []
    result = converter.convert_file(source, tmp_path / "音楽 output", ffmpeg, progress=lambda stage, seconds: stages.append(stage))
    assert result.status == "ok", result.message
    assert 1.0 < result.seconds < 1.4
    assert result.bytes > 20_000
    assert hashlib.sha256(source.read_bytes()).hexdigest() == original_hash
    assert "convert" in stages and "verify" in stages
    converter.validate_mp3_profile(Path(result.output))
    # The fixture binary independently verifies PCM length and non-silence;
    # the release backend needs only MP3 and null muxers for its two passes.
    decoded = subprocess.run([generator, "-hide_banner", "-loglevel", "error", "-xerror", "-i", result.output, "-f", "s16le", "-c:a", "pcm_s16le", "-"], check=True, capture_output=True, creationflags=converter.CREATE_NO_WINDOW).stdout
    assert 192000 < len(decoded) < 268800
    assert any(decoded)


def test_originals_and_existing_outputs_are_never_overwritten(media, ffmpeg, tmp_path):
    source = tmp_path / "original.mp3"
    source.write_bytes(media["mp3"].read_bytes())
    original = source.read_bytes()
    existing = tmp_path / "original - FNX.mp3"
    existing.write_bytes(b"USER FILE")
    first = converter.convert_file(source, tmp_path, ffmpeg)
    second = converter.convert_file(source, tmp_path, ffmpeg)
    assert first.status == second.status == "ok"
    assert source.read_bytes() == original
    assert existing.read_bytes() == b"USER FILE"
    assert Path(first.output).name == "original - FNX (2).mp3"
    assert Path(second.output).name == "original - FNX (3).mp3"
    assert not list(tmp_path.glob(".fnx-*"))


def test_unicode_output_name_fits_switch_scanner(media, ffmpeg, tmp_path):
    source = tmp_path / ("音" * 80 + ".wav")
    source.write_bytes(media["wav"].read_bytes())
    result = converter.convert_file(source, tmp_path / "out", ffmpeg)
    assert result.status == "ok", result.message
    assert len(Path(result.output).name.encode("utf-8")) < 256


def test_batch_continues_after_no_audio_and_corrupt_inputs(media, tmp_path, ffmpeg):
    bad = tmp_path / "broken.mp3"
    bad.write_bytes(b"not media at all" * 400)
    results = converter.convert_batch([media["no_audio"], bad, media["wav"]], tmp_path / "out", ffmpeg)
    assert [item.status for item in results] == ["error", "error", "ok"]
    assert "tidak memiliki audio" in results[0].message
    assert len(list((tmp_path / "out").glob("*.mp3"))) == 1
    assert not list((tmp_path / "out").glob(".fnx-*"))


def test_cancel_during_real_conversion_discards_only_staging(media, tmp_path, ffmpeg):
    cancel = threading.Event()

    def progress(stage, seconds):
        if stage == "convert" and seconds > 0:
            cancel.set()

    result = converter.convert_file(media["wav"], tmp_path, ffmpeg, cancel=cancel, progress=progress)
    assert result.status == "cancelled"
    assert not list(tmp_path.iterdir())


def test_silent_child_is_cancelled_promptly(tmp_path):
    child = tmp_path / "silent.py"
    child.write_text("import time\ntime.sleep(60)\n")
    cancel = threading.Event()
    timer = threading.Timer(0.2, cancel.set)
    timer.start()
    started = time.monotonic()
    try:
        with pytest.raises(converter.Cancelled):
            converter._run([sys.executable, str(child)], cancel, lambda seconds: None)
        assert time.monotonic() - started < 4
    finally:
        timer.cancel()


def test_empty_missing_and_cancelled_batch_are_explicit(tmp_path, ffmpeg):
    empty = tmp_path / "empty"
    empty.touch()
    assert converter.convert_file(empty, tmp_path / "out", ffmpeg).status == "error"
    assert converter.convert_file(tmp_path / "missing", tmp_path / "out", ffmpeg).status == "error"
    cancel = threading.Event()
    cancel.set()
    results = converter.convert_batch([empty, empty], tmp_path / "out", ffmpeg, cancel=cancel)
    assert [item.status for item in results] == ["cancelled", "cancelled"]
    assert not (tmp_path / "out").exists()


def test_report_cannot_overwrite_source_or_result(media, tmp_path, ffmpeg):
    result = converter.convert_file(media["wav"], tmp_path, ffmpeg)
    for protected in (result.source, result.output):
        before = Path(protected).read_bytes()
        with pytest.raises(converter.ConversionError):
            converter.write_report(protected, [result])
        assert Path(protected).read_bytes() == before


def test_cli_writes_utf8_report_and_nonzero_for_failed_input(media, tmp_path, ffmpeg):
    report = tmp_path / "report.json"
    code = converter.main(["--convert", str(media["wav"]), str(media["no_audio"]), "--output", str(tmp_path / "out"), "--report", str(report), "--ffmpeg", ffmpeg])
    assert code == 1
    data = json.loads(report.read_text(encoding="utf-8"))
    assert [item["status"] for item in data["results"]] == ["ok", "error"]
    assert data["profile"] == {"codec": "mp3", "sample_rate": 48000, "channels": 2, "bitrate": 192000}


def test_gui_uses_same_converter_and_processes_ui_events(media, tmp_path, ffmpeg):
    tkinter = pytest.importorskip("tkinter")
    try:
        root = tkinter.Tk()
    except tkinter.TclError as exc:
        pytest.skip(f"GUI display unavailable: {exc}")
    root.withdraw()
    window = converter.ConverterWindow(root, Path(ffmpeg))
    window.output.set(str(tmp_path / "out"))
    window.add_paths([media["wav"], media["aac_wrong_suffix"]])
    ticks = []
    root.after(1, lambda: ticks.append(time.monotonic()))
    window.start()
    deadline = time.monotonic() + 20
    try:
        while window.busy and time.monotonic() < deadline:
            root.update()
            time.sleep(0.005)
        assert not window.busy
        assert ticks
        assert len(window.results) == 2
        assert all(result.status == "ok" for result in window.results)
        assert str(window.start_button.cget("state")) == "normal"
        assert "2 siap" in window.status.get()
    finally:
        window.cancel.set()
        if window.worker:
            window.worker.join(timeout=5)
        root.destroy()


def test_frozen_executable_batch(media, tmp_path, ffmpeg):
    app = os.environ.get("FNX_CONVERTER_EXE")
    if not app:
        pytest.skip("Set FNX_CONVERTER_EXE to test the actual packaged Windows executable.")
    output = tmp_path / "hasil 音楽 & ruang"
    report = tmp_path / "hasil.json"
    sources = list(media.values())
    process = subprocess.run([app, "--convert", *(str(path) for path in sources), "--output", str(output), "--report", str(report)], capture_output=True, timeout=90, creationflags=converter.CREATE_NO_WINDOW)
    assert process.returncode == 1  # The final video deliberately has no audio.
    results = json.loads(report.read_text(encoding="utf-8"))["results"]
    assert [result["status"] for result in results] == ["ok"] * 7 + ["error"]
    for result in results[:7]:
        converter.validate_mp3_profile(Path(result["output"]))
        subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-xerror", "-i", result["output"], "-f", "null", "-"], check=True, capture_output=True, creationflags=converter.CREATE_NO_WINDOW)
    assert not list(output.glob(".fnx-*"))
