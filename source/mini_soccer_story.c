#include "mini_soccer_story.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t initial_attributes[MINI_STORY_ROLE_COUNT][3] = {
  {68u, 61u, 52u}, {56u, 68u, 58u}, {50u, 60u, 68u}
};
static const uint8_t initial_extra[MINI_STORY_ROLE_COUNT][MINI_STORY_RATING_COUNT - 3u] = {
  {63u, 62u, 67u, 65u, 61u}, {65u, 65u, 60u, 66u, 67u}, {68u, 68u, 59u, 63u, 67u}
};
static const MiniStoryAction match_actions[] = {
  MINI_STORY_TACKLES, MINI_STORY_PASSES, MINI_STORY_SHOTS
};
static const MiniStoryAction season_actions[] = {
  MINI_STORY_TACKLES, MINI_STORY_PASSES, MINI_STORY_GOALS
};
static const uint8_t match_targets[] = {3u, 5u, 2u};
static const uint8_t season_targets[] = {12u, 25u, 5u};

enum { STORY_QUEST_RESULT = 0x80u, STORY_MATCH_XP = 16u, STORY_TRAINING_XP = 8u };

static void story_quest_setup(unsigned level, MiniStoryLevelQuest quests[MINI_STORY_QUESTS_PER_LEVEL]) {
  /* Each row sets goals, passes, tackles and shots. Zero omits that action. */
  static const uint8_t targets[MINI_STORY_MAX_LEVEL][4] = {
    {3,5,2,0}, {5,8,0,3}, {2,0,3,4}, {0,12,3,5}, {4,10,4,0},
    {3,14,0,6}, {5,0,4,5}, {0,16,5,7}, {4,15,5,0}, {6,17,0,7},
    {5,0,6,8}, {0,19,6,9}, {7,18,6,0}, {6,21,0,9}, {7,0,7,10},
    {0,23,8,9}, {8,22,8,0}, {7,25,0,11}, {9,0,9,12}, {0,26,9,13},
    {9,25,10,0}, {10,28,0,13}, {9,0,11,14}, {0,30,12,15}, {11,32,12,0},
  };
  static const uint8_t actions[] = {MINI_STORY_GOALS, MINI_STORY_PASSES, MINI_STORY_TACKLES, MINI_STORY_SHOTS};
  static const uint8_t rewards[] = {14u, 9u, 10u, 11u};
  unsigned quest = 0u;
  for (unsigned i = 0u; i < 4u; ++i) {
    const uint8_t target = targets[level - 1u][i];
    if (target) quests[quest++] = (MiniStoryLevelQuest){.action=actions[i], .target=target,
        .reward=rewards[i] + (level - 1u) / 5u};
  }
}

static unsigned story_quest_apply(MiniStoryLevelQuest quests[MINI_STORY_QUESTS_PER_LEVEL],
    const uint16_t actions[MINI_STORY_ACTION_COUNT], uint8_t *completed) {
  unsigned reward = 0u;
  *completed = STORY_QUEST_RESULT;
  for (unsigned i = 0u; i < MINI_STORY_QUESTS_PER_LEVEL; ++i) {
    MiniStoryLevelQuest *quest = &quests[i];
    if (quest->progress == quest->target) continue;
    const uint32_t progress = (uint32_t)quest->progress + actions[quest->action];
    if (progress >= quest->target) {
      quest->progress = quest->target;
      *completed |= 1u << i;
      reward += quest->reward;
    } else quest->progress = progress;
  }
  return reward;
}

unsigned mini_story_result_quest_xp(const MiniStoryResult *result, int training) {
  const unsigned base = training ? STORY_TRAINING_XP : STORY_MATCH_XP;
  return (result->quest_won & STORY_QUEST_RESULT) && result->xp > base ? result->xp - base : 0u;
}

/* Training belongs to the active matchday and precedes its official result.
 * Replaying that order preserves old saves and freezes each level's counters. */
