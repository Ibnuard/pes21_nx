#!/usr/bin/env python3
"""Author original short court calls locally with Kokoro v1.0 ONNX.

Optional PC-only dependencies: kokoro-onnx==0.4.9, onnxruntime, soundfile.
The official model-files-v1.0 model and stock voices must be cached locally.
No model, phonemizer, network request or speech synthesis runs on Switch.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.metadata
import json
from pathlib import Path
import time

MODEL_SHA = "7d5df8ecf7d4b1878015a32686053fd0eebe2bc377234608764cc0ef3636a6c5"
VOICES_SHA = "bca610b8308e8d99f32e6fe4197e7ec01679264efed0cac9140fe9c29f1fbf7d"
CALLS = [
    ("hey_near", "Hey!", "am_michael", 1.05),
    ("here", "Over here!", "am_fenrir", 1.12),
    ("come_on", "Come on!", "bm_lewis", 1.15),
    ("hey_far", "Hey! Hey!", "am_fenrir", 1.02),
    ("lets_go", "Let's go!", "am_puck", 1.12),
    ("oi", "Oi!", "bm_lewis", 1.05),
    ("on_me", "Here! Here!", "am_michael", 1.16),
    ("yeah", "Yeah!", "am_eric", 1.12),
]


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--model", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    model = args.model/"kokoro-v1.0.onnx"
    voices = args.model/"voices-v1.0.bin"
    if digest(model) != MODEL_SHA or digest(voices) != VOICES_SHA:
        raise ValueError("Use the official model-files-v1.0 model and voice pack")
    args.out.mkdir(parents=True, exist_ok=True)
    import numpy as np
    import onnxruntime as ort
    import soundfile as sf
    from kokoro_onnx import Kokoro

    options = ort.SessionOptions()
    options.intra_op_num_threads = 2
    options.inter_op_num_threads = 1
    options.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    session = ort.InferenceSession(str(model), sess_options=options,
                                   providers=["CPUExecutionProvider"])
    engine = Kokoro.from_session(session, str(voices))
    report = {"model": "hexgrad/Kokoro-82M", "model_version": "1.0",
        "onnx_release": "https://github.com/thewh1teagle/kokoro-onnx/releases/tag/model-files-v1.0",
        "weights_sha256": MODEL_SHA, "voices_sha256": digest(voices),
        "license": "https://huggingface.co/hexgrad/Kokoro-82M/blob/main/LICENSE",
        "voice_policy": "Named stock synthetic voices; no person reference or custom voice cloning",
        "hardware_listening_verified": False,
        "authoring_versions": {key: importlib.metadata.version(key)
                               for key in ["kokoro-onnx", "onnxruntime", "numpy", "soundfile"]},
        "clips": []}
    for name, text, voice, speed in CALLS:
        started = time.monotonic()
        samples, rate = engine.create(text, voice=voice, speed=speed,
                                      lang="en-gb" if voice.startswith("bm_") else "en-us")
        if samples.ndim != 1 or not np.isfinite(samples).all() or not 0.1 <= len(samples)/rate <= 3:
            raise ValueError("Invalid or overlong speech result")
        path = args.out/f"{name}.wav"
        sf.write(path, samples, rate, subtype="PCM_16")
        clip = {"id": name, "prompt": text, "voice_preset": voice, "speed": speed,
                "sample_rate": rate, "duration_s": len(samples)/rate,
                "generation_s": round(time.monotonic()-started, 2), "sha256": digest(path)}
        report["clips"].append(clip)
        (args.out/"generation.json").write_text(json.dumps(report, indent=2)+"\n")
        print(json.dumps(clip), flush=True)


if __name__ == "__main__":
    main()
