# Exhibition pre-match preview

Exhibition displays the two club crests, names and current starting XIs in the
centre. The native Game Plan and Kits routes remain the source of truth. A
featured outfield starter is chosen once per fixture and stays featured after
opening a subpage. Moving that player to the bench triggers a new choice.
The pool contains only starters with a verified mesh for their native player
data ID. The v164 selector reads it from the native player record when Game
Plan caches the squad. A club crest fills the model panel when there is no
compatible starter.

On the first model frame, HOME uses FL27's folded-arms menu pose
(`match_home10.gani`) and AWAY uses its hands-on-hips pose (`match_away08.gani`).
The model bank stores both poses for each mesh. The side selects its palette
on every draw. Subtle breathing offsets the upper body by up to two millimetres
vertically and three in depth, with a separate phase on each side. Head and
neck move together. The feet stay planted.

Each model renders into a 472 by 720 colour target with key, fill and rim
lighting and mipmapped materials. The oldest eligible model refreshes first,
at up to 12.5 Hz per side and at most one model draw per menu swap. Asset
decompression runs on a worker. The fitted heel is about 21 mm closer to the
ankle at its rear edge. The shortened toe, tucked tongue and lower sock keep
their native UVs.
The uniform atlas retains the Mobile texture resolution.

## Switch presentation

Settings offers three resolutions for the Exhibition hub, other menus and
matches. Low uses 960 by 540, Standard uses 1280 by 720, and High uses 1920
by 1080. Standard is the default for existing installations. The choice is
saved immediately and applied when the game is reopened, so the Switch window,
Android surface, view rectangle and input coordinates start at the same size.
The renderer uses 100 percent screen percentage. The hub renders its two
player preview textures separately.

## Local assets

Generate the kit cache from the installed FL27 Mobile `LooseCpk` pair.
`Uniform16` contributes the top 384 rows of the body atlas. Its selected
native skin supplies the remaining 128 rows. Original UVs and texels keep
logos and sleeves in the positions used by the stock body mesh.

```powershell
python tools/build_exhibition_hub_kits.py <LooseCpk> <runtime>/ExhibitionPreview/kits.bin
```

`tools/build_exhibition_hub_players.py --help` lists the local inputs for
`ExhibitionPreview/models.bin`. Supply the runtime's Mobile PAK layers, native
skeletal exports and the local FL27 PC `Data/dt12_g4.cpk`. The builder verifies
that the PC skeleton matches the audited Mobile rig, exports faces and hair by
native ID, and samples the two FL27 clips. `model-report.json` records player
IDs and club coverage. The v169 renderer reads v163, v165, v166 and v167 banks using their settled pose. The two distinct side poses and corrected heels require the v169 model bank. The kit cache covers the supported `DEF` kits from the supplied CPK pair.

## Switch check

Open Match, Exhibition and select two clubs with supported kits. Test
navigation during the first model loads and while both models are idling.
Change the kit for each side and return to the hub. Change a featured
starter in Game Plan and confirm its lineup row and model update. Start a
match and return to the hub. Test each Resolution choice after reopening the
game and verify both views reach every edge of the display. For Standard,
`scene-runtime.log` should report `match display: v172 target=1280x720
buffer=1280x720 EGL=1280x720`. The `match render 3D` entry records the viewport
and scene texture at the first live composition of each match. The
`exhibition preview` journal records the
model bank status, eligible starters, the player and uniform IDs sent to the
worker, and render target setup.
