#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mini_soccer_competition.h"

static MiniSoccerCompetition competition, snapshot, other;
static uint32_t pool[MINI_SOCCER_COMPETITION_MAX_POOL];
static const uint32_t human = 108u;

static void begin(uint32_t seed) {
  mini_soccer_competition_reset(&competition);
  for (uint32_t i = 0u; i < MINI_SOCCER_COMPETITION_MAX_POOL; i++)
    pool[i] = 200u + i;
  assert(mini_soccer_competition_begin(&competition, human, pool, 60u, seed));
}

static void check_schedule(void) {
  for (uint32_t seed = 0u; seed < 64u; seed++) {
    begin(seed);
    const LeagueTournament *league = mini_soccer_competition_league(&competition);
    assert(league && league->team_count == 10u && league->matchday_count == 9u);
    assert(league->fixture_count == 45u && !league->home_away);
    assert(league->reserved[0] == LEAGUE_SYSTEM_STANDINGS);
    uint32_t pairs[10][10] = {{0}};
    uint32_t home_count = 0u, away_count = 0u;
    for (uint32_t day = 0u; day < 9u; day++) {
      uint32_t seen[10] = {0};
      assert(league->matchday_fixture_count[day] == 5u);
      for (uint32_t i = 0u; i < 5u; i++) {
        const LeagueFixture *fixture =
            league_tournament_matchday_fixture(league, day, i);
        uint32_t home_slot = 10u, away_slot = 10u;
        for (uint32_t j = 0u; j < 10u; j++) {
          if (league->standings[j].team == fixture->home) home_slot = j;
          if (league->standings[j].team == fixture->away) away_slot = j;
        }
        assert(home_slot < 10u && away_slot < 10u && home_slot != away_slot);
        assert(!seen[home_slot] && !seen[away_slot]);
        seen[home_slot] = seen[away_slot] = 1u;
        pairs[home_slot][away_slot]++;
        home_count += fixture->home == human;
        away_count += fixture->away == human;
      }
      for (uint32_t i = 0u; i < 10u; i++) assert(seen[i] == 1u);
    }
    assert(home_count == 5u && away_count == 4u);
    for (uint32_t i = 0u; i < 10u; i++) {
      assert(league->standings[i].team == human ||
          (league->standings[i].team >= 200u && league->standings[i].team < 260u));
      for (uint32_t j = i + 1u; j < 10u; j++)
        assert(pairs[i][j] + pairs[j][i] == 1u);
    }
  }
}

static void check_seeded_draw(void) {
  begin(0u);
  snapshot = competition;
  begin(1u);
  assert(!memcmp(&snapshot, &competition, sizeof(competition)));
  begin(0x12345678u);
  snapshot = competition;
  begin(0x12345678u);
  assert(!memcmp(&snapshot, &competition, sizeof(competition)));
  begin(0x87654321u);
  assert(memcmp(snapshot.league.standings, competition.league.standings,
      sizeof(competition.league.standings)));

  mini_soccer_competition_reset(&competition);
  const uint32_t messy[] = {human, 0u, 1u, 2u, 2u, human, 3u, 4u, 5u,
      6u, 7u, 8u, 9u, 9u, 0u, human};
  assert(mini_soccer_competition_begin(&competition, human, messy,
      sizeof(messy) / sizeof(messy[0]), 4u));
  for (uint32_t i = 1u; i < 10u; i++) {
    const uint32_t team = competition.league.standings[i].team;
    assert(team > 0u && team < 10u);
    for (uint32_t j = 0u; j < i; j++)
      assert(team != competition.league.standings[j].team);
  }
}

