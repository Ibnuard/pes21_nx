#ifndef PES21_COMPETITION_FRONTEND_H
#define PES21_COMPETITION_FRONTEND_H

#include <stdint.h>
#include "cup_tournament.h"
#include "competition_entry_draft.h"
#include "league_tournament.h"
#include "mini_soccer_competition.h"
#include "mini_soccer_story.h"

typedef enum {
  COMPETITION_FRONTEND_NONE = 0,
  COMPETITION_FRONTEND_MATCH_MODE,
  COMPETITION_FRONTEND_MODES,
  COMPETITION_FRONTEND_CUP_LANDING,
  COMPETITION_FRONTEND_CUP_SLOTS,
  COMPETITION_FRONTEND_CUP_SETTINGS,
  COMPETITION_FRONTEND_CUP_TEAMS,
  COMPETITION_FRONTEND_CUP_BRACKET,
  COMPETITION_FRONTEND_CUP_CHECKPOINT,
  COMPETITION_FRONTEND_NOTICE,
  COMPETITION_FRONTEND_LEAGUE_LANDING,
  COMPETITION_FRONTEND_LEAGUE_SLOTS,
  COMPETITION_FRONTEND_LEAGUE_SETTINGS,
  COMPETITION_FRONTEND_LEAGUE_HUB,
  COMPETITION_FRONTEND_MASTER_LEAGUE,
  COMPETITION_FRONTEND_MANAGER_DUMMY,
  COMPETITION_FRONTEND_MINI_MODES,
  COMPETITION_FRONTEND_MINI_COMPETITION,
  COMPETITION_FRONTEND_MINI_STORY,
} CompetitionFrontendState;

enum {
  COMPETITION_ACTION_NONE = 0,
  COMPETITION_ACTION_EXHIBITION = 1,
  COMPETITION_ACTION_TWO_PLAYER = 2,
  COMPETITION_ACTION_CUP_TEAM_PICKER = 3,
  COMPETITION_ACTION_CUP_FIXTURE = 4,
  COMPETITION_ACTION_LEAGUE_FIXTURE = 5,
  COMPETITION_ACTION_MANAGER_NAME = 6,
  COMPETITION_ACTION_MANAGER_PLAN = 7,
  COMPETITION_ACTION_MINI_SOCCER = 8,
  COMPETITION_ACTION_MINI_SOCCER_TWO_PLAYER = 9,
  COMPETITION_ACTION_MINI_FOOTBALLER = 10,
  COMPETITION_ACTION_MINI_COMPETITION = 11,
  COMPETITION_ACTION_MINI_STORY_NAME = 12,
  COMPETITION_ACTION_MINI_STORY_MATCH = 13,
  COMPETITION_ACTION_MINI_STORY_BENCH_TEST = 14,
};

typedef enum {
  MINI_STORY_CREATE, MINI_STORY_SHIRT, MINI_STORY_HUB, MINI_STORY_QUESTS,
  MINI_STORY_RECAP, MINI_STORY_RECEIPT,
  MINI_STORY_LANDING, MINI_STORY_SLOTS,
  MINI_STORY_TOURNAMENT, MINI_STORY_UPGRADE,
} MiniStoryPage;

enum { MINI_STORY_CREATE_FACE = 1, MINI_STORY_CREATE_HAIR = 2 };

typedef struct {
  char name[MINI_STORY_NAME_CAPACITY];
  uint32_t club, day, xp;
  uint8_t available, occupied;
} MiniStorySlotView;

typedef struct {
  MiniStoryPage page;
  MiniStoryPlayer player;
  MiniStoryResult result;
  uint32_t club, opponent, day, xp, overall, place, goals, minutes;
  uint32_t cash, prize, champion, titles, wins;
  uint8_t round, seed_ovr, difficulty;
  uint8_t ratings[MINI_STORY_RATING_COUNT];
  uint16_t costs[MINI_STORY_RATING_COUNT];
  CupFixture bracket[MINI_STORY_WEEK_TEAMS - 1u];
  unsigned quest_goal, quest_count, season_goal, season_count, quest_reward_xp;
  MiniStoryAction quest_action, season_action;
  uint8_t focus, info, ready, training_done, promoted, training_result;
  uint8_t loading_slot, replace_confirm;
  uint16_t face_count, hair_count;
  MiniStorySlotView slots[MINI_STORY_SLOT_COUNT];
  MiniStoryLevelQuest level_quests[MINI_STORY_QUESTS_PER_LEVEL];
} MiniStoryView;

