# Mini Soccer Story

## v159 Story presentation and penalties

The in-game match environment sets penalty kicks on and extra time off for
Weekly Tournament fixtures. A tied match uses the native penalty shootout
continuation and writes the cup result after the shootout. Story training
and Mini Competition keep their original rules.

The Story preview uses the editable hair material's shared color atlas
without a second tint. Tournament uses a full-width connected bracket.
Upgrade uses a single attribute list and a purchase panel showing the
current rating, new rating, balance and cost.

## v158 Weekly Tournament

Each in-game week has an eight-club knockout bracket. The bracket is saved
when drawn and uses the character's current OVR and the local club ratings.
Regular is the first difficulty band. Later bands and finals raise the CPU
level. Level scores go to the native penalty shootout. Once the cup is over,
Start Next Week draws a new bracket and resets round training availability.

Wins earn NX Cash. Winning the final grants an additional title prize.
Training and losses grant no NX Cash. Upgrades spend the saved balance to
raise one attribute and feed the new value into the native player's match
data. The existing three slots retain their profiles, EXP and quest progress
when migrated to the weekly format.

Install `StoryPreview/appearance.bin` alongside the v151 `player.mesh`. The
catalogue stores the accepted preview meshes' native face and hair keys in the
same order. The match asset loader resolves those keys for the created player
without changing their squad identity or any other player's assets. The local
preview builder writes both files together.

## v157 live P1 and PLAYER camera

Story confirms the incoming member from the live lineup and entry flags in
the native cursor writer, including restarts. The writer restores the saved
HOME seat around the native cursor update. The input adapter accepts the fixed
character and leaves parked CPU seats alone. The journal records the lineup
swap, P1 handoff and the first native input route to the character.

The native camera selector reads a private MatchEnv copy once it sees the
fixed player on the field. The copy supplies PLAYER plugin 8 and the player
target. The original MatchEnv stays available to the engine, and the normal
selector still decides when to use a replay, restart or ordinary camera.

## v156 PLAYER camera and spectator HUD

Story applies the camera change in the native `CameraControl` update after
the published P1 seat owns the player. The native MatchListener commits the
camera mode and target before `CameraControl` reads MatchEnv. The runtime
journal records the request, then records when native PLAYER plugin 8
activates. Leaving the lineup requests Dynamic Wide again.

Bottom nameplates use the same live-match and scoreboard visibility checks
while spectating and while controlling the player. The extra HOME name above
the pitch is still suppressed during COM vs COM.

## v155 P1 handoff after substitution

The v154 Switch journal shows the Story request queued in minute 40,
published to match flow, and the new player registered on the field. The
handoff then waited for HOME's controller. The saved HOME P1 seat now lives
for the fixture and is restored in the writable CursorInfo snapshot even
when substitution replaces the read snapshot's address. The published pad,
personal input ID, fixed cursor, and actor are checked before switching
camera and clock. This uses the scripted reservation with Auto Sub OFF.

## v154 native substitution publication

The Story scheduler now queues its reservation in the HOME TeamAI write
payload after the native team update. The engine publishes it to the snapshot
consumed by its dead-ball flow. The native match clock callback confirms
the new live player order and hands over controls without needing a HUD
or controller callback. Earlier builds queued on the read payload, which
could be replaced by the next native publication.

The runtime journal distinguishes a queued request, publication to match
flow, and confirmed player entry. The clock keeps its faster rate while the
player waits, then changes to the five-minute rate at handoff.

## v153 spectator clock and Pause

The created player's portrait appears on the pitch diagram in Game Plan and
in the Player Hub. Bench rows use the ordinary list layout.

Official fixtures use the native three-minute clock rate while the created
player waits on the bench. Entry switches the timer coefficient to the
five-minute rate. The score, current minute, and stoppage time carry on from
the same match. A starter begins at the five-minute rate. Training keeps its
existing duration. B in a locked live Game Plan returns to Pause with either
team on the screen, and B in Pause invokes the native Return footer.