static int story_quest_replay(const MiniStory *story,
    MiniStoryLevelQuest levels[MINI_STORY_MAX_LEVEL][MINI_STORY_QUESTS_PER_LEVEL]) {
  for (unsigned level = 1u; level <= MINI_STORY_MAX_LEVEL; ++level)
    story_quest_setup(level, levels[level - 1u]);
  unsigned xp = 0u;
  for (unsigned day = 0u; day < MINI_SOCCER_COMPETITION_MATCHES; ++day) {
    const MiniStoryResult *records[] = {&story->training_results[day], &story->league_results[day]};
    for (unsigned kind = 0u; kind < 2u; ++kind) {
      const MiniStoryResult *result = records[kind];
      if (!result->finished) continue;
      if (result->quest_won & STORY_QUEST_RESULT) {
        uint8_t completed;
        const unsigned reward = story_quest_apply(levels[mini_story_level(xp) - 1u], result->actions, &completed);
        const unsigned base = kind ? STORY_MATCH_XP : STORY_TRAINING_XP;
        if (result->quest_won != completed || result->xp != base + reward || result->season_quest_won)
          return 0;
      } else if (!kind ? result->xp != 10u :
          result->quest_won > 1u || result->season_quest_won > 1u ||
          result->xp != 40u + result->quest_won * 15u + result->season_quest_won * 30u) return 0;
      xp += result->xp;
    }
  }
  return xp + story->career.xp == story->xp;
}

void mini_story_player_defaults(MiniStoryPlayer *player) {
  *player = (MiniStoryPlayer){.role = MINI_STORY_MIDFIELDER,
      .height = 175u, .weight = 70u, .shirt = 27u};
}

int mini_story_player_valid(const MiniStoryPlayer *player) {
  if (!player || player->role >= MINI_STORY_ROLE_COUNT ||
      player->height < 150u || player->height > 205u ||
      player->weight < 45u || player->weight > 110u ||
      player->shirt < 1u || player->shirt > 99u) return 0;
  const char *end = memchr(player->name, '\0', sizeof(player->name));
  if (!end || end == player->name || player->name[0] == ' ' || end[-1] == ' ') return 0;
  for (const unsigned char *p = (const unsigned char *)player->name;
       p < (const unsigned char *)end; ++p)
    if (*p < 32u || *p == 127u) return 0;
  return 1;
}

int mini_story_begin(MiniStory *story, const MiniStoryPlayer *player,
    uint32_t club, const uint32_t *pool, uint32_t count, uint32_t seed) {
  if (!story || !mini_story_player_valid(player)) return 0;
  MiniStory *draft = calloc(1u, sizeof(*draft));
  if (!draft) return 0;
  const int started = mini_soccer_competition_begin(&draft->season, club, pool, count, seed);
  if (started) {
    draft->player = *player;
    memcpy(draft->attributes, initial_attributes[player->role], sizeof(draft->attributes));
    uint32_t random = draft->season.league.seed;
    for (unsigned day = 0; day < MINI_SOCCER_COMPETITION_MATCHES; ++day) {
      random = random * 1664525u + 1013904223u;
      const uint32_t first = random % count;
      for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t opponent = pool[(first + i) % count];
        if (opponent && opponent != club) {
          draft->training_opponents[day] = opponent;
          break;
        }
      }
    }
    *story = *draft;
  }
  free(draft);
  return started;
}

int mini_competition_valid(const MiniSoccerCompetition *competition) {
  if (!competition || competition->valid != 1u || !competition->selected_team) return 0;
  const LeagueTournament *league = &competition->league;
  const unsigned matches = MINI_SOCCER_COMPETITION_MATCHES;
  const unsigned games_per_day = MINI_SOCCER_COMPETITION_TEAMS / 2u;
  if (league->team_count != MINI_SOCCER_COMPETITION_TEAMS || league->human_count != 1u ||
      league->human_teams[0] != competition->selected_team || league->home_away ||
      league->matchday_count != matches || league->fixture_count != matches * games_per_day ||
      league->active_matchday > matches || league->scorer_count > LEAGUE_MAX_SCORERS ||
      (league->phase != LEAGUE_PHASE_TABLE && league->phase != LEAGUE_PHASE_COMPLETE) ||
      league->reserved[0] != LEAGUE_SYSTEM_STANDINGS) return 0;
  unsigned chosen = 0u;
  for (unsigned i = 0; i < league->team_count; ++i) {
    const uint32_t club = league->standings[i].team;
    if (!club) return 0;
    for (unsigned j = 0; j < i; ++j)
      if (club == league->standings[j].team) return 0;
    chosen += club == competition->selected_team;
  }
  if (chosen != 1u) return 0;
  for (unsigned day = 0; day < matches; ++day) {
    if (league->matchday_first[day] != day * games_per_day ||
        league->matchday_fixture_count[day] != games_per_day) return 0;
    unsigned seen = 0u;
    for (unsigned offset = 0; offset < games_per_day; ++offset) {
      const LeagueFixture *fixture = &league->fixtures[day * games_per_day + offset];
      if (fixture->home == fixture->away || fixture->complete != (day < league->active_matchday) ||
          fixture->home_goals > 99u || fixture->away_goals > 99u) return 0;
      for (unsigned i = 0; i < league->team_count; ++i) {
        if (fixture->home != league->standings[i].team && fixture->away != league->standings[i].team) continue;
        if (seen & (1u << i)) return 0;
        seen |= 1u << i;
      }
    }
    if (seen != (1u << MINI_SOCCER_COMPETITION_TEAMS) - 1u) return 0;
  }
  return 1;
}

