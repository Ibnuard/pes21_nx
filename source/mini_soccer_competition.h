#ifndef PES21_MINI_SOCCER_COMPETITION_H
#define PES21_MINI_SOCCER_COMPETITION_H

#include <stdint.h>

#include "league_tournament.h"

#define MINI_SOCCER_COMPETITION_TEAMS 10u
#define MINI_SOCCER_COMPETITION_MATCHES 9u
#define MINI_SOCCER_COMPETITION_MAX_POOL 1024u

typedef struct {
  uint32_t index, matchday, home, away;
} MiniSoccerCompetitionFixture;

/* Experimental session state. Zero-initialize or reset before first use;
 * keep separate from Cup/League save objects. */
typedef struct {
  LeagueTournament league;
  uint32_t selected_team, pending_fixture;
  uint8_t valid, match_active, result_received;
} MiniSoccerCompetition;

void mini_soccer_competition_reset(MiniSoccerCompetition *competition);
/* pool contains eligible club IDs supplied by the catalogue adapter. Zero,
 * duplicate and selected-team IDs are ignored; at least nine others are needed.
 * Invalid arguments leave an existing competition unchanged. */
int mini_soccer_competition_begin(MiniSoccerCompetition *competition,
    uint32_t selected_team, const uint32_t *pool, uint32_t count, uint32_t seed);
const LeagueTournament *mini_soccer_competition_league(
    const MiniSoccerCompetition *competition);
int mini_soccer_competition_complete(const MiniSoccerCompetition *competition);
uint32_t mini_soccer_competition_champion(
    const MiniSoccerCompetition *competition);
/* Read-only; scheduled HOME/AWAY may differ from the native P1-at-HOME order. */
int mini_soccer_competition_next_fixture(
    const MiniSoccerCompetition *competition, MiniSoccerCompetitionFixture *fixture);
/* Call after the native hub handoff succeeds. Failure does not consume a game.
 * An active admission cannot be rearmed by repeated handoff notifications. */
int mini_soccer_competition_handoff_result(
    MiniSoccerCompetition *competition, int opened);
int mini_soccer_competition_match_active(
    const MiniSoccerCompetition *competition);
/* Retains the admitted pair after scoring advances the next matchday. */
int mini_soccer_competition_match_fixture(
    const MiniSoccerCompetition *competition, MiniSoccerCompetitionFixture *fixture);
/* Accept a finished result only once per admitted match. Team identities allow
 * native HOME=selected_team even when the real scheduled fixture is away. */
int mini_soccer_competition_record_result(MiniSoccerCompetition *competition,
    uint32_t native_home, uint32_t native_away,
    uint32_t home_goals, uint32_t away_goals);
/* Release admission when returning to the hub. Returns 1 if a score was
 * committed, 0 for an aborted/unfinished match. Fixtures are never forfeited. */
int mini_soccer_competition_return_from_match(
    MiniSoccerCompetition *competition);

#endif