## v152 match entry and portraits

The Player Hub and the created player's Game Plan card share the editor's
chest-up portrait. Use Y to save in the Player Hub. Future Quest pages list
their objectives and rewards while progress is locked.

Official fixtures run for five minutes, with read-only General Settings and
Game Plan before kickoff and at half-time. At zero EXP the match can reserve
the player from minute 40. It requests the substitution by minute 45 to
target entry by minute 55 through a native stoppage. Spectator controls
support pause and replay skip. Training applies the PLAYER camera after
the starter and fixed cursor are ready.

Keep the v151 `StoryPreview/player.mesh` when updating to the v152 NRO.

## v151 appearance catalogue and quest rewards

The editor reads an index of the locally prepared PES faces and editable hair.
Only the body, boots, selected face, and selected hair are loaded for a render.
The original four choices retain their indices. The reader accepts up to 256
entries in each category. Real head meshes in the preview and the match's
native editable appearance follow their respective renderers.

The shirt-number screen displays directional button sprites beside the number.
Official Game Plan can be opened before kickoff and from Pause to inspect the
squad. Its locked view offers bench scrolling and uses the default portrait
for the created player. Training keeps its difficulty selector and editor.

Every level has three quests with individual EXP rewards. A completed match
or training credits its actions to the level at the start of the fixture.
Each reward is granted once. The next level starts with fresh counters;
previous levels show the progress recorded before promotion. Old saves keep
their existing EXP. The new quest counters start with the first new result.

Install the v151 `StoryPreview/player.mesh` together with the v151 NRO. Use
the same build command below with a local export tree containing the desired
stock `RealFace` and `EditHair` meshes and the associated face diffuse textures.

## v150 character framing and career levels

Face and Hair use a front-facing portrait framed at the chest. Height and
Weight show the entire player. The local model uses four stock PES head
meshes and editable hair. Every part is skinned to a frame from the original
PES21 player entrance idle. The existing in-match appearance pipeline still
uses the native editable presets.

Play Match fixes the opponent difficulty at Superstar and switches to Legend
at level 15. Training exposes COM Level in pre-match settings. The Story
level starts at 1 and advances every 25 EXP through level 25. Quests show
one progress bar for each level. Official and training results both count.
A finished season can still open Quests from the recap. The existing career
save carries the EXP and statistics needed to derive these values.

The v150 NRO expects the v150 `StoryPreview/player.mesh`. Generate it with
the stock mesh exports from the Android PAK, owned PES21 `dt12_g4.cpk` and
`dt13_all.cpk` inputs, and the compatible Mobile ELF. The tool requires NumPy,
Pillow, pyelftools and Unicorn for the offline build.

```powershell
python tools/build_story_player_preview.py <export-root> <runtime>/StoryPreview/player.mesh --demo-cpk <dt12_g4.cpk> --body-cpk <dt13_all.cpk> --mobile-elf <libUE4.so>
```

## v149 model in Create Player

The v148 device journal ended at the native preview window constructor. v149
draws the player in the existing Create Player panel, starting on the name
field. The same preview is available on Squad Number and Player Hub. Face,
hair, height and weight update the rendered model.

The editor uses the stock PES Mobile outfield body, generic head, boots,
editable hair meshes and the original diffuse textures. The preview uses a
neutral kit. Face choices apply the Story skin palette and a small head shape
adjustment to the generic mesh. The match keeps its established native player
appearance path.

Install `StoryPreview/player.mesh` beside the NRO. This model is built locally
from the installed Android ETC1 PAK. The menu reads it once, renders the
source triangles with a depth buffer and caches the result until the
appearance changes. The profile portrait remains available when the local
model file is missing or invalid.

The preview uses glTF and PNG exports from the owned
`PesMobile-Android_ETC1.pak`. The current generator consumes the
`Assets/character` tree below the export root.

Keep the generated model, stock exports and their textures in ignored local
paths. The build tools and runtime reader are the public source.

## v148 career slots and 3D preview