static int story_career_valid(const MiniStory *story) {
  const MiniStoryCareer *career = &story->career;
  if (!career->week) return !career->xp && !career->cash;
  const CupTournament *cup = &career->cup;
  const uint32_t club = story->season.selected_team;
  if (career->seed_ovr < 50u || career->seed_ovr > 99u || career->cash > 99999999u ||
      career->titles > career->week || career->wins < (uint64_t)career->titles * 3u ||
      (career->training_mask & ~7u) || !cup->seed || cup->team_count != MINI_STORY_WEEK_TEAMS ||
      cup->bracket_size != MINI_STORY_WEEK_TEAMS || cup->round_count != 3u || cup->active_round >= 3u ||
      cup->human_count != 1u || cup->human_teams[0] != club || cup->home_away ||
      cup->third_place_enabled || cup->history_count > 7u) return 0;
  uint32_t entrants[MINI_STORY_WEEK_TEAMS];
  unsigned added = 0u;
  for (unsigned i = 0; i < 4u; ++i) {
    const CupFixture *f = &cup->fixtures[0][i];
    entrants[added++] = f->home;
    entrants[added++] = f->away;
  }
  if (entrants[0] != club) return 0;
  for (unsigned i = 0; i < added; ++i) {
    if (!entrants[i]) return 0;
    for (unsigned j = 0; j < i; ++j) if (entrants[i] == entrants[j]) return 0;
  }
  unsigned completed = 0u;
  for (unsigned round = 0; round < 3u; ++round) {
    for (unsigned i = 0; i < (4u >> round); ++i) {
      const CupFixture *f = &cup->fixtures[round][i];
      if (round && round <= cup->active_round &&
          (f->home != cup->fixtures[round - 1u][i * 2u].winner ||
           f->away != cup->fixtures[round - 1u][i * 2u + 1u].winner)) return 0;
      if (f->complete > 1u || (round < cup->active_round && !f->complete) ||
          (round > cup->active_round && (f->home || f->away || f->complete)) ||
          (f->complete && (f->home_goals > 99u || f->away_goals > 99u ||
           !f->winner || (f->winner != f->home && f->winner != f->away)))) return 0;
      completed += f->complete;
    }
  }
  if (completed != cup->history_count || cup->champion != cup->fixtures[2][0].winner) return 0;
  for (unsigned i = 0; i < sizeof(career->extra_ratings); ++i)
    if (career->extra_ratings[i] < initial_extra[story->player.role][i] || career->extra_ratings[i] > 99u)
      return 0;
  for (unsigned i = 0; i < MINI_STORY_MAX_LEVEL; ++i) {
    MiniStoryLevelQuest quests[MINI_STORY_QUESTS_PER_LEVEL];
    story_quest_setup(i + 1u, quests);
    for (unsigned j = 0; j < MINI_STORY_QUESTS_PER_LEVEL; ++j)
      if (career->progress[i][j] > quests[j].target) return 0;
  }
  return 1;
}

