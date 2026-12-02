#include "mini_soccer_story.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t initial_attributes[MINI_STORY_ROLE_COUNT][3] = {
  {68u, 61u, 52u}, {56u, 68u, 58u}, {50u, 60u, 68u}
};
static const MiniStoryAction match_actions[] = {
  MINI_STORY_TACKLES, MINI_STORY_PASSES, MINI_STORY_SHOTS
};
static const MiniStoryAction season_actions[] = {
  MINI_STORY_TACKLES, MINI_STORY_PASSES, MINI_STORY_GOALS
};
static const uint8_t match_targets[] = {3u, 5u, 2u};
static const uint8_t season_targets[] = {12u, 25u, 5u};

void mini_story_player_defaults(MiniStoryPlayer *player) {
  *player = (MiniStoryPlayer){.role = MINI_STORY_MIDFIELDER,
      .height = 175u, .weight = 70u, .shirt = 27u};
}

int mini_story_player_valid(const MiniStoryPlayer *player) {
  if (!player || player->role >= MINI_STORY_ROLE_COUNT ||
      player->face >= MINI_STORY_FACE_COUNT || player->hair >= MINI_STORY_HAIR_COUNT ||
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

int mini_story_valid(const MiniStory *story) {
  if (!story || !mini_story_player_valid(&story->player) ||
      !mini_competition_valid(&story->season) || story->promotion_seen > 1u ||
      (story->promotion_seen && story->xp < MINI_STORY_STARTER_XP)) return 0;
  for (unsigned i = 0; i < 3u; ++i)
    if (story->attributes[i] < initial_attributes[story->player.role][i] ||
        story->attributes[i] > 99u) return 0;
  unsigned xp = 0u;
  for (unsigned day = 0; day < MINI_SOCCER_COMPETITION_MATCHES; ++day) {
    const MiniStoryResult *official = &story->league_results[day];
    const MiniStoryResult *training = &story->training_results[day];
    if (!story->training_opponents[day] || story->training_opponents[day] == story->season.selected_team ||
        official->finished != (day < story->season.league.active_matchday) ||
        training->finished > 1u || (training->finished && day > story->season.league.active_matchday) ||
        (training->finished && (training->xp != 10u || training->training_attribute > 3u)) ||
        (official->finished && (official->xp != 40u + official->quest_won * 15u +
             official->season_quest_won * 30u || official->quest_won > 1u || official->season_quest_won > 1u))) return 0;
    xp += (official->finished ? official->xp : 0u) + (training->finished ? training->xp : 0u);
  }
  return xp == story->xp;
}

int mini_story_fixture(const MiniStory *story, MiniStoryMatchKind kind, MiniStoryFixture *fixture) {
  MiniSoccerCompetitionFixture next;
  if (!story || !fixture || !mini_soccer_competition_next_fixture(&story->season, &next)) return 0;
  const uint32_t club = story->season.selected_team;
  if (next.matchday >= MINI_SOCCER_COMPETITION_MATCHES) return 0;
  *fixture = (MiniStoryFixture){.kind = kind, .day = next.matchday, .home = club};
  if (kind == MINI_STORY_TRAINING) {
    if (story->training_results[next.matchday].finished) return 0;
    fixture->away = story->training_opponents[next.matchday];
    fixture->length = 3u;
    fixture->starter = 1u;
  } else if (kind == MINI_STORY_LEAGUE) {
    fixture->away = next.home == club ? next.away : next.home;
    fixture->length = 7u;
    fixture->starter = story->xp >= MINI_STORY_STARTER_XP;
    if (!fixture->starter) {
      fixture->earliest = 65u - (story->xp / 100u) * 10u;
      fixture->deadline = fixture->earliest + 10u;
    }
  } else return 0;
  return fixture->away && club != fixture->away;
}

int mini_story_should_request_entry(const MiniStoryFixture *fixture, uint32_t minute,
    int trailing, unsigned teammate_energy) {
  if (!fixture || fixture->kind != MINI_STORY_LEAGUE || fixture->starter ||
      minute < fixture->earliest) return 0;
  return trailing || teammate_energy <= 35u || minute + 3u >= fixture->deadline;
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

unsigned mini_story_season_progress(const MiniStory *story) {
  const MiniStoryAction action = mini_story_season_quest(story, NULL);
  unsigned total = 0u;
  for (unsigned i = 0; i < MINI_SOCCER_COMPETITION_MATCHES; ++i)
    if (story->league_results[i].finished) total += story->league_results[i].actions[action];
  return total;
}

unsigned mini_story_overall(const MiniStory *story) {
  const unsigned role = story->player.role;
  const unsigned weighted = story->attributes[0] + story->attributes[1] + story->attributes[2]
      + 3u * story->attributes[role];
  return (weighted + 3u) / 6u;
}

int mini_story_finish(MiniStory *story, const MiniStoryFixture *fixture,
    unsigned home_goals, unsigned away_goals, unsigned entry_minute,
    const uint16_t actions[MINI_STORY_ACTION_COUNT]) {
  MiniStoryFixture expected;
  if (!fixture || !actions || home_goals > 99u || away_goals > 99u ||
      actions[MINI_STORY_GOALS] > home_goals || entry_minute > 120u ||
      !mini_story_fixture(story, (MiniStoryMatchKind)fixture->kind, &expected) ||
      fixture->home != expected.home || fixture->away != expected.away || fixture->day != expected.day ||
      fixture->starter != expected.starter ||
      (expected.starter ? entry_minute != 0u : entry_minute < expected.earliest)) return 0;

  MiniStoryResult result = {.home_goals = home_goals, .away_goals = away_goals,
      .entry_minute = entry_minute, .finished = 1u};
  memcpy(result.actions, actions, sizeof(result.actions));
  if (expected.kind == MINI_STORY_TRAINING) {
    /* Start the comparison with the player's main role to break tied drills. */
    unsigned best = story->player.role;
    for (unsigned i = 0; i < 3u; ++i)
      if (actions[i] > actions[best]) best = i;
    if (actions[best] && story->attributes[best] < 99u) {
      story->attributes[best]++;
      result.training_attribute = best + 1u;
    }
    result.xp = 10u;
    story->training_results[expected.day] = result;
  } else {
    unsigned match_target, season_target;
    const MiniStoryAction match_action = mini_story_match_quest(story, &match_target);
    const MiniStoryAction season_action = mini_story_season_quest(story, &season_target);
    const unsigned previous = mini_story_season_progress(story);
    result.quest_won = actions[match_action] >= match_target;
    result.season_quest_won = previous < season_target && previous + actions[season_action] >= season_target;
    result.xp = 40u + result.quest_won * 15u + result.season_quest_won * 30u;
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
