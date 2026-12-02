# Mini Soccer Competition — v136

The experimental Competition session contains the selected club and nine
distinct clubs drawn from the eligible club catalogue. One single round-robin
gives each team nine matches, balanced across five home and four away fixtures
for the selected club. There is no knockout stage after the ninth match.

`mini_soccer_competition.c` wraps the existing `LeagueTournament` scheduler,
result simulation and ranking. Points are 3/1/0; ties use goal difference, goals
scored and team ID. Four COM fixtures are simulated only after a valid finished
human result advances that matchday. The seed fixes both the opponent draw and
COM results; rendering and fixture previews never advance simulation.

The frontend supplies club-only catalogue IDs. The engine accepts at most
1,024 pool entries, ignores zero, duplicate and selected-club entries, and
requires nine distinct opponents. Begin builds a bounded temporary object and
commits only after successful initialization. Invalid input or allocation
failure leaves an existing session unchanged.

Native handoff admits one fixture only after success. Results require matching
team identities and valid scores, and can be committed once per admission.
Native P1 may remain HOME even for scheduled away games: the engine reverses
the score when the supplied native team order is swapped. Returning without a
finished result releases admission while retaining the unplayed fixture.

This first experimental version is **session-only**. It neither writes nor
loads Cup, League or Master League saves. Restarting the application clears the
session. The delivery notes disclose this limitation before installation.

Run `python -m pytest tests/test_mini_soccer_competition.py -q` for deterministic
schedule/draw coverage, input boundaries, failed handoffs, abort/retry,
duplicate results, native home/away normalization, nine-game completion,
standings scoring and independent sessions without filesystem writes.