int mini_story_valid(const MiniStory *story) {
  if (!story || !mini_story_player_valid(&story->player) ||
      !mini_competition_valid(&story->season) || story->promotion_seen > 1u ||
      (story->promotion_seen && story->xp < MINI_STORY_STARTER_XP)) return 0;
  for (unsigned i = 0; i < 3u; ++i)
    if (story->attributes[i] < initial_attributes[story->player.role][i] ||
        story->attributes[i] > 99u) return 0;
  for (unsigned day = 0; day < MINI_SOCCER_COMPETITION_MATCHES; ++day) {
    const MiniStoryResult *official = &story->league_results[day];
    const MiniStoryResult *training = &story->training_results[day];
    if (!story->training_opponents[day] || story->training_opponents[day] == story->season.selected_team ||
        official->finished != (day < story->season.league.active_matchday) ||
        training->finished > 1u || (training->finished && day > story->season.league.active_matchday) ||
        (training->finished && training->training_attribute > 3u)) return 0;
  }
  MiniStoryLevelQuest levels[MINI_STORY_MAX_LEVEL][MINI_STORY_QUESTS_PER_LEVEL];
  return story_career_valid(story) && story_quest_replay(story, levels);
}

static int story_week_fixture(const MiniStory *story, MiniStoryMatchKind kind, MiniStoryFixture *fixture) {
  const MiniStoryCareer *career = &story->career;
  uint32_t round, slot;
  if (!cup_tournament_next_human(&career->cup, &round, &slot)) return 0;
  const CupFixture *match = cup_tournament_fixture(&career->cup, round, slot);
  const uint32_t club = story->season.selected_team;
  const unsigned ovr = career->seed_ovr;
  *fixture = (MiniStoryFixture){.home = club, .away = match->home == club ? match->away : match->home,
      .day = round, .week = career->week, .kind = kind};
  mini_story_ratings(story, fixture->ratings);
  if (kind == MINI_STORY_TRAINING) {
    if (career->training_mask & (1u << round)) return 0;
    fixture->length = 3u;
    fixture->starter = 1u;
  } else if (kind == MINI_STORY_LEAGUE) {
    fixture->length = 5u;
    fixture->locked_difficulty = 2u + (ovr >= 67u) + (ovr >= 74u) + (ovr >= 81u) + (ovr >= 89u);
    if (round == 2u && fixture->locked_difficulty < MINI_STORY_LEGEND) ++fixture->locked_difficulty;
    fixture->starter = story->xp >= MINI_STORY_STARTER_XP;
    if (!fixture->starter) {
      fixture->earliest = 40u - (story->xp / 100u) * 4u;
      fixture->deadline = 55u - (story->xp / 100u) * 5u;
    }
  } else return 0;
  return fixture->away && fixture->away != club;
}

int mini_story_fixture(const MiniStory *story, MiniStoryMatchKind kind, MiniStoryFixture *fixture) {
  MiniSoccerCompetitionFixture next;
  if (!story || !fixture) return 0;
  if (story->career.week) return story_week_fixture(story, kind, fixture);
  if (!mini_soccer_competition_next_fixture(&story->season, &next)) return 0;
  const uint32_t club = story->season.selected_team;
  if (next.matchday >= MINI_SOCCER_COMPETITION_MATCHES) return 0;
  *fixture = (MiniStoryFixture){.kind = kind, .day = next.matchday, .home = club};
  mini_story_ratings(story, fixture->ratings);
  if (kind == MINI_STORY_TRAINING) {
    if (story->training_results[next.matchday].finished) return 0;
    fixture->away = story->training_opponents[next.matchday];
    fixture->length = 3u;
    fixture->starter = 1u;
  } else if (kind == MINI_STORY_LEAGUE) {
    fixture->away = next.home == club ? next.away : next.home;
    fixture->length = 5u;
    fixture->locked_difficulty = mini_story_level(story->xp) >= MINI_STORY_LEGEND_LEVEL ?
        MINI_STORY_LEGEND : MINI_STORY_SUPERSTAR;
    fixture->starter = story->xp >= MINI_STORY_STARTER_XP;
    if (!fixture->starter) {
      fixture->earliest = 40u - (story->xp / 100u) * 4u;
      fixture->deadline = 55u - (story->xp / 100u) * 5u;
    }
  } else return 0;
  return fixture->away && club != fixture->away;
}

