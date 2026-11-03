# Mini Soccer v129: crowd audio and referee presentation

The CHANT setting previously called `SetGameOptionVolume(3, value)`. On the
compatible Mobile 5.3.0 runtime that operation controls four audio categories,
including `OptVol_On_the_Field`. Muting it therefore also muted the match sound
effects. Both ordinary modes and Mini Soccer now use the named
`OptVol_Crowd` category directly. Mini forces that category to zero and restores
the ordinary CHANT preference when the mode ends.

Mini also hides referee models through the native visual setter. Referee rules,
foul/card decisions, stoppages, whistle commands, player admission and collision
are untouched. The ordinary build does not install this visual hook.

## Native evidence

Evidence was collected from the locally supplied `dist/pes21_nx/libUE4.so`
(SHA-256 `a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`).
Inspection output remains under ignored `local-debug/mini-soccer-v129/`.
Automatic execution review blocked cleanup of temporary native evidence.
No proprietary instructions or sound assets are included in this document.

| Native boundary | RVA | Bytes / FNV-1a | Verified contract |
| --- | --- | --- | --- |
| `sound::sys::Interface::SetGameOptionVolume` | `0x6d00730` | 160 / `e19df6e5` | Option 3 writes Crowd, Stadium Music, SA, then On the Field. |
| `sound::sys::Interface::SetCategoryVolume` | `0x6d00598` | 28 / `60eba5ff` | `(const char *, float) -> int32_t`; returns -1 before sound initialization, otherwise forwards the named category. |
| `KS::CInfBase::SetCategoryVolume` | `0x77e4730` | 4 / `3cb7ff56` | Forwards to the category controller. |
| `KS::CCtrlBlk::SetCategoryVolume` | `0x77ef018` | 68 / `108df295` | Calls the CRI category setter with the supplied name; returns zero after the call. |
| KS category PLT | `0x37e3c10` | 16 / `d630e64a` | Shared boundary for both named category writes and game-option writes. |
| `sound::sys::MatchInterface::Init` | `0x6d032d8` | 96 / `39280b2a` | Initializes the match sound owner; wrapper reapplies policy after its original call. |
| Match sound Init PLT | `0x38c4670` | 16 / `e793ef43` | Dedicated match sound initialization call boundary. |
| `draw::Human` constructor | `0x7b22abc` | 412 / `e7a4b349` | Stores its `HumanKind` argument at +8. |
| `draw::Human::SetDisp` | `0x7b23f04` | 36 / `2dc69dd8` | Masks requested bool to bit 0, stores +0x56, then forwards to renderer +0x440 / vtable +0x18 when present. |

The game-option table at `0x9437e98` maps indices 0–6 to:

| Option | Category |
| --- | --- |
| 0 | `OptVol_Menu_SFX` |
| 1 | `OptVol_Menu_Music` |
| 2 | `OptVol_Commentary` |
| 3 | `OptVol_Crowd` (also changes 4, 5 and 6) |
| 4 | `OptVol_SA` |
| 5 | `OptVol_Stadium_Music` |
| 6 | `OptVol_On_the_Field` |

A bounded native caller scan also identified game-option writes in
`main::ListenerStartInit::RecvMessage` (`0x61e4918`) and
`menu::MyClubSoundSetting::{LoadSettingValue, SaveSettingValue, InitMobile}`
(`0x688e574`, `0x688e620`, `0x688e738`). The menu settings can be applied after
match audio initialization. An Init-only write or cached frame synchronization
therefore cannot enforce Mini's crowd policy on its own. The shared category
PLT filter clamps an exact `OptVol_Crowd` write while Mini is active. It forwards
all other names, volumes and return values, including null-name validation, to
the untouched KS function entry. The 4-byte KS entry is never overwritten.

Native `FixDemoManager::CreateHumanReferee` supplies HumanKind 2 to
`FixDemoHuman::CreateHuman`. Its `IsReady` path subsequently passes that same
kind to the `draw::Human` constructor. The optional wrapper follower already
constructs HumanKind 2 as well. The visual filter therefore uses a proven kind,
not a player number, renderer asset name or match-rule object.

## Adapter and integration

`source/mini_soccer_presentation.inc` validates all required symbols and bytes
before installing any hook. Optional lookups are nonfatal and bounded. The
installer returns readiness to Mini's capability gate.

