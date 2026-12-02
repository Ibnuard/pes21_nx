#ifndef PES21_MINI_SOCCER_STORY_H
#define PES21_MINI_SOCCER_STORY_H

#include "mini_soccer_competition.h"

#define MINI_STORY_NAME_CAPACITY 48u
#define MINI_STORY_FACE_COUNT 4u
#define MINI_STORY_HAIR_COUNT 4u
#define MINI_STORY_STARTER_XP 300u

typedef enum {
  MINI_STORY_DEFENDER, MINI_STORY_MIDFIELDER, MINI_STORY_FORWARD,
  MINI_STORY_ROLE_COUNT
} MiniStoryRole;

typedef enum {
  MINI_STORY_TACKLES, MINI_STORY_PASSES, MINI_STORY_SHOTS, MINI_STORY_GOALS,
  MINI_STORY_ACTION_COUNT
} MiniStoryAction;

typedef enum { MINI_STORY_LEAGUE = 1, MINI_STORY_TRAINING } MiniStoryMatchKind;

typedef struct {
  char name[MINI_STORY_NAME_CAPACITY];
  uint8_t role, face, hair, height, weight, shirt;
} MiniStoryPlayer;

typedef struct {
  uint16_t actions[MINI_STORY_ACTION_COUNT];
  uint8_t home_goals, away_goals, entry_minute, xp, training_attribute, quest_won;
  uint8_t season_quest_won, finished;
} MiniStoryResult;

typedef struct {
  MiniSoccerCompetition season;
  MiniStoryPlayer player;
  uint32_t training_opponents[MINI_SOCCER_COMPETITION_MATCHES];
  MiniStoryResult league_results[MINI_SOCCER_COMPETITION_MATCHES];
  MiniStoryResult training_results[MINI_SOCCER_COMPETITION_MATCHES];
  uint16_t xp;
  uint8_t attributes[3]; /* Ball Winning, Low Pass, Finishing. */
  uint8_t promotion_seen;
} MiniStory;

typedef struct {
  uint32_t home, away, day;
  uint8_t kind, length, starter, earliest, deadline;
} MiniStoryFixture;

void mini_story_player_defaults(MiniStoryPlayer *player);
int mini_story_player_valid(const MiniStoryPlayer *player);
int mini_story_begin(MiniStory *story, const MiniStoryPlayer *player,
    uint32_t club, const uint32_t *pool, uint32_t count, uint32_t seed);
int mini_story_valid(const MiniStory *story);
int mini_story_fixture(const MiniStory *story, MiniStoryMatchKind kind,
    MiniStoryFixture *fixture);
int mini_story_should_request_entry(const MiniStoryFixture *fixture,
    uint32_t minute, int trailing, unsigned teammate_energy);
int mini_story_finish(MiniStory *story, const MiniStoryFixture *fixture,
    unsigned home_goals, unsigned away_goals, unsigned entry_minute,
    const uint16_t actions[MINI_STORY_ACTION_COUNT]);
MiniStoryAction mini_story_match_quest(const MiniStory *story, unsigned *target);
MiniStoryAction mini_story_season_quest(const MiniStory *story, unsigned *target);
unsigned mini_story_season_progress(const MiniStory *story);
unsigned mini_story_overall(const MiniStory *story);

int mini_story_load(MiniStory *story);
int mini_story_save(const MiniStory *story);
int mini_story_save_exists(void);
int mini_competition_load(MiniSoccerCompetition *competition);
int mini_competition_save(const MiniSoccerCompetition *competition);
int mini_competition_save_exists(void);
int mini_competition_valid(const MiniSoccerCompetition *competition);

#endif