void competition_frontend_story_appearance_catalog(unsigned faces, unsigned hairstyles);

void competition_frontend_story_view(MiniStoryView *view);
void competition_frontend_story_set_ready(int ready);
void competition_frontend_story_set_bench_test(int ready);
int competition_frontend_story_bench_test_available(void);
void competition_frontend_story_name_result(const char *text);
int competition_frontend_story_fixture(MiniStoryFixture *fixture, MiniStoryPlayer *player,
    uint8_t attributes[3]);
void competition_frontend_story_handoff_result(int opened);
int competition_frontend_story_active(void);
int competition_frontend_story_result(uint32_t home, uint32_t away,
    unsigned home_goals, unsigned away_goals, uint32_t shootout_winner, unsigned entry,
    const uint16_t actions[MINI_STORY_ACTION_COUNT]);

void competition_frontend_open_match_mode(void);
void competition_frontend_open_mini_modes(uint32_t focus);
void competition_frontend_reselect_mini_footballer(void);
void competition_frontend_match_action_result(int opened);
void competition_frontend_match_action_failed(const char *message);
/* Human controller count, independent of the seven players in each squad. */
int competition_frontend_mini_players_open(void);
uint32_t competition_frontend_mini_player_count(void);
int competition_frontend_mini_players_pending(void);
int competition_frontend_mini_team_picker(void);
int competition_frontend_mini_footballer_picker(void);
uint32_t competition_frontend_mini_selected_team(void);
uint32_t competition_frontend_mini_random_opponent(uint32_t team);
const MiniSoccerCompetition *competition_frontend_mini_competition(void);
int competition_frontend_mini_match_teams(uint32_t *home, uint32_t *away);
int competition_frontend_mini_match_active(void);
void competition_frontend_mini_handoff_result(int opened);
void competition_frontend_mini_match_result(uint32_t home, uint32_t away,
    uint32_t home_goals, uint32_t away_goals);
void competition_frontend_mini_restore_after_match(void);
void competition_frontend_open_modes(void);
void competition_frontend_open_online_league(void);
void competition_frontend_open_manager_dev(void);
void competition_frontend_close(void);
void competition_frontend_finish_close(void);
void competition_frontend_manager_name_result(const char *text);

int competition_frontend_active(void);
int competition_frontend_closing(void);
CompetitionFrontendState competition_frontend_state(void);
uint32_t competition_frontend_focus(void);
uint32_t competition_frontend_item_count(void);
const char *competition_frontend_title(void);
const char *competition_frontend_subtitle(void);
const char *competition_frontend_item_label(uint32_t index);
const char *competition_frontend_item_value(uint32_t index);
const char *competition_frontend_slot_competition(uint32_t index);
const char *competition_frontend_slot_progress(uint32_t index);
int competition_frontend_item_enabled(uint32_t index);
const char *competition_frontend_status(void);
int competition_frontend_save_pending(void);
uint32_t competition_frontend_status_serial(void);
int competition_frontend_confirmation_active(void);
uint32_t competition_frontend_confirmation_focus(void);
const char *competition_frontend_confirmation_title(void);
const char *competition_frontend_confirmation_body(void);
const char *competition_frontend_confirmation_accept(void);

