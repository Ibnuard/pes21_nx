# Mini Soccer Game Plan — two-player visual proposal v3

Superseded by `MINI_SOCCER_CONCEPT_V4.md`: reuse the existing Game Plan
surrounding UI, change only the on-field arrangement and Mini Soccer's
Preset action to Tactic. The new bench cards, badges and action art below
are retained only as a previous design iteration.

This supersedes the single-team composition in v1 and v2. The user's target
is **two team panels visible simultaneously**, sized approximately like the
default Game Plan, with **seven players per team: one keeper and six outfield**.
This is a design proposal only; no runtime behavior is changed.

## Layout and art direction

Use the existing `source/gameplan_layout.h` proportions and the paired layout
in `source/overlay.c`: each group uses 47.5% of screen width, with 1.8% outer
margins and a 1.4% central gutter. At 1280 x 720, that is approximately
608 px per group, a 356 x 468 px pitch, and a 220 px bench column.

Each side contains its own navy crest header, pitch, scrollable portrait bench
and four action buttons. P1/P2 badges and lower-right pointers distinguish
controller ownership without changing the established navy/white/cyan palette.
Use the same pitch orientation on both sides, with each keeper at the bottom.

The starting shape is 2-3-1: one forward, three midfielders, two defenders and
one keeper. Portrait sprites, position chips and short names carry the lineup.
Seven visible bench rows are a scroll window, not a reserve-count restriction.
The single-team concept's large bench cards and player-detail pane are removed
to preserve native-size panels for two teams.

Each group has Substitute, Formation, Preset and Positions, matching the
current default menu labels. Use the existing sprite atlas and portrait loader
in a future implementation. Extra attributes and instructions belong in ZL
Info, not small gray copy inside the team panels.

## Interaction proposal

- Each controller owns its team's root focus, submenu, player cursor, bench
  scroll, selection and drag state. One player's navigation never moves the
  other player's focus. This independence still needs runtime implementation.
- At open, focus stays on the four action buttons. A enters a submenu first.
- Player focus uses blue corner brackets, plus a pointer anchored at the
  lower-right of the focused sprite. Ownership remains visible in the P1/P2
  pointer badge. Opening focus does not activate pitch editing implicitly.
- Tap A to choose a player then choose the swap target; hold A for the native
  drag interaction. B cancels the drag or backs out one submenu level.
- Bench navigation scrolls automatically and supports bench-to-bench reorder.
  Match substitution eligibility remains separate from visual bench order.
- Formation and Preset replace content within the owner's panel; they must
  not cover the other team's panel. Preview/confirm/cancel follows the default
  editor. Positions uses duty sprites and assigned portraits.
- R toggles condition; ZL opens contextual help. Root B leaves through the
  existing session save/confirmation flow. The shared footer uses B BACK so
  it does not imply one side can unconditionally exit the other player's edit.
- For a CPU opponent the same two-panel footprint can remain visible with
  the opponent marked COM and input ownership disabled; the rendered preview
  in v3 demonstrates the requested P1 versus P2 case.

## Implementation boundary

The experimental native adapter currently admits six actors per side. The
seven-player design will require coordinated admission, formation, identity,
substitution and both-controller work; this mockup does not implement that.
Names, portraits and crests are illustrative UI content, not a roster update
or a source of runtime player assets.

Artwork is generated with the built-in imagegen tool, using the v1 concept
and `icons-v1.png` as style references. Final prompt:
`mini-soccer-concept-v3.prompt.txt`. Output: `mini-soccer-concept-v3.png`.

Visual review: both team panels, fourteen starters (seven per side), two
2-3-1 labels, P1/P2 focus markers and seven visible bench rows per side are
present. This raster is an approximate composition reference, not pixel-exact
layout output. The miniature formation glyph is generic; implemented shape
thumbnails must use the actual seven-player formation coordinates. Preset
should use the existing save/load atlas glyphs in the implemented menu.
