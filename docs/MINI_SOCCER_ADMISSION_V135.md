# Mini Soccer admission and native controller pairing — v135

Both Number of Player choices could report package/native setup unavailable
before reaching team selection. Startup installs weather before Mini Soccer.
Both use fixture-environment PLT slot `0x387b510`: weather replaces it, then
Mini's pristine-slot guard rejects our own replacement and clears player
admission. This source-level conflict does not establish that arena files were
missing from the user's SD card.

Mini still validates all 25 native function fingerprints. The shared slot may
be pristine, or contain the exact weather wrapper branch and destination with
its original binding matching the guarded native initializer. Only that owned
replacement is composed. Unknown instructions, destinations, bindings or native
bodies still reject admission before any Mini hook is written. Initialization
runs once, then weather settings, then Mini's two offside flags; normal matches
keep the native rules.

P2 Continue now always opens the same native Change Grip/Order implementation
used by ordinary 2 Player entry, even when two slots are already connected.
Cancellation or failure returns to Number of Player at 2 without opening team
selection. Successful pairing updates the HID snapshot from the applet result,
so a stale polling frame cannot reject two connected players. The separate
Kick Off recovery gate skips the applet when both slots remain connected.

`test_mini_soccer_startup.py` runs both real installers in production order
using optional legally supplied native bytes, then tests environment chaining,
normal/Mini transitions and five ownership/body corruptions. Native ARM64
bodies are hashed, not executed by this host test. Frontend tests exercise the
real applet boundary with pairing success, cancellation, stale sampling and
Kick Off recovery. Hardware still needs COM and P2 entry, cancellation/retry
and Kick Off checks on Switch.

App version stays 2.1.0. Arena assets and court audio are unchanged from v134;
audio work is deferred for this revision. Only the NRO changes over v134.

Local verification passed 151 focused/regression tests and 463 subtests. The
historical `test_native_gamepad_lab.py` source-string suite has 51 passes and
12 failures; the exact same 12 fail against an ignored copy with the v135
controller edits reverted. These cover older carousel, helper, Game Plan and
asset-linking strings. They are recorded separately in the package receipt;
no all-green full-suite or Switch acceptance is claimed.