static void check_bounds(void) {
  begin(99u);
  snapshot = competition;
  assert(!mini_soccer_competition_begin(NULL, human, pool, 60u, 4u));
  assert(!mini_soccer_competition_begin(&competition, 0u, pool, 60u, 4u));
  assert(!mini_soccer_competition_begin(&competition, human, NULL, 60u, 4u));
  assert(!mini_soccer_competition_begin(&competition, human, pool, 8u, 4u));
  assert(!mini_soccer_competition_begin(&competition, human, pool, 1025u, 4u));
  assert(!memcmp(&snapshot, &competition, sizeof(competition)));
  const uint32_t insufficient[] = {0u, human, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 8u};
  assert(!mini_soccer_competition_begin(&competition, human, insufficient,
      sizeof(insufficient) / sizeof(insufficient[0]), 4u));
  assert(!memcmp(&snapshot, &competition, sizeof(competition)));
  assert(mini_soccer_competition_begin(&competition, human, pool, 1024u, 4u));

  mini_soccer_competition_reset(&competition);
  assert(!mini_soccer_competition_league(&competition));
  assert(!mini_soccer_competition_next_fixture(&competition, NULL));
  assert(!mini_soccer_competition_complete(NULL));
  assert(!mini_soccer_competition_champion(NULL));
  assert(!mini_soccer_competition_match_active(NULL));
  assert(!mini_soccer_competition_match_fixture(NULL, NULL));
  assert(!mini_soccer_competition_return_from_match(NULL));
  assert(!mini_soccer_competition_record_result(NULL, human, 200u, 0u, 0u));
  mini_soccer_competition_reset(NULL);
}

static void check_aborts(void) {
  begin(123u);
  MiniSoccerCompetitionFixture fixture;
  snapshot = competition;
  assert(mini_soccer_competition_next_fixture(&competition, &fixture));
  assert(mini_soccer_competition_next_fixture(&competition, NULL));
  assert(!mini_soccer_competition_handoff_result(&competition, 0));
  assert(!mini_soccer_competition_record_result(&competition,
      fixture.home, fixture.away, 3u, 1u));
  assert(!mini_soccer_competition_return_from_match(&competition));
  assert(!memcmp(&snapshot, &competition, sizeof(competition)));

  assert(mini_soccer_competition_handoff_result(&competition, 1));
  assert(mini_soccer_competition_match_active(&competition));
  MiniSoccerCompetitionFixture admitted;
  assert(mini_soccer_competition_match_fixture(&competition, &admitted));
  assert(!memcmp(&admitted, &fixture, sizeof(fixture)));
  other = competition;
  assert(!mini_soccer_competition_handoff_result(&competition, 1));
  assert(!mini_soccer_competition_handoff_result(&competition, 0));
  assert(!mini_soccer_competition_begin(&competition, human, pool, 60u, 1u));
  assert(!mini_soccer_competition_record_result(&competition,
      fixture.home, fixture.away, 100u, 0u));
  assert(!mini_soccer_competition_record_result(&competition,
      99999u, fixture.away, 3u, 0u));
  assert(!memcmp(&other, &competition, sizeof(competition)));
  assert(!mini_soccer_competition_return_from_match(&competition));
  assert(!memcmp(&snapshot, &competition, sizeof(competition)));
  assert(mini_soccer_competition_handoff_result(&competition, 1));
  assert(mini_soccer_competition_record_result(&competition,
      fixture.home, fixture.away, 0u, 0u));
  assert(mini_soccer_competition_match_fixture(&competition, &admitted));
  assert(!memcmp(&admitted, &fixture, sizeof(fixture)));
  other = competition;
  assert(!mini_soccer_competition_record_result(&competition,
      fixture.home, fixture.away, 0u, 0u));
  assert(!mini_soccer_competition_handoff_result(&competition, 1));
  assert(!memcmp(&other, &competition, sizeof(competition)));
  assert(mini_soccer_competition_return_from_match(&competition));
  assert(!mini_soccer_competition_match_active(&competition));
  assert(!mini_soccer_competition_match_fixture(&competition, NULL));
}

