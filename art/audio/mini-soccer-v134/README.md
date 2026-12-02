# Mini Soccer court calls v134

Eight original generated calls: **Hey!**, **Over here!**, **Come on!**,
**Hey! Hey!**, **Let's go!**, **Oi!**, **Here! Here!**, **Yeah!**

The WAV masters are mono PCM16 at 48 kHz, with a −6 dBFS peak target, short
fades and a 130–6800 Hz speech band. They contain no native game recordings.
`provenance.json` records the stock voices, source and processed hashes,
model/license references, exact authoring dependencies and processing.

Authoring uses `tools/generate_mini_soccer_calls.py` and
`tools/stage_mini_soccer_calls.py`. The optional authoring model is Kokoro
v1.0 (Apache 2.0), from the pinned ONNX model-files-v1.0 release; it is kept in
the local model cache. No model or synthesis software ships with the game.

The runtime bank can be reproduced directly from these WAVs: pack their PCM
data in the `clips` order from `provenance.json` using the staging tool's
`pack()` function, then check its SHA-256 against `bank_sha256`. The binary
bank lives in the local delivery, under `switch/pes21_nx/Audio/`.

The preview presents the calls close together for review. Gameplay adds
7–14 seconds of quiet between completed calls, varied low gain and light
stereo placement. The voice intensity and actual Switch mix still require
listening on the target device.