- Include/install it for both builds so ordinary CHANT receives the audio fix.
- Call `mini_soccer_presentation_sync(pause_settings_chant)` after preference or
  Mini flag changes. A game-thread boundary may also call it: identical effective
  values in the same mode are cached and produce no additional native write.
  A mode transition reasserts the desired preference even if both targets are zero.
- Use this same helper for the CHANT row. A separate category write must not
  bypass its cached state.
- The dedicated match-sound Init wrapper calls the native initializer first,
  preserves its return value, invalidates the cached audio state, and reapplies
  the preference. A failed call before global audio initialization is not cached.
- Native settings reloads pass through `mini_presentation_category_filter`, so
  a later option-3 write cannot re-enable Mini crowd. The filter does not change
  supplied levels of other categories. Outside Mini every native request passes
  through unchanged.
- DEBUG_LOG may compose `diagnostic -> filter -> native`. Before adopting that
  chain it checks `mini_presentation_category_hook_owned(module)`, which accepts
  only the exact two `hook_arm64` instruction words and this filter's destination.
  An unrelated or partially patched branch is not accepted as our hook.
- In Mini, make `referee_probe_scene_active()` return the existing hidden scene
  state. This avoids unnecessary follower pose work and keeps its own visibility
  cache coherent if a model survives a mode transition.

The visual adapter replaces the complete small `SetDisp` body with equivalent
C semantics. It only clamps HumanKind 2 during Mini; all other cases preserve
the native boolean masking, visibility-byte update and renderer delegation.
Changing the function entry also reaches the optional follower's direct native
function pointer. No actor is destroyed or removed from gameplay registries.

The sound policy writes only `OptVol_Crowd`. It does not normalize unrelated
volume settings, stop the shared sound engine, cancel individual voices, alter
the ball-effect cue path, mute commentary or change music. Since the ordinary
CHANT handler now uses the same narrow setter, CHANT OFF before entering Mini
no longer leaves a broad field-SFX mute behind.

The previous wrapper CHANT toggle is session-only: its preference is a static
default-ON flag, and its sole native action was `SetGameOptionVolume`. That
function forwards category writes directly to CRI without saving sound settings.
The separate native `MyClubSoundSetting::SaveSettingValue` calls
`sys::SaveData::SaveSoundSetting` before applying volumes; the wrapper CHANT
handler does not call that path. On a fresh launch, native startup reapplies
`sys::SaveData::GetSoundSetting(SoundType 2)` through option 3. Thus an old
wrapper CHANT OFF is not a persisted mute requiring migration. If the actual
native saved sound-effects preference is zero, Mini preserves that intentional
mute instead of forcing every field effect to maximum volume.

## Verification and remaining device check

`tests/test_mini_soccer_native_presentation.py` contains:

- Host execution of the actual C adapter, including ordinary build gating,
  Mini entry/exit with both ordinary preferences, deduplication, sound-init
  failure/retry and reapplication after the original match initializer. Exact
  category matching, native error propagation and diagnostic composition are
  exercised independently of the optional runtime. Ordinary and experimental
  installer probes fail each preflight guard in turn, require zero partial
  writes, and reject truncated or foreign hook ownership.
- Bounded ARM64 execution of native option 3 proving the four category writes,
  with commentary and field-only controls as comparisons. A later native reload
  runs through the real C filter after its cache is valid, verifying that crowd
  stays zero while supplied field, stadium and announcement levels survive.
- Native-versus-C equivalence of the visibility setter outside Mini, including
  no renderer, visible/hidden values and native bit masking.
- Mini filtering for referee versus other HumanKind values, checking that no
  unrelated model bytes change.

`tests/test_mini_soccer_settings.py` also executes the actual General and Camera
menu functions with and without profiling. It verifies Mini's six rows, working
commentary controls after CHANT is hidden, bounded focus navigation, a locked
native Dynamic Wide type, and restoration of all ordinary camera presets.
The existing ordinary General settings test now expects the crowd-only helper
for CHANT and native option 2 only for commentary.

The ARM64 probes require the ignored compatible local library and Unicorn;
missing optional fixtures report a skip. These checks establish the native
contracts and policy isolation. Hardware still needs a pass through Mini
entrance, play, replay, pause, rematch and an ordinary match, confirming audible
kick/pass/shot sounds, muted crowd, hidden referee models and restored ordinary
preferences. They do not substitute for listening to the final Switch mix or
observing a rendered frame.
