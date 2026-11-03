# Game Plan, repeated office entry and snow — v126

This revision follows the v125 Switch review. The user confirmed that a newly
saved formation preset also failed to load, and that an on-field player did not
start moving when A was held during a match. App metadata and Credits remain
2.1.0; the release journal and HTTP client marker identify review v126.

## Preset and Master League corrections

The preset failure is reproduced with the actual full-roster appointment table:
its reserve tail contains roster indices beyond the eighteen registered player
keys. Treating that tail as registered MemberIds rejected an otherwise valid
new save. Restore now rekeys the registered lineup and duties by identity and
keeps the current native reserve tail. The native return buffer is also sized
to its audited 56-byte ABI; the serialized settings payload remains 52 bytes.
See [preset evidence](GAMEPLAN_PRESET_REVIEW_V126.md).

Master League restores its current plan on the second office opening, which
exercised that same rejection. Office entry additionally waits for the native
search-window squad admission before opening the editor. Failed admission
returns to the owning office without replacing its saved plan. Three successive
open/edit/save/close cycles are covered by the
[office regression](MASTER_GAMEPLAN_REOPEN_V126.md).

## Live field dragging

The custom editor now owns the native-input dispatch before the hidden native
Game Plan cursor. Previously both could receive input while the live child
continued publishing its cursor heartbeat. Pre-match editor input had no such
native child.

Both pre-match and live gesture consumption now run through the existing
game-thread Pad::Update route. The native live-child hook continues to admit
the editor and hide its underlying widgets; it no longer consumes a second
gesture tick. A held A and analog movement therefore progress without requiring
another native child callback. Release still commits through the existing
native formation store and side-scoped save. Live substitution limits and the
in-match bulk preset lock are retained.

Executable regressions fail on the previous native dispatch and on the previous
Pad path that skipped a live editor. They pass with the new routes, checking both
human sides, movement direction, release/save/re-read and isolation of the other
tactic. These are host reproductions of the routing weaknesses, not a recorded
reproduction of the user's entire Switch session. Static inspection of native
Window::UpdateMain does not prove callback starvation in a steadily open child;
the exact device-only drag trigger remains unconfirmed.

The ordinary release journal records at most sixteen completed live field hold
gestures, with side, slot, duration, final position and whether native coordinates
changed. It records no player identity and does no per-frame file logging.

## Snow surface coverage

The right-side Low pitch material variants were absent from the exact shader
allowlist. They now receive the existing snow/wet surface treatment; dry UV,
texture, alpha and depth behavior is preserved. The change is in the NRO and
does not replace cooked stadium assets. Native shader admission and 72 GLSL
compilations are documented in [snow coverage](SNOW_PITCH_COVERAGE_V126.md).

## Verification and delivery

Focused executable tests cover preset files and native settings ABI, the shared
restore transaction, career reopening, live drag and substitution, and the
existing pre-match lineup/Kick Off boundary. The snow review separately covers
the relevant material regressions. The combined Game Plan gate has 100 passing
tests and eleven native subtests; one optional historical Switch-log check is
skipped. Two old pre-match C fixtures initially lacked declarations for the
Manager paths. Those fixtures were updated and the affected tests passed on
recheck; the initial failure log is retained. No production change was needed
for these test-harness failures. The weather gate has 29 passing tests and 628
material subtests, including 72 original/patched GLSL compilations.

Frozen source/input hashes, the build log,
and exact NRO/ELF/icon/NACP validation are saved under
`local-debug/review-v126/` with a distributable verification receipt.

The v126 patch replaces only `switch/pes21_nx/pes21_nx.nro` in an installed v125
runtime. It needs no backend, database, save-format or game-asset update.
Older FNX26 installations still need the previously audited cumulative runtime
update before this NRO-only patch.

Switch acceptance remains required: save and immediately load a new preset;
open the same Master League editor three times; hold A and move/release an
on-field player during Pause, then reopen; and view both halves of a snowy
pitch. If live drag still fails, retain `scene-runtime.log` from that session
before relaunching so the bounded gesture evidence is available.
