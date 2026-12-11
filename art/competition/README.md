# Shared competition action sprites

Cup and League use a single two-by-two atlas for kits, standings, settings and saving.
Generate it with `python art/frontdoor/build_menu_icons.py`. The same silhouettes
appear in the match and career menus. The competition renderer crops them at the
bottom right of its cards and applies 20% opacity. The source PNG and the embedded
`data/competition_actions_v1.bin` contain identical bytes.