static void check_progression(void) {
  begin(0xabcdefu);
  uint32_t opponents[9] = {0};
  for (uint32_t day = 0u; day < 9u; day++) {
    MiniSoccerCompetitionFixture fixture;
    assert(mini_soccer_competition_next_fixture(&competition, &fixture));
    assert(fixture.matchday == day);
    const uint32_t opponent = fixture.home == human ? fixture.away : fixture.home;
    for (uint32_t i = 0u; i < day; i++) assert(opponents[i] != opponent);
    opponents[day] = opponent;
    assert(mini_soccer_competition_handoff_result(&competition, 1));
    /* Native adapter always puts P1 at HOME, including scheduled away games. */
    assert(mini_soccer_competition_record_result(&competition,
        human, opponent, 10u, 0u));
    const LeagueFixture *recorded = &competition.league.fixtures[fixture.index];
    assert(recorded->complete && !recorded->simulated);
    assert(recorded->home_goals == (fixture.home == human ? 10u : 0u));
    assert(recorded->away_goals == (fixture.away == human ? 10u : 0u));
    uint32_t complete = 0u, simulated = 0u;
    for (uint32_t i = 0u; i < competition.league.fixture_count; i++) {
      complete += competition.league.fixtures[i].complete;
      simulated += competition.league.fixtures[i].simulated;
    }
    assert(complete == (day + 1u) * 5u && simulated == (day + 1u) * 4u);
    assert(competition.league.standings[0].points == (day + 1u) * 3u);
    assert(mini_soccer_competition_return_from_match(&competition));
  }
  assert(mini_soccer_competition_complete(&competition));
  assert(mini_soccer_competition_champion(&competition) == human);
  assert(!mini_soccer_competition_next_fixture(&competition, NULL));
  assert(!mini_soccer_competition_handoff_result(&competition, 1));
  uint8_t ranked[LEAGUE_MAX_TEAMS] = {0};
  league_tournament_ranked_slots(&competition.league, ranked);
  assert(competition.league.standings[ranked[0]].team == human);
  for (uint32_t i = 0u; i < 10u; i++)
    assert(competition.league.standings[i].played == 9u);
  assert(competition.league.knockout.round_count == 0u);
}

static void check_scoring_and_isolation(void) {
  begin(9u);
  other = competition;
  for (uint32_t day = 0u; day < 9u; day++) {
    MiniSoccerCompetitionFixture fixture;
    assert(mini_soccer_competition_next_fixture(&competition, &fixture));
    const uint32_t opponent = fixture.home == human ? fixture.away : fixture.home;
    assert(mini_soccer_competition_handoff_result(&competition, 1));
    /* Three wins, three draws and three losses, in native P1 HOME order. */
    assert(mini_soccer_competition_record_result(&competition,
        human, opponent, day % 3u == 0u ? 2u : 0u,
        day % 3u == 2u ? 2u : 0u));
    assert(mini_soccer_competition_return_from_match(&competition));
  }
  const LeagueStanding *standing = &competition.league.standings[0];
  assert(standing->played == 9u && standing->wins == 3u &&
      standing->draws == 3u && standing->losses == 3u && standing->points == 12u);
  assert(standing->goals_for == 6u && standing->goals_against == 6u);
  assert(other.league.active_matchday == 0u && other.league.standings[0].played == 0u);
  assert(other.valid && !other.match_active && !other.result_received);
  mini_soccer_competition_reset(&competition);
  assert(!mini_soccer_competition_league(&competition));
  assert(other.valid && other.league.team_count == 10u);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  if (!strcmp(argv[1], "schedule")) check_schedule();
  else if (!strcmp(argv[1], "seed")) check_seeded_draw();
  else if (!strcmp(argv[1], "bounds")) check_bounds();
  else if (!strcmp(argv[1], "abort")) check_aborts();
  else if (!strcmp(argv[1], "progression")) check_progression();
  else if (!strcmp(argv[1], "scoring")) check_scoring_and_isolation();
  else assert(!"Unknown scenario");
  puts("Mini Soccer competition scenario passed");
  return 0;
}
