# Mini Soccer Story v142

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

The created-player match binding is still gated. The live profile can be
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
have separate host coverage. Full Story admission remains gated while the
match-local created-player binding and the live handoff need verification.
Use the bench test to verify both teams move as COM, substitutions execute at
a legal stoppage, only the entering player is controlled, and leaving the mode
restores original input and cameras. An ordinary Exhibition/P2 match after
the test is part of the hardware check.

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