int mini_story_should_request_entry(const MiniStoryFixture *fixture, uint32_t minute,
    int trailing, unsigned teammate_energy) {
  if (!fixture || fixture->kind != MINI_STORY_LEAGUE || fixture->starter ||
      minute < fixture->earliest) return 0;
  return trailing || teammate_energy <= 35u || minute + 10u >= fixture->deadline;
}

MiniStoryAction mini_story_match_quest(const MiniStory *story, unsigned *target) {
  const unsigned role = story->player.role;
  if (target) *target = match_targets[role];
  return match_actions[role];
}

MiniStoryAction mini_story_season_quest(const MiniStory *story, unsigned *target) {
  const unsigned role = story->player.role;
  if (target) *target = season_targets[role];
  return season_actions[role];
}

void mini_story_level_quests(const MiniStory *story, unsigned level,
    MiniStoryLevelQuest quests[MINI_STORY_QUESTS_PER_LEVEL]) {
  if (level < 1u || level > MINI_STORY_MAX_LEVEL) level = mini_story_level(story->xp);
  if (story->career.week) {
    story_quest_setup(level, quests);
    for (unsigned i = 0; i < MINI_STORY_QUESTS_PER_LEVEL; ++i)
      quests[i].progress = story->career.progress[level - 1u][i];
    return;
  }
  MiniStoryLevelQuest levels[MINI_STORY_MAX_LEVEL][MINI_STORY_QUESTS_PER_LEVEL];
  if (story_quest_replay(story, levels)) memcpy(quests, levels[level - 1u], sizeof(levels[0]));
  else story_quest_setup(level, quests);
}

unsigned mini_story_season_progress(const MiniStory *story) {
  const MiniStoryAction action = mini_story_season_quest(story, NULL);
  unsigned total = 0u;
  for (unsigned i = 0; i < MINI_SOCCER_COMPETITION_MATCHES; ++i)
    if (story->league_results[i].finished) total += story->league_results[i].actions[action];
  return total;
}

unsigned mini_story_overall(const MiniStory *story) {
  const unsigned role = story->player.role;
  if (story->career.week) {
    uint8_t ratings[MINI_STORY_RATING_COUNT];
    mini_story_ratings(story, ratings);
    unsigned weighted = 3u * ratings[role];
    for (unsigned i = 0; i < MINI_STORY_RATING_COUNT; ++i) weighted += ratings[i];
    return (weighted + 5u) / 11u;
  }
  const unsigned weighted = story->attributes[0] + story->attributes[1] + story->attributes[2]
      + 3u * story->attributes[role];
  return (weighted + 3u) / 6u;
}

void mini_story_ratings(const MiniStory *story, uint8_t ratings[MINI_STORY_RATING_COUNT]) {
  memcpy(ratings, story->attributes, sizeof(story->attributes));
  memcpy(ratings + 3u, story->career.week ? story->career.extra_ratings : initial_extra[story->player.role],
      sizeof(story->career.extra_ratings));
}

unsigned mini_story_upgrade_cost(const MiniStory *story, unsigned rating) {
  if (!story->career.week || rating >= MINI_STORY_RATING_COUNT) return 0u;
  uint8_t values[MINI_STORY_RATING_COUNT];
  mini_story_ratings(story, values);
  if (values[rating] >= 99u) return 0u;
  const unsigned band = values[rating] > 60u ? values[rating] - 60u : 0u;
  return 130u + 7u * band + band * band / 3u;
}

int mini_story_upgrade(MiniStory *story, unsigned rating) {
  const unsigned cost = mini_story_upgrade_cost(story, rating);
  if (!cost || cost > story->career.cash) return 0;
  uint8_t *value = rating < 3u ? &story->attributes[rating] : &story->career.extra_ratings[rating - 3u];
  ++*value;
  story->career.cash -= cost;
  return 1;
}

static uint32_t story_draw_mix(uint32_t x) {
  x ^= x >> 16; x *= 0x7feb352du;
  x ^= x >> 15; x *= 0x846ca68bu;
  return x ^ (x >> 16);
}

