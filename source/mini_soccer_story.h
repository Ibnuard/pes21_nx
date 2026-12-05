#ifndef PES21_MINI_SOCCER_STORY_H
#define PES21_MINI_SOCCER_STORY_H

#include "mini_soccer_competition.h"
#include "cup_tournament.h"

#define MINI_STORY_NAME_CAPACITY 48u
#define MINI_STORY_FACE_COUNT 4u
#define MINI_STORY_HAIR_COUNT 4u
#define MINI_STORY_APPEARANCE_LIMIT 256u
#define MINI_STORY_STARTER_XP 300u
#define MINI_STORY_SLOT_COUNT 3u
#define MINI_STORY_MAX_LEVEL 25u
#define MINI_STORY_XP_PER_LEVEL 25u
#define MINI_STORY_LEGEND_LEVEL 15u
#define MINI_STORY_QUESTS_PER_LEVEL 3u
#define MINI_STORY_WEEK_TEAMS 8u

typedef enum {
  MINI_STORY_DEFENDER, MINI_STORY_MIDFIELDER, MINI_STORY_FORWARD,
  MINI_STORY_ROLE_COUNT
} MiniStoryRole;

typedef enum {
  MINI_STORY_TACKLES, MINI_STORY_PASSES, MINI_STORY_SHOTS, MINI_STORY_GOALS,
  MINI_STORY_ACTION_COUNT
} MiniStoryAction;

typedef enum { MINI_STORY_LEAGUE = 1, MINI_STORY_TRAINING } MiniStoryMatchKind;
enum { MINI_STORY_SUPERSTAR = 5u, MINI_STORY_LEGEND = 6u };

typedef enum {
  MINI_STORY_BALL_WINNING, MINI_STORY_LOW_PASS, MINI_STORY_FINISHING,
  MINI_STORY_SPEED, MINI_STORY_ACCELERATION, MINI_STORY_PHYSICAL,
  MINI_STORY_STAMINA, MINI_STORY_BALL_CONTROL, MINI_STORY_RATING_COUNT
} MiniStoryRating;

typedef struct {
  uint16_t target, progress;
  uint8_t action, reward;
} MiniStoryLevelQuest;

static inline unsigned mini_story_level(unsigned xp) {
  const unsigned level = 1u + xp / MINI_STORY_XP_PER_LEVEL;
  return level < MINI_STORY_MAX_LEVEL ? level : MINI_STORY_MAX_LEVEL;
}

typedef struct MiniStoryPlayer {
  char name[MINI_STORY_NAME_CAPACITY];
  uint8_t role, face, hair, height, weight, shirt;
} MiniStoryPlayer;

typedef struct {
  uint16_t actions[MINI_STORY_ACTION_COUNT];
  uint8_t home_goals, away_goals, entry_minute, xp, training_attribute, quest_won;
  uint8_t season_quest_won, finished;
} MiniStoryResult;

typedef struct {
  uint32_t team;
  uint8_t rating;
} MiniStoryClubSeed;

typedef struct {
  CupTournament cup;
  MiniStoryResult receipt;
  uint32_t week, cash, prize, wins, titles;
  uint16_t xp;
  uint16_t progress[MINI_STORY_MAX_LEVEL][MINI_STORY_QUESTS_PER_LEVEL];
  uint8_t extra_ratings[MINI_STORY_RATING_COUNT - 3u];
  uint8_t seed_ovr, training_mask;
} MiniStoryCareer;

typedef struct {
  MiniSoccerCompetition season;
  MiniStoryPlayer player;
  uint32_t training_opponents[MINI_SOCCER_COMPETITION_MATCHES];
  MiniStoryResult league_results[MINI_SOCCER_COMPETITION_MATCHES];
  MiniStoryResult training_results[MINI_SOCCER_COMPETITION_MATCHES];
  uint16_t xp;
  uint8_t attributes[3]; /* Ball Winning, Low Pass, Finishing. */
  uint8_t promotion_seen;
  MiniStoryCareer career;
} MiniStory;

typedef struct {
  uint32_t home, away, day, week;
  uint8_t kind, length, starter, earliest, deadline, locked_difficulty;
  uint8_t ratings[MINI_STORY_RATING_COUNT];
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
void mini_story_level_quests(const MiniStory *story, unsigned level,
    MiniStoryLevelQuest quests[MINI_STORY_QUESTS_PER_LEVEL]);
unsigned mini_story_result_quest_xp(const MiniStoryResult *result, int training);
unsigned mini_story_season_progress(const MiniStory *story);
unsigned mini_story_overall(const MiniStory *story);
void mini_story_ratings(const MiniStory *story, uint8_t ratings[MINI_STORY_RATING_COUNT]);
static inline const char *mini_story_rating_label(unsigned rating) {
  static const char *const labels[] = {"BALL WINNING", "LOW PASS", "FINISHING", "SPRINT",
      "ACCELERATION", "PHYSICAL CONTACT", "STAMINA", "BALL CONTROL"};
  return rating < MINI_STORY_RATING_COUNT ? labels[rating] : "";
}
unsigned mini_story_upgrade_cost(const MiniStory *story, unsigned rating);
int mini_story_upgrade(MiniStory *story, unsigned rating);
int mini_story_week_begin(MiniStory *story, const MiniStoryClubSeed *pool, unsigned count);
int mini_story_week_finish(MiniStory *story, const MiniStoryFixture *fixture,
    unsigned home_goals, unsigned away_goals, uint32_t shootout_winner,
    unsigned entry_minute, const uint16_t actions[MINI_STORY_ACTION_COUNT]);

int mini_story_load(MiniStory *story);
int mini_story_save(const MiniStory *story);
int mini_story_save_exists(void);
int mini_story_load_slot(unsigned slot, MiniStory *story);
int mini_story_save_slot(unsigned slot, const MiniStory *story);
int mini_story_slot_exists(unsigned slot);
int mini_competition_load(MiniSoccerCompetition *competition);
int mini_competition_save(const MiniSoccerCompetition *competition);
int mini_competition_save_exists(void);
int mini_competition_valid(const MiniSoccerCompetition *competition);

#endif