uint32_t competition_frontend_cup_team_count(void);
uint32_t competition_frontend_cup_setting_count(void);
uint32_t competition_frontend_cup_setting_row(uint32_t visible_index);
uint32_t competition_frontend_cup_setting_focus(void);
int competition_frontend_cup_general_open(void);
uint32_t competition_frontend_cup_general_count(void);
uint32_t competition_frontend_cup_general_focus(void);
const char *competition_frontend_cup_general_label(uint32_t index);
const char *competition_frontend_cup_general_value(uint32_t index);
const char *competition_frontend_cup_team_name(uint32_t index);
uint32_t competition_frontend_cup_player_count(void);
uint32_t competition_frontend_cup_required_controller_mask(void);
uint32_t competition_frontend_cup_connected_controller_mask(void);
int competition_frontend_cup_controllers_ready(void);
int competition_frontend_cup_team_selected(uint32_t index);
int competition_frontend_cup_teams_ready(void);
int competition_frontend_cup_team_picker_active(void);
uint32_t competition_frontend_cup_picker_phase(void);
uint32_t competition_frontend_cup_picker_focus(void);
uint32_t competition_frontend_cup_picker_scroll(void);
uint32_t competition_frontend_cup_picker_visible_count(void);
uint32_t competition_frontend_cup_picker_focused_team(void);
const char *competition_frontend_cup_picker_title(void);
const char *competition_frontend_cup_picker_label(uint32_t index);
uint32_t competition_frontend_cup_picker_badge(uint32_t index);
uint32_t competition_frontend_cup_team_picker_index(void);
const char *competition_frontend_cup_team_picker_name(void);
const char *competition_frontend_cup_team_picker_name_at(int relative);
uint32_t competition_frontend_cup_team_badge(uint32_t slot);
uint32_t competition_frontend_cup_picker_category_count(void);
uint32_t competition_frontend_cup_picker_category(uint32_t index);
int competition_frontend_cup_team_allowed(uint32_t team_id);
void competition_frontend_cup_team_picker_result(uint32_t team_id);
const CupTournament *competition_frontend_cup_tournament(void);
const CompetitionEntryDraft *competition_frontend_cup_draft(void);
int competition_frontend_cup_bracket_editing(void);
int competition_frontend_cup_opening_rule_popup(void);
uint32_t competition_frontend_cup_bracket_slot_focus(void);
uint32_t competition_frontend_cup_bracket_swap_source(void);
int competition_frontend_cup_bracket_editable(void);
const char *competition_frontend_cup_name(void);
uint32_t competition_frontend_cup_catalog_index(void);
const char *competition_frontend_cup_logo_file(void);
const char *competition_frontend_cup_round_name(uint32_t round);
int competition_frontend_cup_next_fixture(uint32_t *round, uint32_t *index);
int competition_frontend_cup_match_teams(uint32_t *home, uint32_t *away);
int competition_frontend_cup_team_is_human(uint32_t team);
uint32_t competition_frontend_cup_player_slot(uint32_t team);
uint32_t competition_frontend_cup_view_round(void);
uint32_t competition_frontend_cup_view_first_fixture(void);
uint32_t competition_frontend_cup_view_count(void);
uint32_t competition_frontend_cup_view_index(void);
uint32_t competition_frontend_cup_view_stage_count(void);
uint32_t competition_frontend_cup_view_page_count(void);
uint32_t competition_frontend_cup_view_page_index(void);
uint32_t competition_frontend_cup_game_time(void);
uint32_t competition_frontend_cup_com_level(void);
uint32_t competition_frontend_cup_max_substitutions(void);
uint32_t competition_frontend_cup_injuries(void);
uint32_t competition_frontend_cup_ball_index(void);
uint32_t competition_frontend_cup_var(void);
uint32_t competition_frontend_cup_player_condition(void);
int competition_frontend_cup_home_away(void);
int competition_frontend_cup_third_place(void);
int competition_frontend_cup_extra_time(void);
int competition_frontend_cup_penalty(void);
/* Returns 1 or 2 for a two-leg knockout match, 0 for a single match.
 * First-leg scores are ordered as the native match HOME/AWAY teams. */
uint32_t competition_frontend_match_leg(uint8_t *first_home,
                                         uint8_t *first_away);
int competition_frontend_league_extra_time(void);
int competition_frontend_league_penalty(void);
int competition_frontend_cup_match_active(void);
/* Team values are logical catalog IDs in native HOME/AWAY order, not encoded
 * physical native IDs (physical_team_id << 14). */
typedef struct {
  uint32_t native_home_team;
  uint32_t native_away_team;
  uint32_t round;
  uint32_t fixture_index;
  uint32_t two_leg_decider;
  uint32_t first_home_goals;
  uint32_t first_away_goals;
} CompetitionCupFinalContext;
/* Read-only, live standalone Cup championship final. Call at the native result
 * boundary, after a successful handoff; never cache this for later eligibility.
 * Uses the HOME/AWAY order already established by cup_match_teams(). On failure
 * clears context, without changing match ordering, tournament or save state. */
