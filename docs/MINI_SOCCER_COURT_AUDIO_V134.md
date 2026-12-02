# Mini Soccer v134: sparse court calls

The experimental Mini mode keeps its crowd bus muted and adds short generated
player calls through the wrapper's existing 48 kHz stereo AudioOut path. Court
calls use one predecoded mono PCM voice, a 5 ms attack and 30 ms release, light
stereo placement, and a 7–14 second gap after each completed call. The first
call waits 3.5–6.5 seconds after live play starts or resumes. Adjacent calls
cannot repeat the same clip. No stadium roar or continuous crowd loop is added.

The game-thread owner preloads the optional `Audio/mini-court-v134.bin` bank
when Mini is selected. Its exact size/FNV fingerprint and every bounded PCM
range are checked before publishing immutable process-lifetime samples. A
missing or damaged bank is attempted once and leaves the existing field SFX
available. Loading/hashing and the two bounded journal notes run outside the
PCM lock. The output callback has no storage access, allocation, decoder,
logging, native audio call, second device or spinning lock.

The scene publisher admits only live Mini play in native phases 1, 3, 5 or 7,
with a current offensive/defensive input owner. Loading, pause, result pages,
recorded replays and fixed demos stop the calls. A publication older than
500 ms or a regressing clock also fades the current voice. Each resume starts
a new quiet delay instead of replaying an interrupted call immediately.

The successful native `OptVol_On_the_Field` setter is observed for the owned
voice's gain. It is not rewritten. Native mute/volume preferences therefore
also affect the added calls. The PCM mixer adds with saturation and leaves
native samples exactly unchanged between calls. Ordinary release builds
compile no-op entry points and do not load a court bank.

## Original audio authoring

`tools/generate_mini_soccer_calls.py` uses the public
[Kokoro v1.0 model](https://huggingface.co/hexgrad/Kokoro-82M), through the
pinned [model-files-v1.0 ONNX release](https://github.com/thewh1teagle/kokoro-onnx/releases/tag/model-files-v1.0).
The exact model and stock-voice fingerprints are checked before local CPU
inference. Its [Apache 2.0 license](https://huggingface.co/hexgrad/Kokoro-82M/blob/main/LICENSE)
and model provenance are recorded with the selected clips. Named stock voice presets
provide variation; no named person or user voice is supplied or imitated.
The model and authoring environment stay in the local cache and never ship
with the game.

`tools/stage_mini_soccer_calls.py` trims quiet edges, filters to 130–6800 Hz,
normalizes each selected call to −6 dBFS peak, adds short edge fades, and writes
mono 48 kHz PCM16 WAV masters plus a contiguous bounded runtime bank. Each
clip is limited to three seconds, the bank to sixteen clips/two MiB. The
provenance file retains prompts, seeds, voice presets, source/processed hashes
and processing parameters. The runtime catalog pins the staged bank.

Generated speech can mispronounce short exclamations. Candidate transcripts assist selection but
do not establish how natural the voice sounds. The preview and Switch listening
test remain the evidence for style, balance and actual speaker playback.

## Verification and device acceptance

`tests/test_mini_soccer_audio.py` executes the production mixer, owner and
scene gate with controlled PCM: malformed banks, saturation, fades, field
mute, contention, stale publication, gaps, repetition, nonexperimental identity,
and the placement before the existing AudioOut submission. Presentation tests
also check that observing field volume preserves native arguments and results.

On Switch, play Mini for at least one minute and confirm sparse calls under
the ball sounds, then pause, enter Game Plan, replay a goal and return to the
mode menu. Ordinary Exhibition should retain its established audio. Inspect
the `mini court audio` notes in `scene-runtime.log` for bank readiness and
samples consumed; those notes are not a claim of verified speaker audibility.
