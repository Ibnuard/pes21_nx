# Mini Soccer Game Plan — visual proposal v2 (7v7)

Superseded before rendering by `MINI_SOCCER_CONCEPT_V3.md`: the user requires
two default-sized team panels in one screen for P1 and P2. This intermediate
single-team revision has a saved prompt but no generated v2 artwork.

User correction: **seven players per team: one goalkeeper and six outfield
players**. This replaces the six-player assumption in v1. It does not mean
six strikers: the six outfield players cover defence, midfield and attack.

Default proposed shape is **2–3–1**, excluding the goalkeeper from that label:
two defenders, three midfielders, one forward, plus one goalkeeper. Further
formation thumbnails may use 2–2–2 and 3–2–1; each must total six outfield
players and exactly one keeper.

Preserve v1's established navy/white/cyan visual direction, portrait-led
layout, six visible scrollable reserve cards, four sprite-led menu tiles,
and normal controller helper bar. Six visible reserves are only a scroll
window, not a six-reserve limit or the on-field player count.

Opening focus stays in the four menu buttons. A enters the chosen submenu;
player focus uses blue corner brackets and a lower-right anchored pointer.
Hold A carries a portrait, release confirms a valid target, and B cancels.
Detailed information stays in ZL Info. See v1 for the remaining proposed
interaction flow; its six-player formation/count references no longer apply.

This is a visual design only. The current runtime still has a six-actor
experimental adapter; a later implementation must change admission, identity
mapping, formations, substitutions and both teams consistently to seven.
This mockup does not itself change gameplay, persistence or the player DB.
Names and portraits are illustrative.

Unrendered intermediate prompt: `mini-soccer-concept-v2.prompt.txt`.
Use the v3 proposal for the current composition and final artwork.