int competition_frontend_cup_live_final_context(
    CompetitionCupFinalContext *context);
int competition_frontend_cup_take_champion_presentation(void);
void competition_frontend_cup_handoff_result(int opened);
/* Shootout-only score, in native HOME/AWAY order. Never added to match goals. */
void competition_frontend_penalty_result(uint32_t home, uint32_t away);
void competition_frontend_cup_match_result(uint32_t home_goals,
                                           uint32_t away_goals);
void competition_frontend_cup_restore_after_match(void);

const LeagueTournament *competition_frontend_league_tournament(void);
/* Presentation only; these pages never change the persisted season. */
typedef enum {
  LEAGUE_PAGE_HOME, LEAGUE_PAGE_TEAMS, LEAGUE_PAGE_TABLE,
  LEAGUE_PAGE_MATCHES, LEAGUE_PAGE_SCORERS, LEAGUE_PAGE_BRACKET
} LeagueFrontendPage;
LeagueFrontendPage competition_frontend_league_page(void);
uint32_t competition_frontend_league_news_index(void);
float competition_frontend_league_news_progress(void);
uint32_t competition_frontend_league_view_matchday(void);
uint32_t competition_frontend_league_team_count(void);
uint32_t competition_frontend_league_player_count(void);
int competition_frontend_league_home_away(void);
LeagueSystem competition_frontend_league_system(void);
int competition_frontend_league_slots_saving(void);
int competition_frontend_league_slot_valid(uint32_t slot);
const char *competition_frontend_league_name(void);
uint32_t competition_frontend_league_catalog_index(void);
const char *competition_frontend_league_logo_file(void);
const CompetitionEntryDraft *competition_frontend_league_draft(void);
uint32_t competition_frontend_league_table_page(void);
uint32_t competition_frontend_league_schedule_page(void);
uint32_t competition_frontend_league_bracket_round(void);
uint32_t competition_frontend_league_bracket_page(void);
int competition_frontend_league_scorers_open(void);
int competition_frontend_league_teams_editing(void);
uint32_t competition_frontend_league_team_slot_focus(void);
int competition_frontend_league_match_active(void);
/* Active event wins over the clubs' domestic leagues. Mixed exhibitions use
 * the default skin; no team ID is interpreted as a competition ID. */
uint32_t competition_frontend_scoreboard(uint32_t home, uint32_t away);
int competition_frontend_league_match_is_knockout(void);
int competition_frontend_league_match_teams(uint32_t *home, uint32_t *away);
int competition_frontend_league_team_is_human(uint32_t team);
void competition_frontend_league_handoff_result(int opened);
void competition_frontend_league_match_result(uint32_t home_goals,
                                               uint32_t away_goals);
void competition_frontend_league_match_result_with_scorers(
    uint32_t home_goals, uint32_t away_goals,
    const LeagueScorer *scorers, uint32_t scorer_count);
void competition_frontend_league_restore_after_match(void);

typedef enum { CUP_PAGE_HOME, CUP_PAGE_BRACKET, CUP_PAGE_MATCHES, CUP_PAGE_TEAMS } CupFrontendPage;
CupFrontendPage competition_frontend_cup_page(void);
int competition_frontend_cup_slots_saving(void);
int competition_frontend_cup_slot_valid(uint32_t slot);
uint32_t competition_frontend_cup_news_index(void);
float competition_frontend_cup_news_progress(void);
void competition_frontend_tick(uint64_t milliseconds);

void competition_frontend_pad_event(uint32_t buttons,
                                    uint32_t previous_buttons);
void competition_frontend_axis_event(uint32_t buttons,uint32_t previous_buttons,
                                    int32_t x,int32_t y,uint64_t now_ms);
void competition_frontend_discard_input(uint32_t buttons);
uint32_t competition_frontend_take_action(void);
int competition_frontend_take_controller_gate_request(void);
int competition_frontend_take_input_consumed(void);

#endif