int mini_story_week_begin(MiniStory *story, const MiniStoryClubSeed *pool, unsigned count) {
  if (!story || !pool || count < MINI_STORY_WEEK_TEAMS - 1u || !mini_story_valid(story)) return 0;
  MiniStoryCareer *career = &story->career;
  if ((career->week && !career->cup.champion) || career->week == UINT32_MAX) return 0;
  const uint32_t club = story->season.selected_team;
  const uint32_t week = career->week + 1u;
  uint8_t ratings[MINI_STORY_RATING_COUNT];
  mini_story_ratings(story, ratings);
  unsigned weighted = 3u * ratings[story->player.role];
  for (unsigned i = 0; i < MINI_STORY_RATING_COUNT; ++i) weighted += ratings[i];
  const unsigned ovr = (weighted + 5u) / 11u;
  const uint32_t seed = story_draw_mix(story->season.league.seed ^ week * 0x9e3779b9u ^ ovr);
  static const int offsets[MINI_STORY_WEEK_TEAMS] = {0, 3, 6, 8, -3, 1, 7, 10};
  uint32_t teams[MINI_STORY_WEEK_TEAMS] = {club};
  for (unsigned i = 1; i < MINI_STORY_WEEK_TEAMS; ++i) {
    const int want = (int)ovr + offsets[i];
    unsigned best = UINT32_MAX;
    for (unsigned j = 0; j < count; ++j) {
      const uint32_t team = pool[j].team;
      if (!team || pool[j].rating < 40u || pool[j].rating > 99u) continue;
      unsigned k = 0u;
      while (k < i && team != teams[k]) ++k;
      if (k < i) continue;
      const unsigned priority = 12u * abs((int)pool[j].rating - want) +
          (story_draw_mix(seed ^ team ^ i * 0x85ebca6bu) & 63u);
      if (priority < best || (priority == best && team < teams[i])) {
        best = priority;
        teams[i] = team;
      }
    }
    if (!teams[i]) return 0;
  }
  if (!career->week) {
    MiniStoryLevelQuest levels[MINI_STORY_MAX_LEVEL][MINI_STORY_QUESTS_PER_LEVEL];
    if (!story_quest_replay(story, levels)) return 0;
    for (unsigned i = 0; i < MINI_STORY_MAX_LEVEL; ++i)
      for (unsigned j = 0; j < MINI_STORY_QUESTS_PER_LEVEL; ++j)
        career->progress[i][j] = levels[i][j].progress;
    memcpy(career->extra_ratings, ratings + 3u, sizeof(career->extra_ratings));
  }
  if (!cup_tournament_init(&career->cup, teams, MINI_STORY_WEEK_TEAMS, &club, 1u, seed)) return 0;
  career->week = week;
  career->seed_ovr = ovr;
  career->training_mask = 0u;
  career->prize = 0u;
  career->receipt = (MiniStoryResult){0};
  return 1;
}

