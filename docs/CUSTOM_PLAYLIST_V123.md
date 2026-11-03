# Menu music during scene loading, v123 / application 2.1.0

The user confirmed v122 playback on Switch, then reported native menu music
returning during team selection -> prematch hub and hub -> match loading.
The source gate explicitly excluded every `pes_controller_2p_transition_active`
surface. Those transitions also retire the previous visible menu before the
next surface is ready, so testing only menu/selector/hub visibility cannot
retain music ownership. This is distinct from the v122 input-format failure.

## Ownership correction

The game-owner policy now treats the existing loading/VS cover as a frontend
audio owner. It keeps both the custom PCM gate and the acquired native menu
category mute during loading. Existing Manager broadcasts, Pause and match
results remain excluded. A live control context is excluded after loading;
temporary native context during the covered load does not release its owner.
Accepted menu/loading handoffs retain the mute lease and reset the bounded
native acquisition budget for the new scene. Repeated native overrides within
one scene still fail after three acquisitions; a latched failure still requires
OFF/ON. This permits normal native playback-control reconstruction without
turning loading into an unrestricted retry loop.

Ordinary menus still require a one-second heartbeat. Confirmed loading
publishes a separate state with a bounded 60-second heartbeat, allowing the
worker and output callback to continue while synchronous scene construction
temporarily stops controller updates. This does not alter the 750 ms decoder
starvation fallback, decoder budget, gain capture or native call policy.
OFF and generation changes close output immediately.

The existing `kickoff_loading_reveal` callback is the end boundary. Native
entrance/card presentation or the first live gameplay callback releases the
VS cover and now immediately publishes playlist OFF as well. No native mixer
call is added to these callbacks; the next serialized controller tick restores
the acquired category mute through the existing adapter. Match audio retains
its normal output route. Returning to a menu reuses buffered PCM.

## Version and verification

`Makefile` supplies both NACP `APP_VERSION` and `PES_NX_VERSION`; both are now
2.1.0. Credits consumes that compile-time value. Delivery verification reads
the actual embedded NACP display version and checks the compiled Credits text.
The internal client build marker is `fnx-online-v123`.

Executable host regressions cover the actual scene-policy and reveal
functions, native mute continuity across both reported loads, immediate PCM
closure before another controller tick, match/watch exclusions, long loading
without pad updates, lease expiry, OFF, and worker refill after ordinary menu
heartbeat expiry. They also retain the v122 format-error and v121 ownership,
gain, scheduling and output regressions. Host tests are not proof of Switch
scene timing; the new transition behavior needs a device pass.

The release uses the same runtime pair `e861c583ec78e9ae`, 53,248-byte dummy
patch OBB and nine paired inputs as v122. No save reset, music conversion,
backend update or replacement game assets are needed for this change.

The completed audio/UI batch passed 61 tests and 335 subtests (one optional
Windows host-library case unavailable); 25 additional entrance, Game Plan and
frontend lifecycle tests passed. A real host-libmpg123 integration passed 188
paced blocks with zero short blocks and zero faults, including a loading gap
of over two seconds without controller publication. The production policy,
worker, adapter and reveal functions run in that integration; native category
calls are mocked and Switch AudioOut is not emulated.

The ARM64 build completed with all 249 pinned source/build files unchanged and
all nine paired inputs matching v122. The verifier checked all four native
ABI bodies, ELF/NRO segments, icon, embedded NACP version `2.1.0`, compiled
`Version: 2.1.0` Credits text and every ZIP entry. NRO SHA-256:
`b86d6fa01d97c48ecff792f9e9d852412d1db877ab98aba22de20dd7d2d14243`;
build ID `6c0b129f504c28f66703c729289e6ce1d53dee00`.
