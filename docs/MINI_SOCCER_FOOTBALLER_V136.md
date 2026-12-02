# Mini Soccer Become Footballer v136

This experimental submode selects one of the user's six admitted outfield
players after the final pre-match squad is committed. The existing team
selector, Game Plan, match engine, HUD, native AI and result flow remain in
use. It does not create a persistent career or a generated player.

## Native ownership

`mini_soccer_footballer.inc` uses the engine's fixed-player support setting
(`CursorChangeType = 3`) on the single local HOME pad. Both the base support
setting and the per-game override are fixed. `CursorData +0x24` holds the
fixed target; `+0x20` remains the real controlled actor. Native team AI
therefore owns every other admitted player, including the goalkeeper.

Two small native entries are guarded before replacement: `SetPlayerNo`
(28 bytes) and `GetCursorChangeType` (52 bytes). Their complete ordinary-mode
behavior is retained. At the live registry boundary the fixed-cursor binding
is finalized if initial cursor loading preceded native formation admission.
The SetPlayerNo boundary also retains the selected footballer if a native
forced switch, restart or L1 path requests another actor. Input buttons are
not discarded as a substitute for native fixed-player ownership.

Random selection uses the actual formation-slot/member/actor permutation,
excludes the keeper, and respects current entry flags. It is drawn once per
fixture from the six eligible players after the final lineup. The stable
member identity is resolved through the current native OrderInfo thereafter.
The kickoff reset waits for a fresh Pre import, even when the Hub's old
admission map is still marked ready. Earlier cursor-loader queries cannot
draw from that preview lineup. Possession changes, Pause and restarts cannot
draw another footballer. If
that member is substituted off or excluded, the cursor becomes invalid and
the remaining players stay under native AI; control is not silently handed
to the substitute. A new fixture/rematch resets selection. Exit restores the
original support setting at a verified live-registry boundary, without
dereferencing addresses from a destroyed fixture.

## Native player camera

The camera uses native PLAYER, not an added camera renderer. The supported
runtime converts tmpdb type **10** to registry type **4**, then native plugin
ID **8** (`VerticalCamera::ShotPlayerBallActive`). Its GetFixTarget returns
player-follow unconditionally for plugin 8. The converter's active, Normal
and BL camera copies all receive PLAYER and follow-player target **1**, so
the listener's later copy cannot restore Dynamic Wide.

The Mini camera options remain locked and display **PLAYER** for Become
Footballer. Other Mini submodes retain Dynamic Wide. Native replay, entrance
and set-piece camera transitions remain native. Camera framing and behavior
through all these transitions still require Switch acceptance testing.

## Guard and integration contract

The installer checks twelve complete native function fingerprints, including
the fixed-support setter, cursor switching boundary, live member resolver,
camera target selector, player-camera update and camera converter. It also
checks both relevant read-only conversion-table entries. All checks finish
before either entry is patched. An unknown body/table disables this submode
without disabling ordinary Mini Exhibition or Competition.

Include the runtime after `mini_soccer_players.inc`. The native pad loader's
post-return callback calls `mini_soccer_footballer_cursor_info_ready` after
ordinary ownership binding. The wrapper declares that callback before
`native_pad_lab.inc`. Begin requires a ready installer and an active Mini
session; the actual match bootstrap calls `prepare_match(seed)` after the
final squad commit. Camera conversion calls `camera_settings` after its
original conversion; preparation/restoration use tmpdb type 10, target 1.

## Evidence and verification

REA opened the user-owned ELF and verified SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
REA deep analysis was unavailable: Ghidra was unconfigured and the Windows
provider admits PE only; Hopper was unsupported and IDA unconfigured.
The findings above come from focused local pyelftools/Capstone static
inspection and bounded Unicorn execution, not from REA pseudocode or an
observed full match. Raw local output stays ignored under
`local-debug/mini-soccer-v136/footballer/`.

`tests/test_mini_soccer_footballer.py` exercises the production C policy:
permuted team mapping, six-player random coverage, delayed formation setup,
switch attempts, excluded players, substitution identity, mode exit and all
three native camera copies. The real installer rejects each altered native
body, either changed conversion table, and a truncated module before writing
hooks. Optional owned-library probes execute native GetCursorNo,
IsUserControlTeam, GetCameraTarget and GetFixTarget. They confirm one actor
owns the human cursor, team-wide control is absent, the camera selects that
same actor and PLAYER forces follow-player. The original tiny native bodies
also agree byte-for-byte with the C adapters outside the mode.

Switch testing must cover final-lineup selection, movement without the ball,
passes and shots by AI teammates, L1/automatic/restart cursor isolation,
the player camera through both halves, pauses and replays, substitutions,
rematch, and return to normal Exhibition/P2. Bounded host execution does not
claim those full-match visual or gameplay observations.
