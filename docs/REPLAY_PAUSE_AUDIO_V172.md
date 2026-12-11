# Celebration composition and pause volumes

The reported black screen occurs during the goal celebration while the HUD
continues to draw. A host test reproduced stale scene selection when one framebuffer
name was reused with a new color attachment. `glBindFramebuffer_diag` now
uses the attachment inspected at each departure from the draw target.
An empty attachment clears the pending source. Pending composition expires
at the frame boundary.

Version 173 also covers an intermediate color pass after a camera cut. A
fullscreen draw can recover an earlier completed color and depth target when
the draw samples that texture and the dimensions match. High's unit 1 scene
and the direct unit 0 pass take precedence. Scene records are invalidated when
their framebuffer is reused, and consumed at composition or swap. Native
celebration and fade logic use their existing paths.

Core framebuffer, viewport and draw functions obtained through
`eglGetProcAddress` now use the same wrappers as imported calls. This keeps
scene selection available across both native rendering routes. The existing
release compositor performs its fullscreen draw before subsequent native UI.
Host checks cover all three resolution presets, independent read/draw
framebuffers, attachment reuse and removal, sampler restoration and GL error
ownership. The reported Switch celebration still needs an on-device retest.

The Exhibition hub plays a 1.2-second gesture once when a featured player
loads. HOME uses the upper-arm motion from a local FL27 arm-folding clip.
AWAY interpolates the neutral arm rotations to the existing hands-on-hips
pose. Both use fixed legs, torso and head through the transition. The baked
last frame on each side matches the original idle palette byte for byte.
The existing private render targets continue to update one featured player
per presentation.

`FootballNX.assets` now also carries the Exhibition model, kit and motion
banks, Story mesh and appearance catalogue, Mini Soccer metadata and court
audio. Large banks read bounded slices. The bundled copy takes precedence
when present and the previous loose files are usable with legacy installs.
Native PAKs are mounted by the engine at their regular paths.

Pause General Settings exposes Commentary Volume, Match SFX Volume, Menu SFX
Volume and Music Volume. Left and Right adjust by ten percentage points.
A advances the value and returns from 100 percent to zero. The native save
owner stores each edit, and the live audio option receives the saved level.
The scrollable list shows ten rows in ordinary modes and nine in Mini Soccer,
which hides Chant SFX. Story locks its first five gameplay rows and allows
volume edits.

## Native audio mapping

The compatible local Mobile library has SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
Bounded ARM64 execution of its `MyClubSoundSetting` load and save functions
establishes the mapping below.

| Setting | Saved SoundType | Live option |
| --- | --- | --- |
| Menu SFX | 0 | 0 |
| Music | 1 | 1 |
| Match SFX | 2 | 3 |
| Commentary | 3 | 2 |

Option 3 controls crowd, stadium music, stadium announcements and field
effects. Crowd policy reapplies the saved match-effects level when Chant is
enabled. Mini Soccer clamps crowd to zero and applies the field-effects level
to its generated court audio. Updating Music also refreshes the custom
playlist's gain while it owns the native music mute.

Native getters run on the game thread when audio initializes and the pause
page opens. Atomic percentage snapshots supply the renderer. Sound entry
points are checked against the compatible library before they are used.
REA identified the supplied artifact. Its native decompiler providers were
unavailable on this host, so instruction inspection used the existing local
ELF reader and Capstone. Proprietary evidence stays local.

The Windows Unicorn native probe completed successfully after printing its
known memory-map diagnostic. Switch listening and celebration visibility remain
device checks. Install the v173 NRO over the prepared v171 runtime, open
Pause General Settings, change each volume and reopen the game to check
persistence. Check a goal celebration, replay and the return to live play.