Open Become Footballer and select New Game or Continue. Each has three slots
and displays the saved name, club badge, matchday and EXP. Earlier saves appear
in Slot 1 using their existing files. Selecting an occupied slot in New Game
asks for confirmation. The save updates when character setup finishes.

R requests the original PES player renderer and applies the current face,
hair and body settings to its preview. Before club selection it uses an
installed club as the kit source. After selection it uses the chosen club.
B returns to the same menu.

The preview waits for the next controller poll, verifies the native graphics
and squad data, and uses the same-team load path that skips the forced
uniform and character cache reset. The runtime journal records window
creation, player preparation and native readiness separately. Verify the
model and its appearance selections on Switch.

## v147 native preview and Story fixtures

Open Become Footballer with A. Press R on Create Player to inspect the current
face, hair, height and weight in the native 3D viewer. The creator preview
uses a display kit. Squad Number and Player Hub use the chosen club kit and
shirt number. B returns from the viewer to the same field or menu.

Play Match opens the Mini Soccer pre-match setup for the next scheduled club.
Official matches last seven minutes. Below 300 EXP the character starts on
the bench and native team AI runs both teams. Story requests a legal
substitution during the configured entry window. Fixed-player controls and
the Player camera take over when the character enters. From 300 EXP the
character starts in their role. Training starts the character in a
three-minute fixture. A completed fixture advances the existing save and
opens the receipt with EXP and quest progress.

The profile decorates a validated HOME slot in the runtime Match copy. It
uses the stock generic face and hair asset paths and a neutral Game Plan
portrait. The slot retains its native storage identity so the match plan
and substitution system can resolve it. Story uses the existing commentary
bank. Native match ratings still come from the underlying roster slot while
Story records training attributes and displays its own OVR.

Local checks cover the exact Mobile ABI fingerprints, the profile's body
fields, the match-local bind, and the launch and receipt routes. Use a device
to check the rendered presets, kickoff, substitution and result in sequence.
The scene runtime log records the profile, model, match, and bench handoffs.

## v142 UI preview

On the Mini Soccer menu, highlight Become Footballer. X opens the Story UI
preview with Create Player, club and shirt selection, hub, quests, and result
cards. The preview uses the runtime renderer and controller routes. Preview
results are sample data and have no save. A opens the existing Become
Footballer match. Competition now has its own autosave and offers a new season
from the completed table.

## v145 Become Footballer entry

A opens Create Player for a new career. Choose a club and free squad number
to save the profile and open Player Hub. Re-entering Become Footballer resumes
the saved profile or season recap. The Story demo is still available with X.

In v145, the created-player match binding was gated. The live profile could be
created and saved, and the Player Hub offers Quests and R for 3D Preview.
Play Match and Training show a status message until the binding is available.
Y from the Mini Soccer mode menu still starts the separate native Bench Test.

## v143 experience display and player preview

The profile groups EXP with the player's name, position, OVR and starter
status. Before promotion it shows progress to 300 EXP. After promotion the
bar is full and the number shows total EXP. Official and training results
animate the same bar from its pre-match value to its new value. Quest progress
is displayed on the Quests page.

The menu uses portrait sprites in this build. The local Mobile ELF has a
native 3D capture route in `TestCaptureUniform::drawThisPlayer`. Static
inspection shows that it creates a `draw::Human` from a `tmpdb::Player` and
calls the shared draw-cache and uniform-manager cleanup APIs. Its destructor
also ends the shared human renderer. The Kits child loads PNGs, and its
inactive overlay capture helper uses framebuffer readback. A live Story
viewport needs the created player's
match-local runtime identity and an isolated preview lifecycle to use the
same model, hair, body and kit as the match.

## v144 native model preview

R opens 3D Preview from Squad Number and the Story hub. The Mobile
`TestCaptureModel` pipeline loads a sample from the selected club with its
home kit. It applies the created player's height, weight and shirt number
to a temporary value. Face and hair are the sample player's, so the screen
labels the render SAMPLE APPEARANCE. The Story profile still shows its
portrait and EXP bar.

