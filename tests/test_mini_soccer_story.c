#include "mini_soccer_story.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static MiniStory story, loaded, quest_story;
static MiniSoccerCompetition league;
static const uint32_t clubs[] = {14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25};

static void test_weekly_career(const MiniStory *legacy) {
  MiniStoryClubSeed pool[sizeof(clubs) / sizeof(*clubs)];
  for (unsigned i = 0; i < sizeof(pool) / sizeof(*pool); ++i)
    pool[i] = (MiniStoryClubSeed){.team = clubs[i], .rating = 58u + 3u * i};
  MiniStory career = *legacy;
  assert(mini_story_week_begin(&career, pool, sizeof(pool) / sizeof(*pool)));
  assert(career.career.week == 1u && !career.career.cash && career.xp == legacy->xp);
  assert(mini_story_valid(&career));
  assert(!mini_story_week_begin(&career, pool, sizeof(pool) / sizeof(*pool)));
  assert(!mini_story_upgrade(&career, MINI_STORY_SPEED));
  const uint16_t actions[MINI_STORY_ACTION_COUNT] = {0};
  MiniStoryFixture match, training;
  assert(mini_story_fixture(&career, MINI_STORY_TRAINING, &training));
  assert(mini_story_week_finish(&career, &training, 1, 0, 0, 0, actions));
  assert(!career.career.cash && !mini_story_fixture(&career, MINI_STORY_TRAINING, &training));
  assert(mini_story_fixture(&career, MINI_STORY_LEAGUE, &match));
  assert(match.locked_difficulty == 2u && match.week == 1u);
  assert(!mini_story_week_finish(&career, &match, 1, 1, 0, 50, actions));
  assert(!career.career.cash);
  assert(mini_story_week_finish(&career, &match, 1, 1, match.home, 50, actions));
  const unsigned first_prize = career.career.prize;
  assert(first_prize && !mini_story_week_finish(&career, &match, 1, 0, 0, 50, actions));
  const unsigned sprint_cost = mini_story_upgrade_cost(&career, MINI_STORY_SPEED);
  const unsigned previous_speed = match.ratings[MINI_STORY_SPEED];
  assert(mini_story_upgrade(&career, MINI_STORY_SPEED));
  assert(career.career.cash == first_prize - sprint_cost);
  for (unsigned round = 1; round <= 2; ++round) {
    assert(mini_story_fixture(&career, MINI_STORY_LEAGUE, &match));
    assert(match.day == round && match.ratings[MINI_STORY_SPEED] == previous_speed + 1u);
    assert(mini_story_week_finish(&career, &match, 2, 0, 0, 50, actions));
  }
  assert(career.career.wins == 3u && career.career.titles == 1u);
  assert(career.career.prize > first_prize * 3u && career.career.cup.champion == match.home);
  assert(mini_story_save_slot(0, &career));
  MiniStory restored;
  assert(mini_story_load_slot(0, &restored));
  assert(restored.career.cash == career.career.cash && restored.career.titles == 1u);
  for (unsigned i = 0; i < 3u; ++i) career.attributes[i] = 96u;
  memset(career.career.extra_ratings, 96, sizeof(career.career.extra_ratings));
  assert(mini_story_week_begin(&career, pool, sizeof(pool) / sizeof(*pool)));
  assert(career.career.week == 2u && career.career.seed_ovr == 96u);
  assert(mini_story_fixture(&career, MINI_STORY_LEAGUE, &match));
  assert(match.locked_difficulty == MINI_STORY_LEGEND);
  const uint32_t cash = career.career.cash;
  assert(mini_story_week_finish(&career, &match, 0, 1, 0, 0, actions));
  assert(career.career.cup.champion && career.career.cup.champion != match.home);
  assert(career.career.cash == cash && !career.career.prize && mini_story_valid(&career));
}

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
  assert(league_first.earliest == 40u && league_first.deadline == 55u && league_first.length == 5u);
  assert(league_first.locked_difficulty == MINI_STORY_SUPERSTAR);
  assert(mini_story_level(24u) == 1u && mini_story_level(25u) == 2u);
  assert(mini_story_level(349u) == 14u && mini_story_level(350u) == 15u);
  assert(mini_story_level(599u) == 24u && mini_story_level(600u) == 25u);
  assert(mini_story_level(65535u) == 25u);
  assert(!mini_story_should_request_entry(&league_first, 39u, 1, 30u));
  assert(!mini_story_should_request_entry(&league_first, 44u, 0, 75u));
  assert(mini_story_should_request_entry(&league_first, 40u, 1, 90u));
  assert(mini_story_should_request_entry(&league_first, 40u, 0, 35u));
  assert(mini_story_should_request_entry(&league_first, 45u, 0, 90u));

  assert(mini_story_begin(&quest_story, &player, 14, clubs, sizeof(clubs)/sizeof(*clubs), 4321));
  assert(mini_story_fixture(&quest_story, MINI_STORY_TRAINING, &fixture));
  const uint16_t first_level[] = {2u, 5u, 0u, 1u};
  assert(mini_story_finish(&quest_story, &fixture, 1u, 0u, 0u, first_level));
  assert(quest_story.xp == 27u && mini_story_level(quest_story.xp) == 2u);
  assert(mini_story_result_quest_xp(&quest_story.training_results[0], 1) == 19u);
  MiniStoryLevelQuest quests[MINI_STORY_QUESTS_PER_LEVEL];
  mini_story_level_quests(&quest_story, 1u, quests);
  assert(quests[0].action == MINI_STORY_GOALS && quests[0].progress == 1u && quests[0].target == 3u);
  assert(quests[1].progress == quests[1].target && quests[2].progress == quests[2].target);
  mini_story_level_quests(&quest_story, 2u, quests);
  assert(quests[0].action == MINI_STORY_GOALS && !quests[0].progress && quests[0].target == 5u);
  assert(mini_story_valid(&quest_story));
  /* A v150 result carries the original XP but starts the new quests fresh. */
  quest_story.training_results[0].quest_won = 0u;
  quest_story.training_results[0].xp = quest_story.xp = 10u;
  assert(mini_story_valid(&quest_story));
  mini_story_level_quests(&quest_story, 1u, quests);
  assert(!quests[0].progress && !quests[1].progress && !quests[2].progress);

  for (unsigned day = 0u; day < MINI_SOCCER_COMPETITION_MATCHES; ++day) {
    assert(mini_story_fixture(&story, MINI_STORY_TRAINING, &fixture));
    assert(fixture.length == 3u && fixture.starter && fixture.away != 14u);
    assert(!fixture.locked_difficulty);
    assert(mini_story_fixture(&loaded, MINI_STORY_TRAINING, &league_first));
    assert(fixture.away == league_first.away);
    const uint16_t training[4] = {0, 2, 3, 1};
    const unsigned before = story.attributes[MINI_STORY_FORWARD];
    assert(mini_story_finish(&story, &fixture, 1u, 1u, 0u, training));
    assert(story.attributes[MINI_STORY_FORWARD] == before + 1u);
    assert(!mini_story_finish(&story, &fixture, 1u, 1u, 0u, training));
    assert(mini_story_fixture(&story, MINI_STORY_LEAGUE, &fixture));
    assert(fixture.day == day && fixture.starter == (story.xp >= MINI_STORY_STARTER_XP));
    assert(fixture.locked_difficulty == (story.xp < 350u ? MINI_STORY_SUPERSTAR : MINI_STORY_LEGEND));
    assert(fixture.starter || fixture.earliest <= 40u);
    const uint16_t official[4] = {1, 2, 3, 1};
    if (!fixture.starter) assert(!mini_story_finish(&story, &fixture, 1u, 0u, 0u, official));
    assert(mini_story_finish(&story, &fixture, 1u, 0u, fixture.starter ? 0u : 76u, official));
    assert(!mini_story_finish(&story, &fixture, 1u, 0u, 76u, official));
    assert(mini_story_save(&story));
    assert(mini_story_load(&loaded) && loaded.xp == story.xp);
  }
  assert(story.xp >= 216u && mini_story_season_progress(&story) == 9u);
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
  /* Preserve a prior raw slot and its sequence on the first career save. */
  const uint32_t size = offsetof(MiniStory, career);
  uint32_t hash = 2166136261u;
  for (unsigned i = 0; i < size; ++i) hash = (hash ^ ((const uint8_t *)&quest_story)[i]) * 16777619u;
  const uint32_t old_header[] = {0x53534d46u, 1u, size, 50u, hash};
  FILE *legacy = fopen("SaveData/footballnx_mini_story_b.bin", "wb");
  assert(legacy && fwrite(old_header, sizeof(old_header), 1, legacy) == 1);
  assert(fwrite(&quest_story, size, 1, legacy) == 1 && fclose(legacy) == 0);
  assert(mini_story_load(&loaded) && !loaded.career.week && loaded.xp == quest_story.xp);
  test_weekly_career(&loaded);
  return 0;
}