int mini_story_week_finish(MiniStory *story, const MiniStoryFixture *fixture,
    unsigned home_goals, unsigned away_goals, uint32_t shootout_winner,
    unsigned entry_minute, const uint16_t actions[MINI_STORY_ACTION_COUNT]) {
  MiniStoryFixture expected;
  if (!fixture || !fixture->week || !actions || home_goals > 99u || away_goals > 99u ||
      actions[MINI_STORY_GOALS] > home_goals || entry_minute > 120u ||
      !mini_story_fixture(story, (MiniStoryMatchKind)fixture->kind, &expected) ||
      fixture->week != expected.week || fixture->day != expected.day ||
      fixture->home != expected.home || fixture->away != expected.away ||
      fixture->starter != expected.starter || (expected.starter && entry_minute) ||
      (!expected.starter && entry_minute && entry_minute < expected.earliest)) return 0;
  const int training = expected.kind == MINI_STORY_TRAINING;
  const int played = expected.starter || entry_minute;
  if (!played) for (unsigned i = 0; i < MINI_STORY_ACTION_COUNT; ++i) if (actions[i]) return 0;
  MiniStoryCareer *career = &story->career;
  unsigned earned = 0u;
  if (training) {
    career->training_mask |= 1u << expected.day;
  } else {
    uint32_t round, slot;
    if (!cup_tournament_next_human(&career->cup, &round, &slot)) return 0;
    const CupFixture *match = cup_tournament_fixture(&career->cup, round, slot);
    const int reversed = match->home != expected.home;
    if (!cup_tournament_record_decided(&career->cup, round, slot,
        reversed ? away_goals : home_goals, reversed ? home_goals : away_goals,
        shootout_winner)) return 0;
    if (match->winner == expected.home) {
      ++career->wins;
      earned = 230u + round * 100u + (career->seed_ovr - 50u) * 9u;
      if (career->cup.champion == expected.home) {
        ++career->titles;
        earned += 1350u + (career->seed_ovr - 50u) * 25u;
      }
    }
  }
  MiniStoryResult result = {.home_goals = home_goals, .away_goals = away_goals,
      .entry_minute = entry_minute, .finished = 1u};
  memcpy(result.actions, actions, sizeof(result.actions));
  if (played) {
    const unsigned level = mini_story_level(story->xp);
    MiniStoryLevelQuest quests[MINI_STORY_QUESTS_PER_LEVEL];
    mini_story_level_quests(story, level, quests);
    const unsigned reward = story_quest_apply(quests, actions, &result.quest_won);
    for (unsigned i = 0; i < MINI_STORY_QUESTS_PER_LEVEL; ++i)
      career->progress[level - 1u][i] = quests[i].progress;
    unsigned xp = (training ? STORY_TRAINING_XP : STORY_MATCH_XP) + reward;
    if (xp > UINT16_MAX - (unsigned)story->xp) xp = UINT16_MAX - story->xp;
    result.xp = xp;
    story->xp += xp;
    career->xp += xp;
    if (training) {
      unsigned best = story->player.role;
      for (unsigned i = 0; i < 3u; ++i) if (actions[i] > actions[best]) best = i;
      if (actions[best] && story->attributes[best] < 99u) {
        ++story->attributes[best];
        result.training_attribute = best + 1u;
      }
    }
  }
  career->prize = earned;
  career->cash = career->cash + earned > 99999999u ? 99999999u : career->cash + earned;
  career->receipt = result;
  return 1;
}

int mini_story_finish(MiniStory *story, const MiniStoryFixture *fixture,
    unsigned home_goals, unsigned away_goals, unsigned entry_minute,
    const uint16_t actions[MINI_STORY_ACTION_COUNT]) {
  MiniStoryFixture expected;
  if (!fixture || fixture->week || !actions || home_goals > 99u || away_goals > 99u ||
      actions[MINI_STORY_GOALS] > home_goals || entry_minute > 120u ||
      !mini_story_fixture(story, (MiniStoryMatchKind)fixture->kind, &expected) ||
      fixture->home != expected.home || fixture->away != expected.away || fixture->day != expected.day ||
      fixture->starter != expected.starter ||
      (expected.starter ? entry_minute != 0u : entry_minute < expected.earliest)) return 0;

  MiniStoryResult result = {.home_goals = home_goals, .away_goals = away_goals,
      .entry_minute = entry_minute, .finished = 1u};
  memcpy(result.actions, actions, sizeof(result.actions));
  MiniStoryLevelQuest quests[MINI_STORY_QUESTS_PER_LEVEL];
  mini_story_level_quests(story, mini_story_level(story->xp), quests);
  result.xp = (expected.kind == MINI_STORY_TRAINING ? STORY_TRAINING_XP : STORY_MATCH_XP) +
      story_quest_apply(quests, actions, &result.quest_won);
  if (expected.kind == MINI_STORY_TRAINING) {
    /* Start the comparison with the player's main role to break tied drills. */
    unsigned best = story->player.role;
    for (unsigned i = 0; i < 3u; ++i)
      if (actions[i] > actions[best]) best = i;
    if (actions[best] && story->attributes[best] < 99u) {
      story->attributes[best]++;
      result.training_attribute = best + 1u;
    }
    story->training_results[expected.day] = result;
  } else {
    if (!mini_soccer_competition_handoff_result(&story->season, 1)) return 0;
    const int recorded = mini_soccer_competition_record_result(&story->season,
        fixture->home, fixture->away, home_goals, away_goals);
    mini_soccer_competition_return_from_match(&story->season);
    if (!recorded) return 0;
    story->league_results[expected.day] = result;
  }
  story->xp += result.xp;
  return 1;
}