The experiment runs through the menu game thread after checking the exact
native functions and shared renderer ownership. It drives the native
single-model loading and camera updates without starting the capture batch.
B returns to the same Story screen. Exiting or timing out destroys the native
preview and restores the renderer quality and debug display settings.
The preview writes no roster data.

On Switch, open the preview, check the kit and model, then press B. Repeat
from the hub, cancel once during loading, and start an Exhibition match after
returning to the main menu. The `mini story model` lines in
`scene-runtime.log` record admission, loading, readiness, and release.

## Native bench test

Y opens Bench Test when the locally owned Mobile ELF passes the runtime
fingerprints. Select a club, then start the usual pre-match flow. This is a
seven-minute match with an existing registered HOME substitute. The test
detaches the human HOME cursor in the bench phase, queues an eligible native
member change during the 65–75 window, and waits for actual field admission
before binding fixed-player controls and requesting PLAYER camera.

Look for `mini story lab` lines in `scene-runtime.log`. The expected sequence
identifies the fixture, queued substitution, admitted player and minute,
camera request, and full-time totals. The counters use native per-member
statistics for tackles won, completed passes, shots on target, and goals.
Host checks establish how the native reservation tuple is stored and how
the cursor registers CPU ownership. They do not demonstrate a full match.

The nine-match Story state, Training reward calculation, quests, and promotion
have separate host coverage. The v147 test build adds match-local binding and
the career handoff described above.
Use the bench test to verify both teams move as COM, substitutions execute at
a legal stoppage, only the entering player is controlled, and leaving the mode
restores original input and cameras. An ordinary Exhibition/P2 match after
the test is part of the hardware check.

## Completed passes and hair in v161

Story tracks the native completed-pass total for the created HOME member when
the record writer processes a pass. A delayed HUD snapshot cannot lower that
total. The active level receives quest progress when the match result commits.

The character editor and match model use black for every selected hairstyle.
The match atlas is a separate local package. To regenerate it from the compatible
owned Mobile base PAK, run `python tools/build_mini_story_hair.py <base-pak>
<output-dir>` and place the resulting PAK in `PesMobile/Content/Paks`. The
builder preserves each alpha mask and keeps the original hair texture in place.

## UI assets

`data/mini_story_portraits.bin` is a transparent PNG atlas made with the
built-in ImageGen tool. Rows select one of four fictional faces and columns
select four hairstyles. It supplies menu portraits only. The prompt requested
a square 4-by-4 atlas of aligned, photorealistic adult footballer busts in
unbranded royal-navy jerseys, with separate Southeast Asian, Black,
Mediterranean, and South Asian identities. Each row repeats its identity with
shaved, buzzed, textured, and wavy hair.

### ImageGen prompt

> Create one transparent sprite atlas, square canvas, exactly 4 columns by 4 rows, for original fictional adult footballer profile portraits in FootballNX. Each of the 16 equally sized cells contains one separate waist-up or chest-up front-facing cutout, centered, aligned at the same vertical level, with generous clear transparent margins on every side so no silhouettes touch cell edges. Heads and shoulders fully fit in their own cells. All wear the same clean rich royal navy athletic jersey with restrained lighter shoulder seams, no logos, no crests, no text. Polished realistic game roster photography, natural soft stadium-style light, neutral expressions, sharp faces and clean silhouette. Row 1 is the same Southeast Asian man in all four cells, row 2 the same dark-skinned Black man, row 3 the same light olive-skinned Mediterranean man, row 4 the same brown-skinned South Asian man. Within EACH row, the four columns are four hairstyles on the same person: 1 shaved head, 2 short buzz cut, 3 textured crop, 4 medium short wavy hair. Keep all identities original and visually distinct across rows. Transparent background and gutters. No borders, text, labels, shadows outside the silhouettes, props, or extra heads. Use an even mathematical grid with portrait centers at 12.5%, 37.5%, 62.5%, 87.5% in each direction.
