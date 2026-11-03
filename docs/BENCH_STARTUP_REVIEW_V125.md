# Bench registration and startup review v125 / application 2.1.0

The refined report concerns exchanging two bench-list entries: moving a player
from the full-roster reserves into one of the seven registered match substitutes.
Scrolling alone did not solve it. A second bench selection replaced the first
selection, and releasing a carried reserve over another bench row never committed
the swap.

## Shared editor

Both input routes now call the existing native replacement transaction with the
registered bench member first. Its match order is 11–17; an unregistered reserve
has no match slot. This admits the selected reserve into that substitute slot
without changing the starting eleven. Two registered substitutes can also exchange
their order. The edited Match is rebound before publication, and rejected
transactions retain the previous squad and selected player.

Exhibition, Cup, League and Master League use this shared editor. Career office
plans retain their separate save route. After kickoff, the native registered
squad remains fixed: the fix does not allow an unregistered reserve into Pause.
Exchanging two reserves with no registered slot does not invent a new slot.
The scrolling, preset transaction and set-piece identity fixes from v124 remain.

Tests exercise the actual input dispatcher and transaction with both selection
directions, HOME/AWAY, registered substitutes, reserve admission, office saves,
live rejection, native rejection and rollback. A bounded ARM64 probe executes
the supplied native registered-bench exchange and checks all squad bytes, not
only the two expected order entries. It is not a complete match or Switch test.

## First launch and cumulative updates

The fresh-update Kick Off failure has a reproduced startup-audio lifecycle bug;
see [the coordinator and package audit](KICKOFF_FRESH_UPDATE_V125.md). Failure
notices keep the same hub, consume A/B, and require release before accepting a
new action. Closing a notice cannot accidentally issue another Play or Back.

The inspected cumulative package still carried v123 and omitted the changed
pitch patch. A rebuilt update must use the newly verified NRO and all 23 pinned
runtime updates, with Santiago Bernabeu intentionally excluded. An overlay also
leaves the old individual Yamal PAK from the base installation. Move it outside
the mounted Paks folder as specified by the update instructions; the combined
face package owns those assets now. Saves, presets and personal configuration
are not update payloads.

Missing players or distorted heads on the first launch are not established as
a shader-cache defect. The graphics review identified reproducible wrapper
context-ownership and lifetime defects. Their tests do not establish the cause
of the device screenshot. Preserve the first and second launch journals and
compare the same installed assets, teams and settings on hardware. Do not clear
a working cache to manufacture a reproduction.

## Playlist conversion

The separate Windows converter produces real MP3 audio for the existing menu
playlist decoder, including audio extracted from supported video files. It
does not change an extension to disguise another codec. See
[the converter guide](PLAYLIST_CONVERTER.md) for format, build and verification.

No backend, player database or save-format migration is needed for this review.
The application and Credits version remain 2.1.0; v125 is the internal review
and client-build marker. Device acceptance remains separate from host tests,
native-function probes, build verification and package hashing.
