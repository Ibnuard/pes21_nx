# Mini Soccer Game Plan — existing UI reuse, v4

Current user direction supersedes the redesign in v3: reuse the existing
Game Plan interface. Only adapt the on-field composition to seven players
per team and replace the Mini Soccer Preset action with Tactic.

This image records the design proposal. The implementation is documented in
`docs/MINI_SOCCER_GAMEPLAN_V132.md`.

## Preserve the existing interface

Use the shared paired renderer in `source/overlay.c` and the dimensions in
`source/gameplan_layout.h`. Both teams remain visible for P1/P2. Each group
is 47.5% of screen width; the existing header, pitch rectangle, bench column,
action row and footer stay in their current positions.

Preserve the default font, colors, panel surfaces, crest placement, owner
label, helper mapping and lower-right cursor. Bench rows remain the existing
position/name/rating rows with their scrolling behavior. The four action
buttons keep their existing text-only presentation. No new bench heading,
portrait cards in the bench, oversized action sprites, controller badges,
or extra bottom title from v3 should be carried into the implementation.

## The two intended differences

1. On field: exactly seven visible players per team, one goalkeeper and six
   outfield. The initial proposal is 2-3-1. Use existing portrait cutouts,
   compact black role/rating plates and white names, arranging them with more
   space because there are fewer players. Both keepers appear at the bottom
   of their respective editing pitches. No hidden eleven-player placeholder
   slots should remain in navigation.
2. Mini Soccer action row: Substitute, Formation, **Tactic**, Positions.
   This is a mode-specific Tactic entry, not a global rename of Preset and
   not a Preset action with a different label. Other modes keep their menus.
   The exact Tactic options must follow the engine's supported controls and
   can be defined in the implementation step; do not promise unused settings.

The established focus behavior still applies: start on the four root buttons,
A enters the chosen menu, player selection uses corner-only borders and a
lower-right cursor, drag and bench scrolling follow the default editor, and
B backs out through existing save/confirmation handling. Each controller
owns its team's focus and editing state. In the current paired pre-match root,
the left helper is B Hub and the right helper is B Ready; in-match B returns
to Pause. Preserve these contextual labels and the current controller-profile
mapping. Do not replace them with the prior mockup's universal B Back label.

The user's final correction overrides the generated image: show the cursor
**only after Substitute is entered**, limited to field and bench. A cursor
drawn on a root action in the concept image must not be implemented.

## Later implementation boundary

At the time of this proposal, the native experiment had a six-actor adapter. Enabling a seven-player
editor also requires coordinated actor admission, identity mapping, formation
and substitution work. This visual change alone does not implement those.
No runtime sources, native data, rosters or saves were changed for this mockup.

## Artwork

`mini-soccer-concept-v4.png` is a visual approximation generated with built-in
imagegen. The user's existing Game Plan screenshot is the style reference;
v3 is only a reference for the two-team composition and sample seven-player
lineups. Exact implementation must reuse the existing renderer and assets,
not reproduce generated deviations. Names, ratings and portraits are
illustrative. Prompt: `mini-soccer-concept-v4.prompt.txt`.

Visual review confirms seven starters on each pitch, paired native-style
bench lists, compact text-only action rows with Tactic on both sides, and
the separate P1 Hub / P2 Ready helper labels. Runtime dimensions, font and
asset sampling remain authoritative over the generated mockup.
