#include "mini_soccer_competition.h"

#include <stdlib.h>
#include <string.h>

static uint32_t mini_competition_random(uint32_t *state) {
  *state ^= *state << 13;
  *state ^= *state >> 17;
  *state ^= *state << 5;
  return *state;
}

void mini_soccer_competition_reset(MiniSoccerCompetition *competition) {
  if (competition) memset(competition, 0, sizeof(*competition));
}

int mini_soccer_competition_begin(MiniSoccerCompetition *competition,
    uint32_t selected_team, const uint32_t *pool, uint32_t count, uint32_t seed) {
  if (!competition || !selected_team || !pool ||
      count < MINI_SOCCER_COMPETITION_MATCHES ||
      count > MINI_SOCCER_COMPETITION_MAX_POOL || competition->match_active)
    return 0;

  uint32_t eligible[MINI_SOCCER_COMPETITION_MAX_POOL];
  uint32_t eligible_count = 0u;
  for (uint32_t i = 0u; i < count; i++) {
    const uint32_t team = pool[i];
    if (!team || team == selected_team) continue;
    uint32_t j = 0u;
    while (j < eligible_count && eligible[j] != team) j++;
    if (j == eligible_count) eligible[eligible_count++] = team;
  }
  if (eligible_count < MINI_SOCCER_COMPETITION_MATCHES) return 0;

  const uint32_t effective_seed = seed ? seed : 1u;
  uint32_t random = effective_seed;
  uint32_t teams[MINI_SOCCER_COMPETITION_TEAMS] = {selected_team};
  for (uint32_t i = 0u; i < MINI_SOCCER_COMPETITION_MATCHES; i++) {
    const uint32_t pick = i +
        mini_competition_random(&random) % (eligible_count - i);
    const uint32_t swap = eligible[pick];
    eligible[pick] = eligible[i];
    eligible[i] = swap;
    teams[i + 1u] = swap;
  }

  /* Build transactionally outside the render/input stack. This allocation is
   * bounded and freed immediately; no saved Cup or League object is reused. */
  MiniSoccerCompetition *draft = calloc(1u, sizeof(*draft));
  if (!draft) return 0;
  const int initialized = league_tournament_init(&draft->league, teams,
      MINI_SOCCER_COMPETITION_TEAMS, &selected_team, 1u, 0, effective_seed);
  if (initialized) {
    league_tournament_set_system(&draft->league, LEAGUE_SYSTEM_STANDINGS);
    league_tournament_set_tiebreak(&draft->league, LEAGUE_TIEBREAK_GOAL_DIFFERENCE);
    draft->selected_team = selected_team;
    draft->pending_fixture = UINT32_MAX;
    draft->valid = 1u;
    *competition = *draft;
  }
  free(draft);
  return initialized;
}

const LeagueTournament *mini_soccer_competition_league(
    const MiniSoccerCompetition *competition) {
  return competition && competition->valid ? &competition->league : NULL;
}

int mini_soccer_competition_complete(const MiniSoccerCompetition *competition) {
  return competition && competition->valid &&
      competition->league.phase == LEAGUE_PHASE_COMPLETE;
}

uint32_t mini_soccer_competition_champion(
    const MiniSoccerCompetition *competition) {
  return mini_soccer_competition_complete(competition)
      ? competition->league.knockout.champion : 0u;
}

int mini_soccer_competition_next_fixture(
    const MiniSoccerCompetition *competition, MiniSoccerCompetitionFixture *fixture) {
  if (!competition || !competition->valid ||
      competition->league.phase != LEAGUE_PHASE_TABLE) return 0;
  uint32_t index = UINT32_MAX;
  if (!league_tournament_next_human(&competition->league, &index, NULL, NULL) ||
      index >= competition->league.fixture_count) return 0;
  if (fixture) {
    const LeagueFixture *next = &competition->league.fixtures[index];
    fixture->index = index;
    fixture->matchday = competition->league.active_matchday;
    fixture->home = next->home;
    fixture->away = next->away;
  }
  return 1;
}

int mini_soccer_competition_handoff_result(
    MiniSoccerCompetition *competition, int opened) {
  MiniSoccerCompetitionFixture fixture;
  if (!opened || !competition || competition->match_active ||
      !mini_soccer_competition_next_fixture(competition, &fixture)) return 0;
  competition->pending_fixture = fixture.index;
  competition->match_active = 1u;
  competition->result_received = 0u;
  return 1;
}

int mini_soccer_competition_match_active(
    const MiniSoccerCompetition *competition) {
  return competition && competition->valid && competition->match_active;
}

int mini_soccer_competition_match_fixture(
    const MiniSoccerCompetition *competition, MiniSoccerCompetitionFixture *fixture) {
  if (!mini_soccer_competition_match_active(competition) ||
      competition->pending_fixture >= competition->league.fixture_count) return 0;
  if (fixture) {
    const LeagueTournament *league = &competition->league;
    const LeagueFixture *match = &league->fixtures[competition->pending_fixture];
    fixture->index = competition->pending_fixture;
    fixture->home = match->home;
    fixture->away = match->away;
    fixture->matchday = 0u;
    while (fixture->matchday + 1u < league->matchday_count &&
        league->matchday_first[fixture->matchday + 1u] <= fixture->index)
      fixture->matchday++;
  }
  return 1;
}

int mini_soccer_competition_record_result(MiniSoccerCompetition *competition,
    uint32_t native_home, uint32_t native_away,
    uint32_t home_goals, uint32_t away_goals) {
  if (!mini_soccer_competition_match_active(competition) ||
      competition->result_received || home_goals > 99u || away_goals > 99u ||
      competition->pending_fixture >= competition->league.fixture_count)
    return 0;
  const LeagueFixture *fixture =
      &competition->league.fixtures[competition->pending_fixture];
  if (native_home == fixture->away && native_away == fixture->home) {
    const uint32_t swap = home_goals;
    home_goals = away_goals;
    away_goals = swap;
  } else if (native_home != fixture->home || native_away != fixture->away) {
    return 0;
  }
  if (!league_tournament_record(&competition->league,
      competition->pending_fixture, 0u, 0u, home_goals, away_goals)) return 0;
  competition->result_received = 1u;
  return 1;
}

int mini_soccer_competition_return_from_match(
    MiniSoccerCompetition *competition) {
  if (!mini_soccer_competition_match_active(competition)) return 0;
  const int recorded = competition->result_received != 0u;
  competition->pending_fixture = UINT32_MAX;
  competition->match_active = 0u;
  competition->result_received = 0u;
  return recorded;
}
