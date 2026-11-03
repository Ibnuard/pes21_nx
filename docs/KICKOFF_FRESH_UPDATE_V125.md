# Fresh 2.0.0 overlay / Kick Off admission — v125

The reported sequence is a fresh FootballNX26 base installation followed by the
FootballNX27 update: selecting Kick Off briefly shows loading and returns to
the same hub. The game remains running. No matching device scene journal was
available during this investigation, so the precise device terminal reason is
still unknown.

## Reproduced lifecycle issue

The selected-roster commentary coordinator previously treated an already busy
native startup/language load as a terminal Play failure. Its runtime wrapper
had already enabled the loading cover, then immediately restored the setup hub
with reason 13 (`PRIOR_LOAD_BUSY`). This reproduces the reported visible
sequence when a pending startup request is modeled, without a bad squad or
missing audio file. It establishes a source bug and plausible timing cause,
not proof that reason 13 occurred on the user's device.

The coordinator now waits for the existing native request to finish, without
publishing a selected bank or issuing a second request. Once idle, it builds
and validates the frozen selected bank and uses the existing guarded native
request/mount proof. A repeated menu tick cannot repeat that request or Play.

Both waits are bounded: at most 30 seconds for an earlier native load and a
separate 30 seconds for the coordinator's own request to complete. Preparing
the bounded bank remains synchronous as before. Cancelling the first wait
does not cancel or drain a native request owned by startup. Changed selection,
selector exit and stale completion cannot resume an abandoned Play.

Timeout, missing/corrupt assets and unsafe mount results retain the hub and
open a concise Kick Off notice with relevant recovery steps. The scene journal
records a numeric reason and human-readable recovery text. Cancellation and
an invalidated selection do not create an error notice. Structural Match
validation and mounted-generation identity checks remain strict; there is no
unproved audio fallback into gameplay.

## Actual package audit

Read-only inspection covered `dist/Prod/FootballNX26.zip`, the cumulative
`dist/Prod/FootballNX27 UPDATE V2.1.0` folder and its nested ZIP. The ZIP and
folder agree by member size/CRC for all included runtime files. All 22 present
required v123 payloads match the previously pinned SHA-256 values; Bernabeu
was deliberately excluded.

The inspected cumulative package still contains the v123 NRO
(`b86d6fa01d97c48ecff792f9e9d852412d1db877ab98aba22de20dd7d2d14243`),
so it does not contain the subsequent v124 or v125 source fixes. It also omits
the changed `PesMobile-Android_ETC1_P.pak` pitch patch. A base overlay therefore
retains the old 3,613,319-byte pitch PAK instead of the pinned 3,613,308-byte
replacement. That is a packaging discrepancy; none of the hub Play gates
checks this pitch PAK, so it does not establish the loading-to-hub cause.

The base's old individual Lamine Yamal PAK remains present after a simple
overlay and duplicates twelve assets in the combined Balanced-v55 face PAK.
The update instructions already require moving that old PAK out of the mount
folder. This is an asset ownership conflict, separate from the coordinator
failure. No user's installed files, saves or package payloads were changed by
this audit.

Bernabeu's absence is safe for this menu: its historical catalog ID is not
selectable, installation enumerates only installed selectable packages, and
the runtime retains the native shell if a replacement cannot load.

The base English `10_PLAYER.acb` is exactly 6,262,016 bytes with FNV-1a
`53615d7fd617655f`, matching the native bank pin. The actual production bank
preparation function also succeeds against the cumulative `FootballNX.assets`
and pinned catalog for Barcelona/Manchester United and three former worst-cost
pairs. The largest checked bank is 7,739,602 bytes and peak builder scratch is
15,093,093 bytes. These checks validate file compatibility for those cases;
they do not observe a native loader or Switch sound playback.

Ignored receipts are under `local-debug/gameplan-roles-v125/`:
`cumulative-overlay-audit.json`, `actual-update-bank-prepare.json`, and
`startup-before-fix.json`. The latter records two production-glue regressions
that fail with the previous coordinator and pass with the new wait.

## Verification

The focused reload/runtime suite passes 79 cases, covering the actual runtime
gate, a busy first load progressing to exactly one accepted mount and Play,
timeout, cancellation, changed selection, four mount leases and strict unsafe
failure handling. Device validation remains necessary with the final matched
NRO: repeat a first launch, select Kick Off directly, and retain the new notice
or `scene-runtime.log` if admission still fails.
