# Mini Soccer Game Plan — visual proposal v1

Superseded by `MINI_SOCCER_CONCEPT_V3.md`: the user corrected the target to
7v7, one goalkeeper plus six outfield players, and two simultaneous team
panels. This first 6v6 image remains only as an earlier design iteration.

Design only. This proposal does not modify runtime behavior or enable the
currently fixed-squad prototype's editor. Player names/portraits in the mockup
are illustrative, not a database or roster update.

## Layout at 1280 × 720

- Existing ice-white geometric background and navy team header.
- A centered, wider shared panel: approximately 55% compact pitch, 45% bench.
- Six prominent portraits in a 2–2–1 shape plus goalkeeper. Their names and
  position chips are the main labels. No eleven-player placeholder slots.
- Bench as six portrait cards per visible window (three columns, two rows),
  with a visible scroll rail. Additional reserves remain reachable by stick
  navigation. Focus automatically scrolls the selected card into view.
- Four sprite-led menu tiles: Substitute, Formation, Tactic, Positions.
- The normal navy controller-helper strip stays at the bottom.
- Long explanations and detailed attributes move to ZL Info, a contextual
  popup. Avoid small gray descriptions inside each tile.

## Focus and interaction proposal

1. Opening focus stays in the four bottom buttons. Up does not jump directly
   onto the pitch or bench until A enters the chosen submenu.
2. Substitute: stick navigation snaps to players, rather than moving a free
   mouse cursor. The target has blue corner brackets; the pointer remains
   anchored at its lower-right corner.
3. A tap selects a player, then another A confirms the swap. Holding A carries
   the portrait: show a translucent portrait at the target and preserve a dim
   source silhouette until release. B cancels without changing the squad.
4. Reordering two bench players uses the same interaction, including across
   scroll windows. In-match eligibility/bench limits must come from native
   rules rather than visual ordering alone.
5. Formation: replace the bench pane with small pitch thumbnails. Keep the
   six-player arrangement visible on the large pitch. A confirms, B cancels
   the preview. Proposed thumbnails: 2–2–1, 1–3–1, 2–1–2. These are proposed
   options; the current runtime supports only its fixed 2–2–1 adapter.
6. Tactic: use sprite choices for attacking/defensive behavior and a short
   label; show additional explanation via ZL. Positions: role sprites for
   captain, corners, free kicks and penalties, with the assigned portrait.
7. R toggles condition visibility consistently with other Game Plan modes.
   B exits the submenu first; Save & Back applies only at the root menu.

## Rendering contract for a later implementation

Reuse the existing `art/gameplan/icons-v1.png` sprite atlas, Switch button
assets and shared portrait loader. The exact atlas bounds are already in
`icons-v1.json`. Future focus/drag code must use the normal editor's input
semantics, while a Mini Soccer adapter owns the six admitted identities.
Keep native member identity distinct from formation slots and actor order.

Player-face and crest assets must be loaded from the user's local runtime;
the concept image is not a new source of player database assets. This visual
proposal is not approval to bypass native substitution or persistence rules.

## Artwork provenance

Mockup generated with the built-in imagegen tool. Prompt:
`mini-soccer-concept-v1.prompt.txt`.

Style inputs: a user-supplied Game Plan screenshot,
`art/gameplan/icons-v1.png`, and `art/frontdoor/flat-white-v3.png`.
The reference screenshot remains in the user's local attachment directory.
