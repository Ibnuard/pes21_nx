#include "mini_soccer_story.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static MiniStory story, loaded;
static MiniSoccerCompetition league;
static const uint32_t clubs[] = {14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25};

int main(void) {
  MiniStoryPlayer player;
  mini_story_player_defaults(&player);
  assert(!mini_story_player_valid(&player));
  strcpy(player.name, "Ari");
  player.role = MINI_STORY_FORWARD;
  assert(mini_story_begin(&story, &player, 14, clubs, sizeof(clubs)/sizeof(*clubs), 4321));
  assert(mini_story_valid(&story));
  assert(mini_story_save(&story));
  assert(mini_story_save_exists());
  assert(!mini_competition_save_exists());
  assert(mini_story_load(&loaded) && loaded.xp == 0u);
  MiniStoryFixture fixture, league_first;
  assert(mini_story_fixture(&story, MINI_STORY_LEAGUE, &league_first));
  assert(league_first.earliest == 65u && league_first.deadline == 75u && league_first.length == 7u);
  assert(!mini_story_should_request_entry(&league_first, 64u, 1, 30u));
  assert(!mini_story_should_request_entry(&league_first, 65u, 0, 75u));
  assert(mini_story_should_request_entry(&league_first, 65u, 1, 90u));
  assert(mini_story_should_request_entry(&league_first, 65u, 0, 35u));
  assert(mini_story_should_request_entry(&league_first, 72u, 0, 90u));

  unsigned season_rewards = 0u;
  for (unsigned day = 0u; day < MINI_SOCCER_COMPETITION_MATCHES; ++day) {
    assert(mini_story_fixture(&story, MINI_STORY_TRAINING, &fixture));
    assert(fixture.length == 3u && fixture.starter && fixture.away != 14u);
    assert(mini_story_fixture(&loaded, MINI_STORY_TRAINING, &league_first));
    assert(fixture.away == league_first.away);
    const uint16_t training[4] = {0, 2, 3, 1};
    const unsigned before = story.attributes[MINI_STORY_FORWARD];
    assert(mini_story_finish(&story, &fixture, 1u, 1u, 0u, training));
    assert(story.attributes[MINI_STORY_FORWARD] == before + 1u);
    assert(!mini_story_finish(&story, &fixture, 1u, 1u, 0u, training));
    assert(mini_story_fixture(&story, MINI_STORY_LEAGUE, &fixture));
    assert(fixture.day == day && fixture.starter == (story.xp >= MINI_STORY_STARTER_XP));
    assert(fixture.starter || fixture.earliest <= 65u);
    const uint16_t official[4] = {1, 2, 3, 1};
    if (!fixture.starter) assert(!mini_story_finish(&story, &fixture, 1u, 0u, 0u, official));
    assert(mini_story_finish(&story, &fixture, 1u, 0u, fixture.starter ? 0u : 76u, official));
    assert(!mini_story_finish(&story, &fixture, 1u, 0u, 76u, official));
    season_rewards += story.league_results[day].season_quest_won;
    assert(mini_story_save(&story));
    assert(mini_story_load(&loaded) && loaded.xp == story.xp);
  }
  assert(season_rewards == 1u);
  assert(story.xp == 615u && mini_story_season_progress(&story) == 9u);
  assert(mini_soccer_competition_complete(&story.season));
  assert(!mini_story_fixture(&story, MINI_STORY_TRAINING, &fixture));
  assert(mini_competition_valid(&story.season));

  assert(mini_soccer_competition_begin(&league, 15, clubs, sizeof(clubs)/sizeof(*clubs), 1234));
  assert(mini_soccer_competition_handoff_result(&league, 1));
  assert(mini_competition_save(&league) && mini_competition_load(&league));
  assert(!league.match_active && !league.result_received && league.league.active_matchday == 0u);
  assert(mini_story_load(&loaded) && loaded.season.selected_team == 14u);

  FILE *bad = fopen("SaveData/footballnx_mini_story_b.bin", "wb");
  assert(bad && fclose(bad) == 0);
  assert(mini_story_load(&loaded) && mini_story_valid(&loaded));
  return 0;
}
