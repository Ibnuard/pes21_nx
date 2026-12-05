#include "competition_frontend.h"

#include <stdio.h>
#include <string.h>

#include "exhibition_team_catalog.h"
#include "fl26_cup_catalog_generated.h"
#include "fl26_league_catalog_generated.h"
#include "ue4_hooks.h"
#include "cup_tournament.h"
#include "cup_save.h"
#include "league_save.h"
#include "master_league_frontend.h"
#include "manager_league_dummy.h"
#include "manager_league_client.h"
#include "scoreboard_theme.h"
#include "competition_seed.h"
#include "menu_axis_navigation.h"
#include "mini_soccer.h"
#include "manager_club_picker.h"

#define COMPETITION_MAX_PLAYER_SLOTS 8u
#define COMPETITION_SAVE_SLOT_COUNT 3u
#define COMPETITION_BUTTON_B (1u << 0)
#define COMPETITION_BUTTON_A (1u << 1)
#define COMPETITION_BUTTON_Y (1u << 2)
#define COMPETITION_BUTTON_X (1u << 3)
#define COMPETITION_BUTTON_L (1u << 4)
#define COMPETITION_BUTTON_ZL (1u << 5)
#define COMPETITION_BUTTON_R (1u << 7)
#define COMPETITION_BUTTON_UP (1u << 10)
#define COMPETITION_BUTTON_DOWN (1u << 11)
#define COMPETITION_BUTTON_LEFT (1u << 12)
#define COMPETITION_BUTTON_RIGHT (1u << 13)

static CompetitionFrontendState frontend_state;
static uint32_t frontend_focus;
static uint32_t frontend_pending_action;
static uint32_t frontend_controller_gate_request;
static uint32_t frontend_input_consumed;
static uint32_t frontend_skip_input_tick;
static uint32_t frontend_buttons_latched;
static uint32_t frontend_axis_repeat;
static int32_t frontend_sample_x,frontend_sample_y;
static NxMenuAxisRepeat frontend_axis;
static uint32_t frontend_closing;
static uint32_t mini_players_open, mini_player_count = 1u, mini_players_pending;
static uint32_t mini_picker_kind, mini_selected_team;
static MiniSoccerCompetition mini_competition;
static MiniSoccerCompetition mini_competition_draft;
static MiniStory mini_story, mini_story_draft;
static MiniStoryPlayer mini_story_player;
static MiniStorySlotView mini_story_slots[MINI_STORY_SLOT_COUNT];
static unsigned mini_story_slot, mini_story_loading_slot, mini_story_replace_confirm;
static MiniStoryFixture mini_story_fixture_pending;
static MiniStoryResult mini_story_receipt;
static MiniStoryPage mini_story_page;
static uint32_t mini_story_club;
static uint8_t mini_story_ready, mini_story_preview, mini_story_info;
static uint8_t mini_story_bench_test;
static uint8_t mini_story_active, mini_story_pending, mini_story_receipt_pending;
static uint8_t mini_story_receipt_training;
static uint8_t mini_story_shirts[100];
static uint8_t mini_competition_save_failed, mini_story_save_failed;

static uint32_t competition_mini_club_pool(uint32_t pool[EXHIBITION_TEAM_CATALOG_COUNT]);
static void competition_mini_open_picker(uint32_t kind);
static void competition_story_open(int preview);
static void competition_story_pad(uint32_t pressed);
static uint32_t cup_save_pending, league_save_pending;
static uint32_t cup_shootout_winner, league_shootout_winner;
static uint32_t league_tiebreak;
static char frontend_status[96];
static uint32_t frontend_status_serial;
enum { COMPETITION_CONFIRM_NONE, COMPETITION_CONFIRM_SAVE_CUP,
       COMPETITION_CONFIRM_SAVE_LEAGUE, COMPETITION_CONFIRM_LEAVE_CUP,
       COMPETITION_CONFIRM_LEAVE_LEAGUE };
static uint32_t frontend_confirm_kind, frontend_confirm_focus;
static uint32_t frontend_confirm_slot;
static char frontend_confirm_title[64], frontend_confirm_body[256];

static void competition_request_confirmation(uint32_t kind, uint32_t slot) {
  frontend_confirm_kind = kind;
  frontend_confirm_focus = 1u; /* Cancel, never inherit the underlying focus. */
  frontend_confirm_slot = slot;
  const int save = kind == COMPETITION_CONFIRM_SAVE_CUP ||
                   kind == COMPETITION_CONFIRM_SAVE_LEAGUE;
  const char *mode = kind == COMPETITION_CONFIRM_SAVE_CUP ||
                    kind == COMPETITION_CONFIRM_LEAVE_CUP ? "Cup" : "League";
  if (save) {
    snprintf(frontend_confirm_title, sizeof(frontend_confirm_title),
             "OVERWRITE %s SLOT %u?", kind == COMPETITION_CONFIRM_SAVE_CUP ? "CUP" : "LEAGUE", slot + 1u);
    snprintf(frontend_confirm_body, sizeof(frontend_confirm_body),
             "Replace the existing data in %s slot %u with this competition? "
             "Previous progress in this slot will be replaced. Other slots stay unchanged.",
             mode, slot + 1u);
  } else if ((kind == COMPETITION_CONFIRM_LEAVE_CUP && cup_save_pending) ||
             (kind == COMPETITION_CONFIRM_LEAVE_LEAGUE && league_save_pending)) {
    snprintf(frontend_confirm_title, sizeof(frontend_confirm_title), "UNSAVED PROGRESS");
    snprintf(frontend_confirm_body, sizeof(frontend_confirm_body),
             "The last save failed. Retry saving before leaving this %s. "
             "If it still fails, your progress stays here. Cancel to choose another save slot.", mode);
  } else {
    snprintf(frontend_confirm_title, sizeof(frontend_confirm_title), "RETURN TO TOP MENU?");
    snprintf(frontend_confirm_body, sizeof(frontend_confirm_body),
             "Leaving this %s will discard any progress since your last save. "
             "Cancel to stay here and save first.", mode);
  }
}

int competition_frontend_confirmation_active(void) { return frontend_confirm_kind != 0u; }
uint32_t competition_frontend_confirmation_focus(void) { return frontend_confirm_focus; }
const char *competition_frontend_confirmation_title(void) { return frontend_confirm_title; }
const char *competition_frontend_confirmation_body(void) { return frontend_confirm_body; }
const char *competition_frontend_confirmation_accept(void) {
  if ((frontend_confirm_kind == COMPETITION_CONFIRM_LEAVE_CUP && cup_save_pending) ||
      (frontend_confirm_kind == COMPETITION_CONFIRM_LEAVE_LEAGUE && league_save_pending))
    return "RETRY & LEAVE";
  return frontend_confirm_kind == COMPETITION_CONFIRM_SAVE_CUP ||
         frontend_confirm_kind == COMPETITION_CONFIRM_SAVE_LEAGUE ? "OVERWRITE" : "LEAVE";
}

static uint32_t cup_player_count = 1;
static uint32_t cup_team_count = 16;
static uint32_t cup_select = 0;
static uint32_t cup_com_level = 3;
static uint32_t cup_home_away;
static uint32_t cup_third_place;
static uint32_t cup_game_time = 10;
static uint32_t cup_extra_time = 1;
static uint32_t cup_max_substitutions = 5;
static uint32_t cup_injuries = 1;
static uint32_t cup_ball_index;
static uint32_t cup_var = 1;
static uint32_t cup_player_condition = 5;
static uint32_t cup_general_open;
static uint32_t cup_general_focus;
static uint32_t cup_team_catalog_index[COMPETITION_MAX_PLAYER_SLOTS];
static uint8_t cup_team_selected[COMPETITION_MAX_PLAYER_SLOTS];
static uint32_t cup_team_picker_active;
static uint32_t cup_team_picker_category;
static uint32_t cup_team_picker_phase;
static uint32_t cup_team_picker_focus;
static uint32_t cup_team_picker_scroll;
static uint8_t cup_slot_valid[COMPETITION_SAVE_SLOT_COUNT];
static uint8_t cup_slot_occupied[COMPETITION_SAVE_SLOT_COUNT];
static uint8_t cup_slot_completed[COMPETITION_SAVE_SLOT_COUNT];
static char cup_slot_competition[COMPETITION_SAVE_SLOT_COUNT][40];
static char cup_slot_progress[COMPETITION_SAVE_SLOT_COUNT][32];
static CupTournament cup_tournament;
static uint32_t cup_tournament_valid;
static uint32_t cup_pending_round;
static uint32_t cup_pending_index;
static uint32_t cup_match_active;
static uint32_t cup_match_result_received;
static uint32_t cup_champion_presentation_pending;
static uint32_t cup_match_swapped;
static uint32_t cup_bracket_stage;
static uint32_t cup_bracket_page;
static CompetitionEntryDraft cup_draft;
static uint32_t cup_bracket_editing;
static uint32_t cup_opening_rule_popup;
static uint32_t cup_bracket_slot_focus;
static uint32_t cup_bracket_swap_source = UINT32_MAX;
static uint32_t cup_first_match_started;
static uint32_t cup_slots_saving;
static uint32_t cup_active_slot = UINT32_MAX;
/* Presentation state only: never serialized into a Cup save. */
static CupFrontendPage cup_page;
static uint32_t cup_news_index;
static uint64_t cup_news_tick;
static uint64_t cup_news_elapsed;

static uint32_t league_player_count = 1u;
static uint32_t league_team_count = 16u;
static uint32_t league_home_away;
static uint32_t league_select;
static uint32_t league_system = LEAGUE_SYSTEM_STANDINGS;
static CompetitionEntryDraft league_draft;
static LeagueTournament league_tournament;
static uint32_t league_tournament_valid;
static uint32_t league_table_page;
static uint32_t league_schedule_page;
static uint32_t league_bracket_round;
static uint32_t league_bracket_page;
static uint32_t league_teams_editing;
static uint32_t league_team_slot_focus;
static uint32_t league_match_active;
static uint32_t league_match_result_received;
static uint32_t league_match_swapped;
static uint32_t league_pending_fixture;
static uint32_t league_pending_round;
static uint32_t league_pending_index;
static uint32_t league_slots_saving;
static uint32_t league_active_slot = UINT32_MAX;
static uint8_t league_slot_valid[LEAGUE_SAVE_SLOTS];
static uint8_t league_slot_occupied[LEAGUE_SAVE_SLOTS];
static uint8_t league_slot_completed[LEAGUE_SAVE_SLOTS];
static char league_slot_competition[LEAGUE_SAVE_SLOTS][40];
static char league_slot_progress[LEAGUE_SAVE_SLOTS][32];
static LeagueFrontendPage league_page;
static uint32_t league_news_index, league_view_matchday;
static uint64_t league_news_tick, league_news_elapsed;

enum {
  CUP_HUB_ACTION_TEAMS = 0,
  CUP_HUB_ACTION_NEXT = 1,
  CUP_HUB_ACTION_GENERAL = 2,
  CUP_HUB_ACTION_SAVE = 3,
  CUP_HUB_ACTION_BRACKET = 4,
  CUP_HUB_ACTION_NEWS = 5,
};

static uint32_t competition_bracket_stage_count(void) {
  return cup_tournament.round_count;
}

static uint32_t competition_bracket_stage_pages(uint32_t stage) {
  const uint32_t stages = competition_bracket_stage_count();
  if (stage >= stages) return 0u;
  if (stage + 2u >= stages) return 1u;
  const uint32_t fixtures = cup_tournament_fixture_count(&cup_tournament,
                                                          stage);
  return (fixtures + 1u) / 2u;
}

static uint32_t competition_bracket_view_count(void) {
  uint32_t views = 0;
  for (uint32_t stage = 0; stage < competition_bracket_stage_count(); stage++)
    views += competition_bracket_stage_pages(stage);
  return views;
}

static void competition_bracket_view_active(void) {
  const uint32_t stages = competition_bracket_stage_count();
  cup_bracket_stage = !stages ? 0u
      : cup_tournament.active_round < stages ? cup_tournament.active_round : stages - 1u;
  cup_bracket_page = 0u;
  uint32_t next_round = 0, next_index = 0;
  if (cup_tournament_next_human(&cup_tournament, &next_round, &next_index) &&
      next_round == cup_bracket_stage &&
      competition_bracket_stage_pages(cup_bracket_stage) > 1u)
    cup_bracket_page = next_index / 2u;
}

static void competition_clear_status(void) {
  frontend_status[0] = '\0';
  frontend_status_serial++;
}

static void competition_set_status(const char *status) {
  if (!status)
    status = "";
  snprintf(frontend_status, sizeof(frontend_status), "%s", status);
  frontend_status_serial++;
}

static void competition_reset_cup_setup(void) {
  memset(&cup_tournament, 0, sizeof(cup_tournament));
  cup_tournament_valid = 0;
  cup_bracket_stage = 0;
  cup_bracket_page = 0;
  cup_match_active = 0;
  cup_match_result_received = 0;
  cup_champion_presentation_pending = 0;
  memset(&cup_draft, 0, sizeof(cup_draft));
  cup_bracket_editing = 0;
  cup_opening_rule_popup = 0;
  cup_bracket_slot_focus = 0;
  cup_bracket_swap_source = UINT32_MAX;
  cup_first_match_started = 0;
  cup_slots_saving = 0;
  cup_active_slot = UINT32_MAX;
  cup_save_pending = cup_shootout_winner = 0u;
  cup_player_count = 1;
  cup_team_count = 16;
  cup_select = 0;
  cup_com_level = 3;
  cup_home_away = 0;
  cup_third_place = 0;
  cup_game_time = 10;
  cup_extra_time = 1;
  cup_max_substitutions = 5;
  cup_injuries = 1;
  cup_ball_index = 0;
  cup_var = 1;
  cup_player_condition = 5;
  cup_general_open = 0;
  cup_general_focus = 0;
  cup_team_picker_active = 0;
  cup_team_picker_category = 0;
  cup_team_picker_phase = 1;
  cup_team_picker_focus = 0;
  cup_team_picker_scroll = 0;
  for (uint32_t index = 0; index < COMPETITION_MAX_PLAYER_SLOTS; index++) {
    cup_team_catalog_index[index] = 0;
    cup_team_selected[index] = 0;
  }
  competition_clear_status();
}

static void competition_reset_league_setup(void) {
  memset(&league_draft, 0, sizeof(league_draft));
  memset(&league_tournament, 0, sizeof(league_tournament));
  league_player_count = 1u;
  league_select = 0u;
  league_team_count = fl26_league_catalog[0].default_team_count;
  league_home_away = 0u;
  league_system = LEAGUE_SYSTEM_STANDINGS;
  league_tournament_valid = 0u;
  league_table_page = 0u;
  league_schedule_page = 0u;
  league_bracket_round = 0u;
  league_bracket_page = 0u;
  league_teams_editing = 0u;
  league_team_slot_focus = 0u;
  league_match_active = 0u;
  league_match_result_received = 0u;
  league_match_swapped = 0u;
  league_pending_fixture = 0u;
  league_pending_round = 0u;
  league_pending_index = 0u;
  league_slots_saving = 0u;
  league_active_slot = UINT32_MAX;
  league_save_pending = league_shootout_winner = 0u;
  league_tiebreak = LEAGUE_TIEBREAK_GOAL_DIFFERENCE;
  cup_general_open = 0u;
  cup_general_focus = 0u;
  cup_team_picker_active = 0u;
  cup_team_picker_category = 0u;
  cup_team_picker_phase = 1u;
  cup_team_picker_focus = 0u;
  cup_team_picker_scroll = 0u;
  cup_com_level = 3u;
  cup_game_time = 10u;
  cup_extra_time = 1u;
  cup_max_substitutions = 5u;
  cup_injuries = 1u;
  cup_ball_index = 0u;
  cup_var = 1u;
  cup_player_condition = 5u;
  competition_clear_status();
}

static int competition_cup_is_custom(void) {
  return cup_select == FL26_CUP_CUSTOM_INDEX;
}

static const Fl26LeagueCatalogEntry *competition_league_entry(void) {
  return &fl26_league_catalog[league_select < FL26_LEAGUE_CATALOG_COUNT
                                ? league_select : FL26_LEAGUE_CUSTOM_INDEX];
}

static int competition_league_is_custom(void) {
  return league_select == FL26_LEAGUE_CUSTOM_INDEX;
}

static const Fl26CupCatalogEntry *competition_cup_entry(void);

static int competition_picker_unrestricted(void) {
  if (mini_picker_kind) return 1;
  return frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB
      ? competition_league_is_custom() : competition_cup_is_custom();
}

static const uint32_t *competition_picker_pool(uint32_t *count) {
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB) {
    const Fl26LeagueCatalogEntry *league = competition_league_entry();
    *count = league->pool_count;
    return league->team_ids;
  }
  const Fl26CupCatalogEntry *cup = competition_cup_entry();
  *count = cup->pool_count;
  return cup->team_ids;
}

static const Fl26CupCatalogEntry *competition_cup_entry(void) {
  return &fl26_cup_catalog[cup_select < FL26_CUP_CATALOG_COUNT
                               ? cup_select : FL26_CUP_CUSTOM_INDEX];
}

static uint32_t competition_cup_effective_team_count(void) {
  return cup_team_count;
}

static uint32_t competition_cup_default_team_count(void) {
  if (competition_cup_is_custom()) return 8u;
  return cup_select == 5u ? 32u : 16u;
}

static int competition_cup_setting_visible(uint32_t row) {
  return row < 5u;
}

static int competition_cup_teams_complete(void) {
  return competition_draft_ready(&cup_draft);
}

static int competition_cup_opening_all_players_play(
    const CompetitionEntryDraft *draft) {
  if (!draft || !draft->team_count || !draft->player_count) return 0;
  uint32_t opening = 1u;
  while (opening * 2u < draft->team_count) opening *= 2u;
  uint32_t playing_owners = 0u;
  for (uint32_t fixture = 0; fixture < opening; fixture++) {
    const uint32_t home = competition_draft_fixture_slot(draft, fixture, 0u);
    const uint32_t away = competition_draft_fixture_slot(draft, fixture, 1u);
    if (home == UINT32_MAX || away == UINT32_MAX) {
      if ((home != UINT32_MAX && draft->owners[home]) ||
          (away != UINT32_MAX && draft->owners[away])) return 0;
      continue;
    }
    playing_owners += (draft->owners[home] != 0u) +
                      (draft->owners[away] != 0u);
  }
  return playing_owners == draft->player_count;
}

static void competition_set_state(CompetitionFrontendState state,
                                  uint32_t focus) {
  frontend_confirm_kind = COMPETITION_CONFIRM_NONE;
  mini_players_open = mini_players_pending = 0u;
  frontend_state = state;
  frontend_focus = focus;
  if (state == COMPETITION_FRONTEND_CUP_BRACKET) {
    cup_page = CUP_PAGE_HOME;
    cup_news_index = cup_tournament.champion ? 3u : cup_tournament.history_count ? 2u : 0u;
    cup_news_tick = cup_news_elapsed = 0u;
  }
  if (state == COMPETITION_FRONTEND_LEAGUE_HUB) {
    league_page = LEAGUE_PAGE_HOME;
    league_teams_editing = 0u;
    league_news_index = league_tournament.phase == LEAGUE_PHASE_COMPLETE ? 3u
        : league_tournament.first_match_started ? 2u : 0u;
    league_news_tick = league_news_elapsed = 0u;
    league_view_matchday = league_tournament.active_matchday < league_tournament.matchday_count
        ? league_tournament.active_matchday : league_tournament.matchday_count
        ? league_tournament.matchday_count - 1u : 0u;
  }
  if (state != COMPETITION_FRONTEND_CUP_BRACKET &&
      state != COMPETITION_FRONTEND_LEAGUE_HUB)
    cup_general_open = 0u;
  cup_opening_rule_popup = 0u;
  frontend_pending_action = COMPETITION_ACTION_NONE;
  competition_clear_status();
}

static uint32_t competition_item_count_for_state(void) {
  switch (frontend_state) {
    case COMPETITION_FRONTEND_MATCH_MODE:
      return 2u;
    case COMPETITION_FRONTEND_MINI_MODES:
      return PES_MINI_SOCCER_EXPERIMENT ? 3u : 0u;
    case COMPETITION_FRONTEND_MINI_COMPETITION:
      return 1u;
    case COMPETITION_FRONTEND_MINI_STORY:
      return mini_story_page == MINI_STORY_CREATE ? 7u :
          mini_story_page == MINI_STORY_QUESTS ? MINI_STORY_MAX_LEVEL :
          mini_story_page == MINI_STORY_HUB || mini_story_page == MINI_STORY_SLOTS ? 3u :
          mini_story_page == MINI_STORY_LANDING ? 2u : 1u;
    case COMPETITION_FRONTEND_MODES:
      return 3;
    case COMPETITION_FRONTEND_CUP_LANDING:
      return 2;
    case COMPETITION_FRONTEND_CUP_SLOTS:
      return COMPETITION_SAVE_SLOT_COUNT;
    case COMPETITION_FRONTEND_CUP_SETTINGS:
      /* Five Cup rule rows plus the floating Next action. Back is the
       * global B affordance, matching the Hub Settings page. */
      return 6;
    case COMPETITION_FRONTEND_CUP_TEAMS:
      /* Team rows plus the floating Next action; B backs out of the page. */
      return cup_player_count + 1u;
    case COMPETITION_FRONTEND_CUP_BRACKET:
      return 6u;
    case COMPETITION_FRONTEND_LEAGUE_LANDING:
      return 2u;
    case COMPETITION_FRONTEND_LEAGUE_SLOTS:
      return LEAGUE_SAVE_SLOTS;
    case COMPETITION_FRONTEND_LEAGUE_SETTINGS:
      return 6u;
    case COMPETITION_FRONTEND_LEAGUE_HUB:
      return 6u;
    case COMPETITION_FRONTEND_CUP_CHECKPOINT:
    case COMPETITION_FRONTEND_NOTICE:
      return 1;
    default:
      return 0;
  }
}

static int competition_team_is_allowed(uint32_t team_id) {
  if (mini_picker_kind) return manager_club_team_allowed(team_id);
  if (!exhibition_team_catalog_find(team_id))
    return 0;
  if (competition_picker_unrestricted())
    return 1;
  uint32_t count = 0u;
  const uint32_t *pool = competition_picker_pool(&count);
  for (uint32_t index = 0; index < count; index++)
    if (pool[index] == team_id)
      return 1;
  return 0;
}

static uint32_t competition_cup_picker_count(void) {
  if (cup_team_picker_phase == 1)
    return mini_picker_kind ? manager_club_category_count() : competition_picker_unrestricted()
        ? EXHIBITION_TEAM_CATEGORY_COUNT : 1u;
  if (cup_team_picker_phase == 2 && !competition_picker_unrestricted())
    {
      uint32_t count = 0u;
      competition_picker_pool(&count);
      return count;
    }
  if (cup_team_picker_phase == 2 &&
      cup_team_picker_category < EXHIBITION_TEAM_CATEGORY_COUNT)
    return exhibition_team_categories[cup_team_picker_category].team_count;
  return 0;
}

static void competition_cup_picker_center_scroll(void) {
  const uint32_t count = competition_cup_picker_count();
  if (count <= 5u || cup_team_picker_focus <= 2u) {
    cup_team_picker_scroll = 0;
  } else if (cup_team_picker_focus + 2u >= count) {
    cup_team_picker_scroll = count - 5u;
  } else {
    cup_team_picker_scroll = cup_team_picker_focus - 2u;
  }
}

static void competition_adjust_setting(int direction) {
  if (!direction) return;
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SETTINGS) {
    switch (frontend_focus) {
      case 0u:
        league_select = direction > 0
            ? (league_select + 1u) % FL26_LEAGUE_CATALOG_COUNT
            : league_select ? league_select - 1u
                            : FL26_LEAGUE_CATALOG_COUNT - 1u;
        league_team_count = competition_league_entry()->default_team_count;
        if (league_player_count > league_team_count)
          league_player_count = league_team_count;
        league_system = competition_league_is_custom()
            ? LEAGUE_SYSTEM_KNOCKOUT : LEAGUE_SYSTEM_STANDINGS;
        break;
      case 1u:
        if (direction > 0 && league_player_count <
                                 COMPETITION_MAX_PLAYER_SLOTS &&
            league_player_count < league_team_count)
          league_player_count++;
        else if (direction < 0 && league_player_count > 1u)
          league_player_count--;
        break;
      case 2u:
        if (!competition_league_is_custom()) break;
        if (direction > 0 && league_team_count < LEAGUE_MAX_TEAMS)
          league_team_count++;
        else if (direction < 0 && league_team_count > 2u)
          league_team_count--;
        if (league_player_count > league_team_count)
          league_player_count = league_team_count;
        break;
      case 3u: league_home_away = !league_home_away; break;
      case 4u: league_system = league_system == LEAGUE_SYSTEM_STANDINGS
          ? LEAGUE_SYSTEM_KNOCKOUT : LEAGUE_SYSTEM_STANDINGS; break;
      default: break;
    }
    competition_clear_status();
    return;
  }
  if (frontend_state != COMPETITION_FRONTEND_CUP_SETTINGS) return;
  switch (frontend_focus) {
    case 0:
      cup_select = direction > 0
          ? (cup_select + 1u) % FL26_CUP_CATALOG_COUNT
          : (cup_select + FL26_CUP_CATALOG_COUNT - 1u) %
                FL26_CUP_CATALOG_COUNT;
      cup_player_count = 1;
      cup_team_selected[0] = 0;
      cup_team_count = competition_cup_default_team_count();
      break;
    case 1:
      if (direction > 0) {
        if (cup_player_count < COMPETITION_MAX_PLAYER_SLOTS &&
            cup_player_count < competition_cup_effective_team_count()) {
          cup_team_selected[cup_player_count] = 0;
          cup_player_count++;
        }
      } else if (cup_player_count > 1) {
        cup_player_count--;
      }
      if (cup_player_count < 1)
        cup_player_count = 1;
      break;
    case 2:
      if (!competition_cup_is_custom() && cup_select >= 3u)
        break;
      if (!competition_cup_is_custom()) {
        const uint32_t maximum = competition_cup_entry()->bracket_limit;
        if (direction > 0)
          cup_team_count = cup_team_count >= maximum ? 8u
              : cup_team_count == 8u ? 16u : maximum;
        else
          cup_team_count = cup_team_count <= 8u ? maximum
              : cup_team_count == maximum ? 16u : 8u;
      } else if (direction > 0) {
        if (cup_team_count < 32)
          cup_team_count++;
      } else if (cup_team_count > 2) {
        cup_team_count--;
      }
      if (cup_player_count > cup_team_count)
        cup_player_count = cup_team_count;
      if (cup_team_count < 4u)
        cup_third_place = 0u;
      break;
    case 3:
      cup_home_away = !cup_home_away;
      break;
    case 4:
      if (competition_cup_effective_team_count() >= 4u)
        cup_third_place = !cup_third_place;
      break;
    default:
      break;
  }
  competition_clear_status();
}

static uint32_t competition_general_first_row(void) {
  const uint32_t players = frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB
      ? league_player_count : cup_player_count;
  const uint32_t teams = frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB
      ? league_team_count : competition_cup_effective_team_count();
  return players >= teams
      ? 1u : 0u;
}

static uint32_t competition_general_row(uint32_t visible_index) {
  uint32_t row = visible_index + competition_general_first_row();
  return row >= 3u ? row + 1u : row; /* Penalties are always ON in Cup. */
}

static void competition_adjust_general(int direction) {
  if (!direction) return;
  const uint32_t row = competition_general_row(cup_general_focus);
  switch (row) {
    case 0:
      cup_com_level = direction > 0 ? (cup_com_level + 1u) % 7u
                                    : (cup_com_level + 6u) % 7u;
      break;
    case 1:
      if (direction < 0)
        cup_game_time = cup_game_time <= 3u ? 10u
                            : cup_game_time <= 5u ? 3u : cup_game_time - 1u;
      else
        cup_game_time = cup_game_time >= 10u ? 3u
                            : cup_game_time < 5u ? 5u : cup_game_time + 1u;
      break;
    case 2: cup_extra_time = !cup_extra_time; break;
    case 4:
      cup_max_substitutions = direction > 0
          ? (cup_max_substitutions >= 5u ? 3u : cup_max_substitutions + 1u)
          : (cup_max_substitutions <= 3u ? 5u : cup_max_substitutions - 1u);
      break;
    case 5: cup_injuries = !cup_injuries; break;
    case 6:
      cup_ball_index = direction > 0 ? (cup_ball_index + 1u) % 10u
                                     : (cup_ball_index + 9u) % 10u;
      break;
    case 7: cup_var = !cup_var; break;
    case 8: cup_player_condition = cup_player_condition == 2u ? 5u : 2u; break;
    case 9:
      if (frontend_state != COMPETITION_FRONTEND_LEAGUE_HUB) break;
      if (league_tournament.first_match_started) {
        competition_set_status("TIE-BREAK LOCKED AFTER KICKOFF");
        break;
      }
      league_tiebreak = !league_tiebreak;
      league_tournament_set_tiebreak(&league_tournament, (LeagueTiebreak)league_tiebreak);
      break;
  }
}

static void competition_move_focus(int direction) {
  const uint32_t count = competition_item_count_for_state();
  if (!count || !direction)
    return;
  for (uint32_t attempt = 0; attempt < count; attempt++) {
    uint32_t candidate = direction == 1
                             ? (frontend_focus ? frontend_focus - 1u
                                                : count - 1u)
                             : (frontend_focus + 1u) % count;
    frontend_focus = candidate;
    if (frontend_state == COMPETITION_FRONTEND_CUP_SETTINGS &&
        candidate < 5u && !competition_cup_setting_visible(candidate))
      continue;
    return;
  }
}

static void competition_back(void) {
  if (cup_opening_rule_popup) {
    cup_opening_rule_popup = 0u;
    return;
  }
  if (cup_general_open) {
    cup_general_open = 0u;
    return;
  }
  switch (frontend_state) {
    case COMPETITION_FRONTEND_MATCH_MODE:
    case COMPETITION_FRONTEND_MODES:
      competition_frontend_close();
      return;
    case COMPETITION_FRONTEND_MINI_MODES:
      mini_picker_kind = cup_team_picker_active = 0u;
      competition_frontend_close();
      return;
    case COMPETITION_FRONTEND_MINI_COMPETITION:
      competition_set_state(COMPETITION_FRONTEND_MINI_MODES, 1u);
      return;
    case COMPETITION_FRONTEND_MINI_STORY:
      competition_set_state(COMPETITION_FRONTEND_MINI_MODES, 2u);
      return;
    case COMPETITION_FRONTEND_CUP_LANDING:
      competition_set_state(COMPETITION_FRONTEND_MODES, 0);
      return;
    case COMPETITION_FRONTEND_CUP_SLOTS:
      if (cup_slots_saving) {
        competition_set_state(COMPETITION_FRONTEND_CUP_BRACKET,
                              CUP_HUB_ACTION_SAVE);
        return;
      }
      competition_set_state(COMPETITION_FRONTEND_CUP_LANDING, 0);
      return;
    case COMPETITION_FRONTEND_CUP_SETTINGS:
      competition_set_state(COMPETITION_FRONTEND_CUP_LANDING, 0);
      return;
    case COMPETITION_FRONTEND_LEAGUE_LANDING:
      competition_set_state(COMPETITION_FRONTEND_MODES, 1u);
      return;
    case COMPETITION_FRONTEND_LEAGUE_SLOTS:
      if (league_slots_saving) {
        competition_set_state(COMPETITION_FRONTEND_LEAGUE_HUB, 3u);
        return;
      }
      competition_set_state(COMPETITION_FRONTEND_LEAGUE_LANDING, 0u);
      return;
    case COMPETITION_FRONTEND_LEAGUE_SETTINGS:
      competition_set_state(COMPETITION_FRONTEND_LEAGUE_LANDING, 0u);
      return;
    case COMPETITION_FRONTEND_LEAGUE_HUB:
      if (league_page != LEAGUE_PAGE_HOME) {
        league_teams_editing = 0u;
        frontend_focus = league_page == LEAGUE_PAGE_TEAMS ? 0u
            : league_page == LEAGUE_PAGE_TABLE || league_page == LEAGUE_PAGE_BRACKET ? 4u : 5u;
        league_page = LEAGUE_PAGE_HOME;
        competition_clear_status();
        return;
      }
      competition_request_confirmation(COMPETITION_CONFIRM_LEAVE_LEAGUE, 0u);
      return;
    case COMPETITION_FRONTEND_CUP_TEAMS:
      if (cup_team_picker_active) {
        cup_team_picker_active = 0;
        competition_clear_status();
        return;
      }
      competition_set_state(COMPETITION_FRONTEND_CUP_SETTINGS, 0);
      return;
    case COMPETITION_FRONTEND_CUP_BRACKET:
      if (cup_bracket_editing) {
        if (cup_bracket_swap_source != UINT32_MAX) {
          cup_bracket_swap_source = UINT32_MAX;
          competition_clear_status();
          return;
        }
        cup_bracket_editing = 0;
        frontend_focus = CUP_HUB_ACTION_TEAMS;
        cup_page = CUP_PAGE_HOME;
        return;
      }
      if (cup_page != CUP_PAGE_HOME) {
        competition_clear_status();
        frontend_focus = cup_page == CUP_PAGE_BRACKET ? CUP_HUB_ACTION_BRACKET : CUP_HUB_ACTION_NEWS;
        cup_page = CUP_PAGE_HOME;
        return;
      }
      competition_request_confirmation(COMPETITION_CONFIRM_LEAVE_CUP, 0u);
      return;
    case COMPETITION_FRONTEND_CUP_CHECKPOINT:
      competition_set_state(COMPETITION_FRONTEND_CUP_BRACKET, 0);
      return;
    case COMPETITION_FRONTEND_NOTICE:
      competition_set_state(COMPETITION_FRONTEND_MODES, 0);
      return;
    default:
      competition_frontend_close();
      return;
  }
}

static void competition_sync_human_teams(void) {
  memset(cup_team_catalog_index, 0, sizeof(cup_team_catalog_index));
  memset(cup_team_selected, 0, sizeof(cup_team_selected));
  for (uint32_t slot = 0; slot < cup_draft.team_count; slot++) {
    const uint32_t owner = cup_draft.owners[slot];
    if (!owner || owner > COMPETITION_MAX_PLAYER_SLOTS) continue;
    cup_team_catalog_index[owner - 1u] = cup_draft.teams[slot];
    cup_team_selected[owner - 1u] = cup_draft.teams[slot] != 0u;
  }
}

static void competition_rebuild_cup_bracket(void) {
  const uint32_t target = cup_draft.team_count;
  cup_tournament_valid = 0;
  memset(&cup_tournament, 0, sizeof(cup_tournament));
  if (!target) return;
  uint32_t bracket_size = 2u;
  while (bracket_size < target) bracket_size <<= 1u;
  const uint32_t opening = bracket_size / 2u;
  cup_tournament.team_count = target;
  cup_tournament.bracket_size = bracket_size;
  cup_tournament.human_count = cup_draft.player_count;
  cup_tournament.seed = cup_draft.seed;
  for (uint32_t n = bracket_size; n > 1u; n >>= 1u)
    cup_tournament.round_count++;
  for (uint32_t fixture = 0; fixture < opening; fixture++) {
    CupFixture *entry = &cup_tournament.fixtures[0][fixture];
    const uint32_t home_slot = competition_draft_fixture_slot(
        &cup_draft, fixture, 0u);
    const uint32_t away_slot = competition_draft_fixture_slot(
        &cup_draft, fixture, 1u);
    entry->home = home_slot < target ? cup_draft.teams[home_slot] : 0u;
    entry->away = away_slot < target ? cup_draft.teams[away_slot] : 0u;
    if (away_slot == UINT32_MAX) {
      entry->winner = entry->home;
      entry->complete = 1u;
    }
  }
  if (competition_draft_ready(&cup_draft)) {
    uint32_t participants[CUP_MAX_TEAMS] = {0};
    uint32_t humans[COMPETITION_MAX_PLAYER_SLOTS] = {0};
    for (uint32_t fixture = 0; fixture < opening; fixture++) {
      const uint32_t home_slot = competition_draft_fixture_slot(
          &cup_draft, fixture, 0u);
      const uint32_t away_slot = competition_draft_fixture_slot(
          &cup_draft, fixture, 1u);
      participants[fixture] = cup_draft.teams[home_slot];
      if (away_slot != UINT32_MAX)
        participants[opening + fixture] = cup_draft.teams[away_slot];
    }
    competition_sync_human_teams();
    for (uint32_t i = 0; i < cup_player_count; i++)
      humans[i] = cup_team_catalog_index[i];
    cup_tournament_valid = cup_tournament_init(
        &cup_tournament, participants, target, humans, cup_player_count,
        cup_draft.seed);
    if (cup_tournament_valid)
      cup_tournament_set_rules(&cup_tournament, cup_home_away,
                               cup_third_place);
  } else {
    competition_sync_human_teams();
  }
  if (!cup_tournament_valid)
    cup_tournament_set_rules(&cup_tournament, cup_home_away,
                             cup_third_place);
  cup_tournament_set_final_two_legs(&cup_tournament, cup_home_away);
  competition_bracket_view_active();
}

static void competition_open_bracket(void) {
  const uint32_t target = competition_cup_effective_team_count();
  CompetitionEntryDraft candidate;
  if (!competition_draft_init(&candidate, target, cup_player_count,
                               competition_new_seed(0x26f00d21u ^ target ^ (cup_select << 16)))) {
    competition_set_status("CUP BRACKET COULD NOT BE CREATED");
    return;
  }
  if (!competition_cup_opening_all_players_play(&candidate)) {
    competition_set_status("NO PLAYER BYES IN ROUND 1: CHANGE TEAMS OR PLAYERS");
    return;
  }
  cup_draft = candidate;
  competition_rebuild_cup_bracket();
  cup_bracket_editing = 0;
  cup_opening_rule_popup = 0;
  cup_bracket_slot_focus = 0;
  cup_bracket_swap_source = UINT32_MAX;
  cup_first_match_started = 0;
  cup_champion_presentation_pending = 0;
  competition_set_state(COMPETITION_FRONTEND_CUP_BRACKET, 0);
}

static int competition_cup_save_valid(const CupSaveState *save) {
  return save && save->cup_select < FL26_CUP_CATALOG_COUNT &&
      save->team_count >= 2u && save->team_count <= CUP_MAX_TEAMS &&
      save->player_count >= 1u &&
      save->player_count <= COMPETITION_MAX_PLAYER_SLOTS &&
      save->player_count <= save->team_count && save->com_level <= 6u &&
      save->game_time >= 3u && save->game_time <= 10u &&
      save->max_substitutions >= 3u &&
      save->max_substitutions <= 5u &&
      save->home_away <= 1u && save->third_place <= 1u &&
      save->injuries <= 1u && save->ball_index < 10u &&
      save->var_enabled <= 1u &&
      save->tournament.home_away == save->home_away &&
      save->tournament.third_place_enabled ==
          (save->third_place && save->team_count >= 4u) &&
      save->draft.team_count == save->team_count &&
      save->draft.player_count == save->player_count &&
      save->tournament.team_count == save->team_count &&
      save->tournament.bracket_size >= 2u &&
      save->tournament.bracket_size <= CUP_MAX_TEAMS &&
      (!save->tournament_valid || competition_draft_ready(&save->draft));
}

static const char *competition_round_progress(uint32_t rounds,
                                               uint32_t active) {
  const uint32_t remaining = rounds > active ? rounds - active : 0u;
  switch (remaining) {
    case 1u: return "FINAL";
    case 2u: return "SEMI FINAL";
    case 3u: return "QUARTER FINAL";
    case 4u: return "ROUND OF 16";
    case 5u: return "ROUND OF 32";
    default: return "CUP";
  }
}

static void competition_describe_cup_slot(uint32_t slot,
                                           const CupSaveState *save) {
  snprintf(cup_slot_competition[slot], sizeof(cup_slot_competition[slot]),
           "%s", fl26_cup_catalog[save->cup_select].name);
  snprintf(cup_slot_progress[slot], sizeof(cup_slot_progress[slot]), "%s",
           save->tournament.champion ? "CHAMPION" :
           !save->tournament_valid ? "TEAM SETUP" :
           competition_round_progress(save->tournament.round_count,
                                      save->tournament.active_round));
}

static void competition_scan_cup_saves(void) {
  CupSaveState save;
  for (uint32_t slot = 0; slot < COMPETITION_SAVE_SLOT_COUNT; slot++) {
    cup_slot_occupied[slot] = cup_save_slot_exists(slot);
    cup_slot_valid[slot] = cup_save_read(slot, &save) &&
                           competition_cup_save_valid(&save);
    cup_slot_completed[slot] = cup_slot_valid[slot] &&
                               save.tournament.champion != 0u;
    cup_slot_competition[slot][0] = '\0';
    cup_slot_progress[slot][0] = '\0';
    if (cup_slot_valid[slot]) competition_describe_cup_slot(slot, &save);
  }
}

static int competition_load_cup_slot(uint32_t slot) {
  CupSaveState save;
  if (!cup_save_read(slot, &save) || !competition_cup_save_valid(&save))
    return 0;
  cup_select = save.cup_select;
  cup_player_count = save.player_count;
  cup_team_count = save.team_count;
  cup_com_level = save.com_level;
  cup_home_away = save.home_away;
  cup_third_place = save.third_place;
  cup_game_time = save.game_time;
  cup_extra_time = save.extra_time;
  cup_max_substitutions = save.max_substitutions;
  cup_injuries = save.injuries;
  cup_ball_index = save.ball_index;
  cup_var = save.var_enabled;
  cup_player_condition = save.player_condition;
  cup_draft = save.draft;
  cup_tournament = save.tournament;
  cup_tournament_valid = save.tournament_valid;
  cup_first_match_started = save.first_match_started;
  cup_active_slot = slot;
  cup_save_pending = 0u;
  cup_bracket_editing = 0;
  cup_opening_rule_popup = 0;
  cup_bracket_slot_focus = 0;
  cup_bracket_swap_source = UINT32_MAX;
  cup_team_picker_active = 0;
  cup_match_active = 0;
  cup_champion_presentation_pending = 0;
  competition_sync_human_teams();
  competition_bracket_view_active();
  competition_set_state(COMPETITION_FRONTEND_CUP_BRACKET,
                        CUP_HUB_ACTION_TEAMS);
  return 1;
}

static int competition_save_cup_slot(uint32_t slot) {
  if (slot >= COMPETITION_SAVE_SLOT_COUNT || !cup_draft.team_count)
    return 0;
  CupSaveState save;
  memset(&save, 0, sizeof(save));
  save.cup_select = cup_select;
  save.player_count = cup_player_count;
  save.team_count = cup_team_count;
  save.com_level = cup_com_level;
  save.home_away = cup_home_away;
  save.third_place = cup_third_place;
  save.game_time = cup_game_time;
  save.extra_time = cup_extra_time;
  save.max_substitutions = cup_max_substitutions;
  save.injuries = cup_injuries;
  save.ball_index = cup_ball_index;
  save.var_enabled = cup_var;
  save.player_condition = cup_player_condition;
  save.tournament_valid = cup_tournament_valid;
  save.first_match_started = cup_first_match_started;
  save.draft = cup_draft;
  save.tournament = cup_tournament;
  if (!cup_save_write(slot, &save)) { cup_save_pending = 1u; return 0; }
  cup_save_pending = 0u;
  cup_active_slot = slot;
  cup_slot_valid[slot] = 1;
  cup_slot_completed[slot] = cup_tournament.champion != 0u;
  competition_describe_cup_slot(slot, &save);
  return 1;
}

static int competition_random_fill_cup(void) {
  uint32_t pool[COMPETITION_DRAFT_MAX_POOL];
  uint32_t count = 0;
  if (competition_cup_is_custom()) {
    for (uint32_t i = 0; i < EXHIBITION_TEAM_CATALOG_COUNT &&
                         count < COMPETITION_DRAFT_MAX_POOL; i++)
      pool[count++] = exhibition_team_catalog[i].team_id;
  } else {
    const Fl26CupCatalogEntry *cup = competition_cup_entry();
    for (uint32_t i = 0; i < cup->pool_count &&
                         count < COMPETITION_DRAFT_MAX_POOL; i++)
      pool[count++] = cup->team_ids[i];
  }
  if (!competition_draft_random_fill(&cup_draft, pool, count)) return 0;
  competition_rebuild_cup_bracket();
  return 1;
}

static void competition_rebuild_league(void) {
  league_tournament_valid = 0u;
  memset(&league_tournament, 0, sizeof(league_tournament));
  if (!competition_draft_ready(&league_draft)) return;
  uint32_t humans[COMPETITION_MAX_PLAYER_SLOTS] = {0};
  uint32_t human_count = 0u;
  for (uint32_t slot = 0; slot < league_draft.team_count; slot++)
    if (league_draft.owners[slot] &&
        human_count < COMPETITION_MAX_PLAYER_SLOTS)
      humans[human_count++] = league_draft.teams[slot];
  league_tournament_valid = league_tournament_init(
      &league_tournament, league_draft.teams, league_draft.team_count,
      humans, human_count, league_home_away,
      league_draft.seed);
  if (league_tournament_valid)
    league_tournament_set_system(&league_tournament,
        (LeagueSystem)league_system);
  league_tournament_set_tiebreak(&league_tournament, (LeagueTiebreak)league_tiebreak);
}

static void competition_open_league_hub(void) {
  if ((league_team_count & 1u) && league_player_count == league_team_count) {
    competition_set_status("NO PLAYER BYES ON DAY 1: USE EVEN TEAMS OR FEWER PLAYERS");
    return;
  }
  if (!competition_draft_init(&league_draft, league_team_count,
                               league_player_count,
                               competition_new_seed(0x26f04c45u ^ competition_league_entry()->competition_id ^
                                   league_team_count ^
                                   (league_home_away << 16)))) {
    competition_set_status("LEAGUE TABLE COULD NOT BE CREATED");
    return;
  }
  competition_rebuild_league();
  league_table_page = 0u;
  league_schedule_page = 0u;
  league_bracket_round = 0u;
  league_bracket_page = 0u;
  league_teams_editing = 0u;
  league_team_slot_focus = 0u;
  competition_set_state(COMPETITION_FRONTEND_LEAGUE_HUB, 0u);
}

static int competition_random_fill_league(void) {
  uint32_t pool[COMPETITION_DRAFT_MAX_POOL];
  uint32_t count = 0u;
  if (competition_league_is_custom()) {
    for (uint32_t i = 0; i < EXHIBITION_TEAM_CATALOG_COUNT &&
                         count < COMPETITION_DRAFT_MAX_POOL; i++)
      pool[count++] = exhibition_team_catalog[i].team_id;
  } else {
    const Fl26LeagueCatalogEntry *league = competition_league_entry();
    for (uint32_t i = 0; i < league->pool_count &&
                         count < COMPETITION_DRAFT_MAX_POOL; i++)
      pool[count++] = league->team_ids[i];
  }
  if (!competition_draft_random_fill(&league_draft, pool, count)) return 0;
  competition_rebuild_league();
  return 1;
}

static int competition_league_save_valid(const LeagueSaveState *save) {
  uint32_t saved_league = FL26_LEAGUE_CATALOG_COUNT;
  if (save) {
    for (uint32_t i = 0u; i < FL26_LEAGUE_CATALOG_COUNT; i++)
      if (fl26_league_catalog[i].competition_id == save->league_competition_id) {
        saved_league = i;
        break;
      }
  }
  /* Retired presets are hidden from new setup, but existing seasons retain
   * their fixtures and can continue under the unrestricted custom label. */
  const int legacy_removed = save &&
      (save->league_competition_id == 22u ||
       save->league_competition_id == 23u ||
       save->league_competition_id == 128u ||
       save->league_competition_id == 137u ||
       save->league_competition_id == 69u);
  if (!save || save->team_count < 2u ||
      save->team_count > LEAGUE_MAX_TEAMS ||
      (saved_league == FL26_LEAGUE_CATALOG_COUNT && !legacy_removed) ||
      save->league_system > LEAGUE_SYSTEM_STANDINGS ||
      save->player_count < 1u ||
      save->player_count > COMPETITION_MAX_PLAYER_SLOTS ||
      save->player_count > save->team_count ||
      save->com_level > 6u || save->home_away > 1u ||
      save->game_time < 3u || save->game_time > 10u ||
      save->max_substitutions < 3u ||
      save->max_substitutions > 5u || save->injuries > 1u ||
      save->ball_index >= 10u || save->var_enabled > 1u ||
      save->tournament_valid > 1u ||
      save->tournament.reserved[1] > LEAGUE_TIEBREAK_HEAD_TO_HEAD ||
      save->draft.team_count != save->team_count ||
      save->draft.player_count != save->player_count)
    return 0;
  if (!save->tournament_valid)
    return !save->tournament.first_match_started;
  return competition_draft_ready(&save->draft) &&
      save->tournament.team_count == save->team_count &&
      save->tournament.home_away == save->home_away &&
      save->tournament.phase <= LEAGUE_PHASE_COMPLETE &&
      save->tournament.matchday_count >= 1u &&
      save->tournament.matchday_count <= LEAGUE_MAX_MATCHDAYS &&
      save->tournament.fixture_count <= LEAGUE_MAX_FIXTURES &&
      save->tournament.active_matchday <=
          save->tournament.matchday_count;
}

static const char *competition_saved_league_name(uint32_t competition_id) {
  for (uint32_t i = 0u; i < FL26_LEAGUE_CATALOG_COUNT; i++)
    if (fl26_league_catalog[i].competition_id == competition_id)
      return fl26_league_catalog[i].name;
  /* Retired presets are absent from New, but existing saves retain identity. */
  switch (competition_id) {
    case 22u: return "ARGENTINA LEAGUE";
    case 23u: return "CHILEAN LEAGUE";
    case 128u: return "DANISH SUPERLIGA";
    case 137u: return "SCOTTISH PREMIERSHIP";
    case 69u: return "SERIE B";
    default: return "LEGACY LEAGUE";
  }
}

static void competition_describe_league_slot(uint32_t slot,
                                              const LeagueSaveState *save) {
  snprintf(league_slot_competition[slot],
           sizeof(league_slot_competition[slot]), "%s",
           competition_saved_league_name(save->league_competition_id));
  if (!save->tournament_valid) {
    snprintf(league_slot_progress[slot], sizeof(league_slot_progress[slot]),
             "TEAM SETUP");
  } else if (save->tournament.phase == LEAGUE_PHASE_COMPLETE) {
    snprintf(league_slot_progress[slot], sizeof(league_slot_progress[slot]),
             "CHAMPION");
  } else if (save->tournament.phase == LEAGUE_PHASE_KNOCKOUT) {
    snprintf(league_slot_progress[slot], sizeof(league_slot_progress[slot]),
             "KO %s", competition_round_progress(
                 save->tournament.knockout.round_count,
                 save->tournament.knockout.active_round));
  } else {
    const uint32_t day = save->tournament.active_matchday <
            save->tournament.matchday_count
        ? save->tournament.active_matchday + 1u
        : save->tournament.matchday_count;
    snprintf(league_slot_progress[slot], sizeof(league_slot_progress[slot]),
             "MATCHDAY %u OF %u", day, save->tournament.matchday_count);
  }
}

static void competition_scan_league_saves(void) {
  static LeagueSaveState save;
  for (uint32_t slot = 0; slot < LEAGUE_SAVE_SLOTS; slot++) {
    league_slot_occupied[slot] = league_save_slot_exists(slot);
    league_slot_valid[slot] = league_save_read(slot, &save) &&
        competition_league_save_valid(&save);
    league_slot_completed[slot] = league_slot_valid[slot] &&
        save.tournament.phase == LEAGUE_PHASE_COMPLETE;
    league_slot_competition[slot][0] = '\0';
    league_slot_progress[slot][0] = '\0';
    if (league_slot_valid[slot]) competition_describe_league_slot(slot, &save);
  }
}

static int competition_save_league_slot(uint32_t slot) {
  if (slot >= LEAGUE_SAVE_SLOTS || !league_draft.team_count) return 0;
  static LeagueSaveState save;
  memset(&save, 0, sizeof(save));
  save.player_count = league_player_count;
  save.team_count = league_team_count;
  save.com_level = cup_com_level;
  save.home_away = league_home_away;
  save.league_competition_id = competition_league_entry()->competition_id;
  save.league_system = league_system;
  save.game_time = cup_game_time;
  save.extra_time = cup_extra_time;
  save.max_substitutions = cup_max_substitutions;
  save.injuries = cup_injuries;
  save.ball_index = cup_ball_index;
  save.var_enabled = cup_var;
  save.player_condition = cup_player_condition;
  save.tournament_valid = league_tournament_valid;
  save.draft = league_draft;
  save.tournament = league_tournament;
  if (!league_save_write(slot, &save)) { league_save_pending = 1u; return 0; }
  league_save_pending = 0u;
  league_active_slot = slot;
  league_slot_valid[slot] = 1u;
  league_slot_completed[slot] =
      league_tournament.phase == LEAGUE_PHASE_COMPLETE;
  competition_describe_league_slot(slot, &save);
  return 1;
}

static int competition_load_league_slot(uint32_t slot) {
  static LeagueSaveState save;
  if (!league_save_read(slot, &save) ||
      !competition_league_save_valid(&save)) return 0;
  league_player_count = save.player_count;
  league_team_count = save.team_count;
  league_home_away = save.home_away;
  league_system = save.league_system;
  league_select = FL26_LEAGUE_CUSTOM_INDEX;
  for (uint32_t i = 0u; i < FL26_LEAGUE_CATALOG_COUNT; i++)
    if (fl26_league_catalog[i].competition_id == save.league_competition_id) {
      league_select = i;
      break;
    }
  cup_com_level = save.com_level;
  cup_game_time = save.game_time;
  cup_extra_time = save.extra_time;
  cup_max_substitutions = save.max_substitutions;
  cup_injuries = save.injuries;
  cup_ball_index = save.ball_index;
  cup_var = save.var_enabled;
  cup_player_condition = save.player_condition;
  league_tournament_valid = save.tournament_valid;
  league_draft = save.draft;
  league_tournament = save.tournament;
  league_tiebreak = league_tournament.reserved[1];
  league_save_pending = 0u;
  league_active_slot = slot;
  league_teams_editing = 0u;
  league_table_page = 0u;
  league_schedule_page = 0u;
  league_bracket_round = league_tournament.knockout.active_round;
  league_bracket_page = 0u;
  cup_team_picker_active = 0u;
  competition_set_state(COMPETITION_FRONTEND_LEAGUE_HUB,
                         2u);
  return 1;
}

static void competition_open_cup_team_picker(void) {
  if (cup_first_match_started || !cup_bracket_editing) return;
  cup_bracket_swap_source = UINT32_MAX;
  cup_team_picker_active = 1;
  cup_team_picker_category = competition_cup_is_custom()
      ? 0u : competition_cup_entry()->category_index;
  /* Predefined cups go straight to their eligible league's team list. */
  cup_team_picker_phase = competition_cup_is_custom() ? 1u : 2u;
  cup_team_picker_focus = 0;
  cup_team_picker_scroll = 0;
  competition_clear_status();
}

static void competition_focus_cup_slot(uint32_t slot) {
  if (slot >= cup_draft.team_count) return;
  cup_bracket_slot_focus = slot;
  uint32_t fixture = 0;
  if (competition_draft_slot_fixture(&cup_draft, slot, &fixture, NULL)) {
    cup_bracket_stage = 0u;
    cup_bracket_page = competition_bracket_stage_pages(0u) > 1u
        ? fixture / 2u : 0u;
  }
}

static void competition_confirm(void) {
  switch (frontend_state) {
    case COMPETITION_FRONTEND_MATCH_MODE:
      frontend_pending_action = frontend_focus == 0
                                    ? COMPETITION_ACTION_EXHIBITION
                                    : COMPETITION_ACTION_TWO_PLAYER;
      /* Keep the action latched until ue4_hooks consumes it, but leave the
       * Match submenu alive while the synchronous controller applet opens.
       * The bridge closes this page only after the native selector is ready;
       * this prevents a one-frame flash back to the four-tile host menu. */
      frontend_closing = 0;
      frontend_controller_gate_request = 0;
      competition_clear_status();
      return;
    case COMPETITION_FRONTEND_MINI_MODES:
      if (frontend_focus == 0u) {
        mini_players_open = 1u;
        mini_player_count = 1u;
        mini_players_pending = 0u;
      } else if (frontend_focus == 2u) {
        competition_story_open(0);
        return;
      } else if (mini_competition.valid || mini_competition_load(&mini_competition)) {
        competition_set_state(COMPETITION_FRONTEND_MINI_COMPETITION, 0u);
      } else {
        competition_mini_open_picker(1u);
      }
      competition_clear_status();
      return;
    case COMPETITION_FRONTEND_MINI_COMPETITION:
      if (mini_soccer_competition_complete(&mini_competition)) {
        competition_set_state(COMPETITION_FRONTEND_MINI_MODES, 1u);
        competition_mini_open_picker(1u);
      } else frontend_pending_action = COMPETITION_ACTION_MINI_COMPETITION;
      return;
    case COMPETITION_FRONTEND_MODES:
      if (frontend_focus == 0) {
        competition_reset_cup_setup();
        competition_scan_cup_saves();
        competition_set_state(COMPETITION_FRONTEND_CUP_LANDING, 0);
      } else if (frontend_focus == 1u) {
        competition_reset_league_setup();
        competition_scan_league_saves();
        competition_set_state(COMPETITION_FRONTEND_LEAGUE_LANDING, 0u);
      } else {
        ml_frontend_open();
        competition_set_state(COMPETITION_FRONTEND_MASTER_LEAGUE, 0u);
      }
      return;
    case COMPETITION_FRONTEND_LEAGUE_LANDING:
      if (frontend_focus == 0u) {
        competition_reset_league_setup();
        competition_set_state(COMPETITION_FRONTEND_LEAGUE_SETTINGS, 0u);
      } else if (frontend_focus == 1u) {
        league_slots_saving = 0u;
        competition_scan_league_saves();
        competition_set_state(COMPETITION_FRONTEND_LEAGUE_SLOTS, 0u);
      }
      return;
    case COMPETITION_FRONTEND_LEAGUE_SLOTS:
      if (frontend_focus < LEAGUE_SAVE_SLOTS) {
        if (league_slots_saving) {
          const uint32_t slot = frontend_focus;
          if (league_save_slot_exists(slot)) {
            competition_request_confirmation(COMPETITION_CONFIRM_SAVE_LEAGUE, slot);
            return;
          }
          competition_set_state(COMPETITION_FRONTEND_LEAGUE_HUB, 3u);
          competition_set_status(competition_save_league_slot(slot)
              ? "LEAGUE SAVED" : "LEAGUE SAVE FAILED");
        } else if (league_slot_valid[frontend_focus]) {
          if (!competition_load_league_slot(frontend_focus))
            competition_set_status("SAVE SLOT CORRUPT");
        } else {
          competition_set_status("EMPTY SLOT");
        }
      }
      return;
    case COMPETITION_FRONTEND_LEAGUE_SETTINGS:
      if (frontend_focus == 5u)
        competition_open_league_hub();
      else
        competition_adjust_setting(1);
      return;
    case COMPETITION_FRONTEND_LEAGUE_HUB:
      if (frontend_focus == 0u) {
        league_page = LEAGUE_PAGE_TEAMS;
        league_teams_editing = !league_tournament.first_match_started;
        league_team_slot_focus = 0u;
        return;
      }
      if (frontend_focus == 4u) {
        league_page = LEAGUE_PAGE_TABLE;
        return;
      }
      if (frontend_focus == 5u) {
        league_page = LEAGUE_PAGE_MATCHES;
        league_schedule_page = 0u;
        return;
      }
      if (frontend_focus == 1u) {
        cup_general_open = 1u;
        cup_general_focus = 0u;
        return;
      }
      if (frontend_focus == 3u) {
        league_slots_saving = 1u;
        competition_scan_league_saves();
        competition_set_state(COMPETITION_FRONTEND_LEAGUE_SLOTS,
                              league_active_slot < LEAGUE_SAVE_SLOTS
                                  ? league_active_slot : 0u);
        return;
      }
      if (frontend_focus != 2u || !league_tournament_valid) {
        competition_set_status("ASSIGN ALL LEAGUE TEAMS FIRST");
        return;
      }
      if (league_tournament.phase == LEAGUE_PHASE_COMPLETE) {
        league_page = league_tournament.knockout.round_count ? LEAGUE_PAGE_BRACKET : LEAGUE_PAGE_TABLE;
        league_bracket_round = league_tournament.knockout.round_count
            ? league_tournament.knockout.round_count - 1u : 0u;
        league_bracket_page = 0u;
        return;
      }
      if (league_save_pending) {
        competition_set_status("SAVE FAILED - OPEN SAVE TO RETRY BEFORE NEXT MATCH");
        return;
      }
      if ((pes_controller_native_hid_connected_mask() &
           (league_player_count > 1u ? 3u : 1u)) !=
          (league_player_count > 1u ? 3u : 1u)) {
        frontend_controller_gate_request = 1u;
        competition_set_status("WAITING FOR CONTROLLERS");
        return;
      }
      league_tournament_advance(&league_tournament);
      league_bracket_round = league_tournament.knockout.active_round;
      league_bracket_page = 0u;
      if (league_tournament.phase == LEAGUE_PHASE_COMPLETE) {
        frontend_focus = 2u;
        league_news_index = 3u;
        league_news_elapsed = 0u;
        competition_set_status("LEAGUE COMPLETE");
        if (league_active_slot < LEAGUE_SAVE_SLOTS)
          competition_save_league_slot(league_active_slot);
        return;
      }
      if (!league_tournament_next_human(
              &league_tournament, &league_pending_fixture,
              &league_pending_round, &league_pending_index)) {
        competition_set_status("NO PLAYABLE FIXTURE");
        return;
      }
      frontend_pending_action = COMPETITION_ACTION_LEAGUE_FIXTURE;
      return;
    case COMPETITION_FRONTEND_CUP_LANDING:
      if (frontend_focus == 0) {
        competition_reset_cup_setup();
        competition_set_state(COMPETITION_FRONTEND_CUP_SETTINGS, 0);
      } else if (frontend_focus == 1) {
        cup_slots_saving = 0;
        competition_scan_cup_saves();
        competition_set_state(COMPETITION_FRONTEND_CUP_SLOTS, 0);
      }
      return;
    case COMPETITION_FRONTEND_CUP_SLOTS:
      if (frontend_focus < COMPETITION_SAVE_SLOT_COUNT) {
        if (cup_slots_saving) {
          const uint32_t slot = frontend_focus;
          if (cup_save_slot_exists(slot)) {
            competition_request_confirmation(COMPETITION_CONFIRM_SAVE_CUP, slot);
            return;
          }
          competition_set_state(COMPETITION_FRONTEND_CUP_BRACKET,
                                CUP_HUB_ACTION_SAVE);
          if (competition_save_cup_slot(slot))
            competition_set_status("CUP SAVED");
          else
            competition_set_status("CUP SAVE FAILED");
        } else if (cup_slot_valid[frontend_focus]) {
          if (!competition_load_cup_slot(frontend_focus))
            competition_set_status("SAVE SLOT CORRUPT");
        } else {
          competition_set_status("EMPTY SLOT");
        }
      }
      return;
    case COMPETITION_FRONTEND_CUP_SETTINGS:
      if (frontend_focus == 5u) {
        competition_open_bracket();
      } else {
        competition_adjust_setting(1);
      }
      return;
    case COMPETITION_FRONTEND_CUP_TEAMS:
      if (cup_team_picker_active) {
        competition_frontend_cup_team_picker_result(
            competition_frontend_cup_picker_focused_team());
        return;
      }
      if (frontend_focus < cup_player_count) {
        cup_team_picker_phase = 1;
        cup_team_picker_category = 0;
        cup_team_picker_focus = 0;
        cup_team_picker_scroll = 0;
        cup_team_picker_active = 1;
        return;
      }
      if (frontend_focus == cup_player_count) {
        if (competition_cup_teams_complete())
          competition_open_bracket();
        else
          competition_set_status("SELECT ALL PLAYER TEAMS");
      }
      return;
    case COMPETITION_FRONTEND_CUP_BRACKET:
      if (frontend_focus == CUP_HUB_ACTION_BRACKET || frontend_focus == CUP_HUB_ACTION_NEWS) {
        cup_page = frontend_focus == CUP_HUB_ACTION_BRACKET ? CUP_PAGE_BRACKET : CUP_PAGE_MATCHES;
        competition_bracket_view_active();
        return;
      }
      if (cup_tournament.champion && frontend_focus == CUP_HUB_ACTION_NEXT) {
        competition_request_confirmation(COMPETITION_CONFIRM_LEAVE_CUP, 0u);
        return;
      }
      if (frontend_focus == CUP_HUB_ACTION_TEAMS) {
        if (cup_first_match_started || cup_tournament.champion) return;
        cup_bracket_editing = 1;
        cup_page = CUP_PAGE_TEAMS;
        cup_bracket_swap_source = UINT32_MAX;
        competition_focus_cup_slot(0u);
        return;
      }
      if (frontend_focus == CUP_HUB_ACTION_GENERAL) {
        cup_general_open = 1u;
        cup_general_focus = 0u;
        return;
      }
      if (frontend_focus == CUP_HUB_ACTION_SAVE) {
        cup_slots_saving = 1;
        competition_scan_cup_saves();
        competition_set_state(COMPETITION_FRONTEND_CUP_SLOTS,
                              cup_active_slot < COMPETITION_SAVE_SLOT_COUNT
                                  ? cup_active_slot : 0u);
        return;
      }
      if (frontend_focus != CUP_HUB_ACTION_NEXT ||
          !cup_tournament_valid || cup_tournament.champion) {
        competition_set_status("ASSIGN ALL BRACKET TEAMS FIRST");
        return;
      }
      if (!cup_first_match_started &&
          !competition_cup_opening_all_players_play(&cup_draft)) {
        cup_opening_rule_popup = 1u;
        return;
      }
      if (cup_save_pending) {
        competition_set_status("SAVE FAILED - OPEN SAVE TO RETRY BEFORE NEXT MATCH");
        return;
      }
      if (!competition_frontend_cup_controllers_ready()) {
        frontend_controller_gate_request = 1;
        competition_set_status(
            cup_player_count > 1 ? "WAITING FOR CONTROLLERS 1 + 2"
                                 : "WAITING FOR CONTROLLER 1");
        return;
      }
      if (!cup_tournament_next_human(&cup_tournament, &cup_pending_round,
                                     &cup_pending_index)) {
        /* Remaining COM fixtures are resolved only after a player match;
         * setup validation guarantees a player starts the opening round. */
        cup_tournament_advance(&cup_tournament);
        competition_bracket_view_active();
        if (cup_active_slot < COMPETITION_SAVE_SLOT_COUNT)
          competition_save_cup_slot(cup_active_slot);
        if (!cup_tournament_next_human(&cup_tournament, &cup_pending_round,
                                       &cup_pending_index)) {
          competition_set_status(cup_tournament.champion
              ? "CUP COMPLETE" : "NO PLAYABLE FIXTURE");
          if (cup_tournament.champion) frontend_focus = CUP_HUB_ACTION_NEXT;
          return;
        }
      }
      if (cup_save_pending) return;
      frontend_pending_action = COMPETITION_ACTION_CUP_FIXTURE;
      return;
    case COMPETITION_FRONTEND_CUP_CHECKPOINT:
      competition_set_state(COMPETITION_FRONTEND_CUP_BRACKET, 0);
      return;
    case COMPETITION_FRONTEND_NOTICE:
      competition_set_state(COMPETITION_FRONTEND_MODES, 0);
      return;
    default:
      return;
  }
}

void competition_frontend_open_match_mode(void) {
  competition_set_state(COMPETITION_FRONTEND_MATCH_MODE, 0);
  frontend_closing = 0;
  /* The native tile's confirm A is still present in this Pad::Update tick.
   * Do not let it also activate Exhibition inside the newly opened page. */
  frontend_skip_input_tick = 1;
}

int competition_frontend_mini_players_open(void) {
  return frontend_state == COMPETITION_FRONTEND_MINI_MODES && mini_players_open;
}
void competition_frontend_open_mini_modes(uint32_t focus) {
  competition_set_state(COMPETITION_FRONTEND_MINI_MODES, focus < 3u ? focus : 0u);
  frontend_closing = 0u;
  frontend_skip_input_tick = 1u;
}
void competition_frontend_reselect_mini_footballer(void) {
  competition_frontend_open_mini_modes(2u);
  competition_confirm();
}
uint32_t competition_frontend_mini_player_count(void) { return mini_player_count; }
int competition_frontend_mini_players_pending(void) { return mini_players_pending != 0u; }

int competition_frontend_mini_team_picker(void) { return mini_picker_kind != 0u; }
int competition_frontend_mini_footballer_picker(void) { return mini_picker_kind == 2u; }
uint32_t competition_frontend_mini_selected_team(void) { return mini_selected_team; }

static uint32_t competition_mini_club_pool(uint32_t pool[EXHIBITION_TEAM_CATALOG_COUNT]) {
  uint32_t count = 0u;
  for (uint32_t i = 0; i < EXHIBITION_TEAM_CATALOG_COUNT; ++i) {
    const uint32_t team = exhibition_team_catalog[i].team_id;
    if (manager_club_team_allowed(team)) pool[count++] = team;
  }
  return count;
}

static void competition_mini_open_picker(uint32_t kind) {
  mini_picker_kind = kind;
  cup_team_picker_active = 1u;
  cup_team_picker_phase = 1u;
  cup_team_picker_category = cup_team_picker_focus = cup_team_picker_scroll = 0u;
}

static void competition_story_page(MiniStoryPage page, unsigned focus) {
  competition_set_state(COMPETITION_FRONTEND_MINI_STORY, focus);
  mini_story_page = page;
  mini_story_info = 0u;
  mini_story_replace_confirm = 0u;
}

static void competition_story_scan_slots(void) {
  memset(mini_story_slots, 0, sizeof(mini_story_slots));
  for (unsigned i = 0u; i < MINI_STORY_SLOT_COUNT; ++i) {
    MiniStorySlotView *slot = &mini_story_slots[i];
    slot->available = mini_story_load_slot(i, &mini_story_draft);
    slot->occupied = slot->available || mini_story_slot_exists(i);
    if (slot->available) {
      snprintf(slot->name, sizeof(slot->name), "%s", mini_story_draft.player.name);
      slot->club = mini_story_draft.season.selected_team;
      slot->day = mini_story_draft.career.week ? mini_story_draft.career.week : 1u;
      slot->xp = mini_story_draft.xp;
    }
  }
}

static void competition_story_create(void) {
  mini_story_player_defaults(&mini_story_player);
  mini_story_club = 0u;
  competition_story_page(MINI_STORY_CREATE, 0u);
}

static void competition_story_open(int preview) {
  mini_story_preview = preview != 0;
  if (preview) {
    competition_story_create();
    return;
  }
  competition_story_scan_slots();
  unsigned focus = 0u;
  for (unsigned i = 0u; i < MINI_STORY_SLOT_COUNT; ++i)
    if (mini_story_slots[i].available) focus = 1u;
  competition_story_page(MINI_STORY_LANDING, focus);
}

void competition_frontend_story_set_ready(int ready) {
  mini_story_ready = ready != 0;
}

void competition_frontend_story_set_bench_test(int ready) {
  mini_story_bench_test = ready != 0;
}

int competition_frontend_story_bench_test_available(void) { return mini_story_bench_test != 0u; }

void competition_frontend_story_name_result(const char *text) {
  if (frontend_state != COMPETITION_FRONTEND_MINI_STORY || mini_story_page != MINI_STORY_CREATE || !text)
    return;
  MiniStoryPlayer updated = mini_story_player;
  snprintf(updated.name, sizeof(updated.name), "%s", text);
  if (mini_story_player_valid(&updated)) {
    mini_story_player = updated;
    competition_clear_status();
  } else competition_set_status("ENTER A PLAYER NAME");
}

static uint8_t competition_story_adjust(unsigned value, unsigned low, unsigned high, int direction) {
  if (direction < 0) return value <= low ? high : value - 1u;
  return value >= high ? low : value + 1u;
}

static void competition_story_choose_shirt(int direction) {
  do mini_story_player.shirt = competition_story_adjust(mini_story_player.shirt, 1u, 99u, direction);
  while (mini_story_shirts[mini_story_player.shirt]);
}

static int competition_story_draw_week(MiniStory *story) {
  MiniStoryClubSeed pool[EXHIBITION_TEAM_CATALOG_COUNT];
  unsigned count = 0u;
  for (unsigned i = 0; i < EXHIBITION_TEAM_CATALOG_COUNT; ++i) {
    const uint32_t team = exhibition_team_catalog[i].team_id;
    if (!manager_club_team_allowed(team)) continue;
    const unsigned rating = pes_mini_story_team_rating(team);
    pool[count++] = (MiniStoryClubSeed){.team = team, .rating = rating ? rating : 70u};
  }
  return mini_story_week_begin(story, pool, count);
}

static void competition_story_begin(void) {
  uint32_t pool[EXHIBITION_TEAM_CATALOG_COUNT];
  const uint32_t count = competition_mini_club_pool(pool);
  if (!mini_story_begin(&mini_story_draft, &mini_story_player, mini_story_club, pool, count,
      competition_new_seed(mini_story_club)) || !competition_story_draw_week(&mini_story_draft)) {
    competition_set_status("STORY COULD NOT START");
    return;
  }
  if (!mini_story_preview && !mini_story_save_slot(mini_story_slot, &mini_story_draft)) {
    competition_set_status("STORY SAVE FAILED - TRY AGAIN");
    return;
  }
  if (!mini_story_preview) mini_story = mini_story_draft;
  competition_story_page(MINI_STORY_HUB, 0u);
}

static unsigned mini_story_faces = MINI_STORY_FACE_COUNT;
static unsigned mini_story_hairstyles = MINI_STORY_HAIR_COUNT;

void competition_frontend_story_appearance_catalog(unsigned faces, unsigned hairstyles) {
  if (faces >= MINI_STORY_FACE_COUNT && faces <= MINI_STORY_APPEARANCE_LIMIT)
    mini_story_faces = faces;
  if (hairstyles >= MINI_STORY_HAIR_COUNT && hairstyles <= MINI_STORY_APPEARANCE_LIMIT)
    mini_story_hairstyles = hairstyles;
}

static const MiniStory *competition_story_current(void) {
  return mini_story_preview ? &mini_story_draft : &mini_story;
}

static void competition_story_play(MiniStoryMatchKind kind) {
  if (!mini_story_preview && !mini_story_ready) {
    competition_set_status("STORY MATCHES ARE UNAVAILABLE IN THIS BUILD");
    return;
  }
  const MiniStory *story = competition_story_current();
  if (!mini_story_fixture(story, kind, &mini_story_fixture_pending)) {
    competition_set_status(kind == MINI_STORY_TRAINING ? "TRAINING UNAVAILABLE FOR THIS ROUND" :
        "NO TOURNAMENT MATCH AVAILABLE");
    return;
  }
  if (mini_story_preview) {
    mini_story_receipt = (MiniStoryResult){.xp = kind == MINI_STORY_TRAINING ? 10u : 55u,
        .home_goals = 2u, .away_goals = 1u, .entry_minute = 73u, .quest_won = 1u,
        .training_attribute = 2u, .finished = 1u};
    mini_story_receipt_training = kind == MINI_STORY_TRAINING;
    competition_story_page(MINI_STORY_RECEIPT, 0u);
    return;
  }
  mini_story_pending = 1u;
  frontend_pending_action = COMPETITION_ACTION_MINI_STORY_MATCH;
}

static void competition_story_slot_pad(uint32_t pressed) {
  if (mini_story_replace_confirm) {
    if (pressed & COMPETITION_BUTTON_B) mini_story_replace_confirm = 0u;
    else if (pressed & COMPETITION_BUTTON_A) competition_story_create();
    return;
  }
  if (pressed & COMPETITION_BUTTON_B) {
    if (mini_story_page == MINI_STORY_SLOTS)
      competition_story_page(MINI_STORY_LANDING, mini_story_loading_slot);
    else competition_back();
    return;
  }
  const unsigned count = mini_story_page == MINI_STORY_SLOTS ? MINI_STORY_SLOT_COUNT : 2u;
  if (pressed & (COMPETITION_BUTTON_UP | COMPETITION_BUTTON_LEFT))
    frontend_focus = competition_story_adjust(frontend_focus, 0u, count - 1u, -1);
  else if (pressed & (COMPETITION_BUTTON_DOWN | COMPETITION_BUTTON_RIGHT))
    frontend_focus = competition_story_adjust(frontend_focus, 0u, count - 1u, 1);
  else if (pressed & COMPETITION_BUTTON_A) {
    if (mini_story_page == MINI_STORY_LANDING) {
      mini_story_loading_slot = frontend_focus;
      unsigned target = 0u;
      while (target < MINI_STORY_SLOT_COUNT &&
          !(mini_story_loading_slot ? mini_story_slots[target].available : !mini_story_slots[target].occupied))
        ++target;
      competition_story_page(MINI_STORY_SLOTS, target < MINI_STORY_SLOT_COUNT ? target : 0u);
    } else if (mini_story_loading_slot) {
      if (!mini_story_load_slot(frontend_focus, &mini_story_draft)) {
        competition_set_status(mini_story_slots[frontend_focus].occupied ?
            "STORY SAVE UNAVAILABLE" : "THIS SLOT IS EMPTY");
        return;
      }
      mini_story_slot = frontend_focus;
      if (!mini_story_draft.career.week && (!competition_story_draw_week(&mini_story_draft) ||
          !mini_story_save_slot(mini_story_slot, &mini_story_draft))) {
        competition_set_status("CAREER COULD NOT BE UPDATED");
        return;
      }
      mini_story = mini_story_draft;
      competition_story_page(MINI_STORY_HUB, 0u);
    } else {
      mini_story_slot = frontend_focus;
      if (mini_story_slots[mini_story_slot].occupied) mini_story_replace_confirm = 1u;
      else competition_story_create();
    }
  }
}

static void competition_story_pad(uint32_t pressed) {
  if (mini_story_pending) return;
  if (mini_story_page == MINI_STORY_LANDING || mini_story_page == MINI_STORY_SLOTS) {
    competition_story_slot_pad(pressed);
    return;
  }
  if ((pressed & COMPETITION_BUTTON_ZL) && mini_story_page != MINI_STORY_CREATE) {
    mini_story_info = !mini_story_info;
    return;
  }
  if (mini_story_info) {
    if (pressed & (COMPETITION_BUTTON_A | COMPETITION_BUTTON_B)) mini_story_info = 0u;
    return;
  }
  if (!mini_story_preview && mini_story.xp >= MINI_STORY_STARTER_XP && !mini_story.promotion_seen &&
      (mini_story_page == MINI_STORY_HUB || mini_story_page == MINI_STORY_RECAP)) {
    if (pressed & (COMPETITION_BUTTON_A | COMPETITION_BUTTON_B)) {
      mini_story_draft = mini_story;
      mini_story_draft.promotion_seen = 1u;
      if (mini_story_save_slot(mini_story_slot, &mini_story_draft)) mini_story = mini_story_draft;
      else competition_set_status("STORY SAVE FAILED - TRY AGAIN");
    }
    return;
  }
  if (pressed & COMPETITION_BUTTON_B) {
    if (mini_story_page == MINI_STORY_SHIRT) {
      competition_story_page(MINI_STORY_CREATE, 6u);
      competition_mini_open_picker(3u);
    } else if (mini_story_page == MINI_STORY_QUESTS || mini_story_page == MINI_STORY_RECEIPT ||
               mini_story_page == MINI_STORY_TOURNAMENT || mini_story_page == MINI_STORY_UPGRADE) {
      competition_story_page(MINI_STORY_HUB, mini_story_page == MINI_STORY_UPGRADE ? 2u :
          mini_story_page == MINI_STORY_QUESTS ? 3u : 0u);
    } else if (!mini_story_preview && mini_story_page == MINI_STORY_CREATE) {
      competition_story_page(MINI_STORY_SLOTS, mini_story_slot);
    } else if (!mini_story_preview) competition_story_open(0);
    else competition_back();
    return;
  }
  const int up = (pressed & COMPETITION_BUTTON_UP) != 0u;
  const int down = (pressed & COMPETITION_BUTTON_DOWN) != 0u;
  const int left = (pressed & COMPETITION_BUTTON_LEFT) != 0u;
  const int right = (pressed & COMPETITION_BUTTON_RIGHT) != 0u;
  if (mini_story_page == MINI_STORY_CREATE && !cup_team_picker_active) {
    if (up != down) {
      frontend_focus = competition_story_adjust(frontend_focus, 0u, 6u, up ? -1 : 1);
      return;
    }
    if (left != right) {
      const int direction = left ? -1 : 1;
      switch (frontend_focus) {
        case MINI_STORY_CREATE_FACE: mini_story_player.face = competition_story_adjust(mini_story_player.face,
            0u, mini_story_faces - 1u, direction); break;
        case MINI_STORY_CREATE_HAIR: mini_story_player.hair = competition_story_adjust(mini_story_player.hair,
            0u, mini_story_hairstyles - 1u, direction); break;
        case 3: mini_story_player.role = competition_story_adjust(mini_story_player.role,
            0u, MINI_STORY_ROLE_COUNT - 1u, direction); break;
        case 4: mini_story_player.height = competition_story_adjust(mini_story_player.height, 150u, 205u, direction); break;
        case 5: mini_story_player.weight = competition_story_adjust(mini_story_player.weight, 45u, 110u, direction); break;
      }
      return;
    }
    if (pressed & COMPETITION_BUTTON_A) {
      if (!frontend_focus) frontend_pending_action = COMPETITION_ACTION_MINI_STORY_NAME;
      else if (frontend_focus == 6u) {
        if (mini_story_player_valid(&mini_story_player)) competition_mini_open_picker(3u);
        else competition_set_status("ENTER A PLAYER NAME FIRST");
      } else frontend_focus++;
    }
    return;
  }
  if (mini_story_page == MINI_STORY_SHIRT) {
    if (left != right) competition_story_choose_shirt(left ? -1 : 1);
    else if (pressed & COMPETITION_BUTTON_A) competition_story_begin();
    return;
  }
  if (mini_story_page == MINI_STORY_HUB) {
    if (!mini_story_preview && (pressed & COMPETITION_BUTTON_Y)) {
      competition_set_status(mini_story_save_slot(mini_story_slot, &mini_story)
          ? "STORY SAVED" : "STORY SAVE FAILED");
      return;
    }
    if (left != right || up != down) {
      frontend_focus = competition_story_adjust(frontend_focus, 0u, 3u, left || up ? -1 : 1);
      return;
    }
    if (pressed & COMPETITION_BUTTON_A) {
      if (frontend_focus == 3u)
        competition_story_page(MINI_STORY_QUESTS, mini_story_level(competition_story_current()->xp) - 1u);
      else if (frontend_focus == 2u) competition_story_page(MINI_STORY_UPGRADE, 0u);
      else if (frontend_focus == 1u) competition_story_play(MINI_STORY_TRAINING);
      else competition_story_page(MINI_STORY_TOURNAMENT, 0u);
    }
  } else if (mini_story_page == MINI_STORY_TOURNAMENT && (pressed & COMPETITION_BUTTON_A)) {
    if (!competition_story_current()->career.cup.champion) {
      competition_story_play(MINI_STORY_LEAGUE);
    } else {
      if (!mini_story_preview) mini_story_draft = mini_story;
      if (!competition_story_draw_week(&mini_story_draft) ||
          (!mini_story_preview && !mini_story_save_slot(mini_story_slot, &mini_story_draft))) {
        competition_set_status("NEXT WEEK COULD NOT START");
        return;
      }
      if (!mini_story_preview) mini_story = mini_story_draft;
      competition_story_page(MINI_STORY_TOURNAMENT, 0u);
    }
  } else if (mini_story_page == MINI_STORY_UPGRADE) {
    if (up != down) {
      frontend_focus = competition_story_adjust(frontend_focus, 0u,
          MINI_STORY_RATING_COUNT - 1u, up ? -1 : 1);
    } else if (pressed & COMPETITION_BUTTON_A) {
      const MiniStory *story = competition_story_current();
      const unsigned cost = mini_story_upgrade_cost(story, frontend_focus);
      if (!cost) { competition_set_status("ATTRIBUTE MAXED"); return; }
      if (!mini_story_preview) mini_story_draft = mini_story;
      if (!mini_story_upgrade(&mini_story_draft, frontend_focus)) {
        competition_set_status("NOT ENOUGH NXCASH");
      } else if (!mini_story_preview && !mini_story_save_slot(mini_story_slot, &mini_story_draft)) {
        competition_set_status("UPGRADE COULD NOT BE SAVED");
      } else {
        if (!mini_story_preview) mini_story = mini_story_draft;
        competition_set_status("ATTRIBUTE UPGRADED");
      }
    }
  } else if (mini_story_page == MINI_STORY_QUESTS) {
    const int prev = left || up || (pressed & COMPETITION_BUTTON_L);
    const int next = right || down || (pressed & COMPETITION_BUTTON_R);
    if (prev != next)
      frontend_focus = competition_story_adjust(frontend_focus, 0u, MINI_STORY_MAX_LEVEL - 1u, prev ? -1 : 1);
  } else if ((pressed & COMPETITION_BUTTON_A) && mini_story_page == MINI_STORY_RECAP) {
    competition_story_page(MINI_STORY_QUESTS, mini_story_level(competition_story_current()->xp) - 1u);
  } else if ((pressed & COMPETITION_BUTTON_A) && mini_story_page == MINI_STORY_RECEIPT) {
    competition_story_page(mini_story_receipt_training ? MINI_STORY_HUB : MINI_STORY_TOURNAMENT, 0u);
  }
}

void competition_frontend_story_view(MiniStoryView *view) {
  *view = (MiniStoryView){.page = mini_story_page, .player = mini_story_player,
      .focus = frontend_focus, .info = mini_story_info, .ready = !mini_story_preview && mini_story_ready,
      .club = mini_story_club, .face_count = mini_story_faces, .hair_count = mini_story_hairstyles};
  if (mini_story_page == MINI_STORY_LANDING || mini_story_page == MINI_STORY_SLOTS) {
    view->loading_slot = mini_story_loading_slot;
    view->replace_confirm = mini_story_replace_confirm;
    memcpy(view->slots, mini_story_slots, sizeof(view->slots));
    return;
  }
  if (mini_story_page <= MINI_STORY_SHIRT) return;
  const MiniStory *story = competition_story_current();
  MiniStoryFixture next;
  view->player = story->player;
  view->club = story->season.selected_team;
  view->overall = mini_story_overall(story);
  view->xp = story->xp;
  if (mini_story_page == MINI_STORY_QUESTS)
    mini_story_level_quests(story, view->focus + 1u, view->level_quests);
  view->promoted = !mini_story_preview && story->xp >= MINI_STORY_STARTER_XP && !story->promotion_seen;
  view->day = story->career.week;
  view->cash = story->career.cash;
  view->prize = story->career.prize;
  view->champion = story->career.cup.champion;
  view->round = story->career.cup.active_round;
  view->seed_ovr = story->career.seed_ovr;
  view->titles = story->career.titles;
  view->wins = story->career.wins;
  if (mini_story_fixture(story, MINI_STORY_LEAGUE, &next)) {
    view->opponent = next.away;
    view->difficulty = next.locked_difficulty;
    view->training_done = (story->career.training_mask >> next.day) & 1u;
  }
  if (mini_story_page == MINI_STORY_TOURNAMENT) {
    unsigned index = 0u;
    for (unsigned round = 0; round < 3u; ++round)
      for (unsigned i = 0; i < (4u >> round); ++i) {
        CupFixture *fixture = &view->bracket[index++];
        *fixture = story->career.cup.fixtures[round][i];
        cup_tournament_schedule_teams(&story->career.cup, round, i, &fixture->home, &fixture->away);
      }
  } else if (mini_story_page == MINI_STORY_UPGRADE) {
    mini_story_ratings(story, view->ratings);
    for (unsigned i = 0; i < MINI_STORY_RATING_COUNT; ++i)
      view->costs[i] = mini_story_upgrade_cost(story, i);
  }
  view->quest_action = mini_story_match_quest(story, &view->quest_goal);
  view->season_action = mini_story_season_quest(story, &view->season_goal);
  view->season_count = mini_story_season_progress(story);
  uint8_t ranked[LEAGUE_MAX_TEAMS];
  league_tournament_ranked_slots(&story->season.league, ranked);
  for (unsigned i = 0u; i < MINI_SOCCER_COMPETITION_TEAMS; ++i)
    if (story->season.league.standings[ranked[i]].team == view->club) view->place = i + 1u;
  for (unsigned day = 0u; day < MINI_SOCCER_COMPETITION_MATCHES; ++day) {
    const MiniStoryResult *result = &story->league_results[day];
    if (!result->finished) continue;
    view->goals += result->actions[MINI_STORY_GOALS];
    view->minutes += result->entry_minute < 90u ? 90u - result->entry_minute : 0u;
  }
  if (mini_story_page == MINI_STORY_RECEIPT) {
    view->result = mini_story_receipt;
    view->training_result = mini_story_receipt_training;
    view->quest_reward_xp = mini_story_result_quest_xp(&view->result, view->training_result);
    view->quest_count = mini_story_receipt.actions[view->quest_action];
  }
}

int competition_frontend_story_fixture(MiniStoryFixture *fixture, MiniStoryPlayer *player,
    uint8_t attributes[3]) {
  if (!mini_story_pending && !mini_story_active) return 0;
  if (fixture) *fixture = mini_story_fixture_pending;
  if (player) *player = mini_story.player;
  if (attributes) memcpy(attributes, mini_story.attributes, 3u);
  return 1;
}

void competition_frontend_story_handoff_result(int opened) {
  mini_story_pending = 0u;
  mini_story_active = opened != 0;
  mini_story_receipt_pending = 0u;
  mini_story_save_failed = 0u;
  if (opened) competition_frontend_finish_close();
  else competition_frontend_match_action_failed("STORY MATCH COULD NOT START");
}

int competition_frontend_story_active(void) { return mini_story_active != 0u; }

int competition_frontend_story_result(uint32_t home, uint32_t away,
    unsigned home_goals, unsigned away_goals, uint32_t shootout_winner, unsigned entry,
    const uint16_t actions[MINI_STORY_ACTION_COUNT]) {
  if (!mini_story_active || mini_story_receipt_pending ||
      home != mini_story_fixture_pending.home || away != mini_story_fixture_pending.away) return 0;
  mini_story_draft = mini_story;
  if (!mini_story_week_finish(&mini_story_draft, &mini_story_fixture_pending, home_goals, away_goals,
      shootout_winner, entry, actions))
    return 0;
  if (!mini_story_save_slot(mini_story_slot, &mini_story_draft)) {
    mini_story_save_failed = 1u;
    return 0;
  }
  mini_story_save_failed = 0u;
  mini_story = mini_story_draft;
  mini_story_receipt_training = mini_story_fixture_pending.kind == MINI_STORY_TRAINING;
  mini_story_receipt = mini_story.career.receipt;
  mini_story_receipt_pending = 1u;
  return 1;
}

uint32_t competition_frontend_mini_random_opponent(uint32_t team) {
  uint32_t pool[EXHIBITION_TEAM_CATALOG_COUNT];
  const uint32_t count = competition_mini_club_pool(pool);
  if (count < 2u) return 0u;
  const uint32_t start = competition_new_seed(team) % count;
  for (uint32_t i = 0; i < count; ++i)
    if (pool[(start + i) % count] != team) return pool[(start + i) % count];
  return 0u;
}

const MiniSoccerCompetition *competition_frontend_mini_competition(void) {
  return mini_competition.valid ? &mini_competition : NULL;
}

int competition_frontend_mini_match_teams(uint32_t *home, uint32_t *away) {
  MiniSoccerCompetitionFixture next;
  uint32_t h, a;
  if (mini_soccer_competition_match_active(&mini_competition)) {
    if (!mini_soccer_competition_match_fixture(&mini_competition, &next)) return 0;
    h = next.home; a = next.away;
  } else {
    if (!mini_soccer_competition_next_fixture(&mini_competition, &next)) return 0;
    h = next.home; a = next.away;
  }
  /* The existing native exhibition controller owns HOME. Schedule scoring
   * normalizes this swap through immutable team identities at commit time. */
  if (home) *home = mini_competition.selected_team;
  if (away) *away = h == mini_competition.selected_team ? a : h;
  return 1;
}
int competition_frontend_mini_match_active(void) {
  return mini_soccer_competition_match_active(&mini_competition);
}
void competition_frontend_mini_handoff_result(int opened) {
  mini_competition_save_failed = 0u;
  if (opened && mini_soccer_competition_handoff_result(&mini_competition, 1))
    competition_frontend_finish_close();
  else competition_set_status("MATCH COULD NOT START - PLEASE RETRY");
}
void competition_frontend_mini_match_result(uint32_t home, uint32_t away,
    uint32_t home_goals, uint32_t away_goals) {
  if (!mini_competition.match_active || mini_competition.result_received) return;
  mini_competition_draft = mini_competition;
  if (!mini_soccer_competition_record_result(&mini_competition_draft, home, away, home_goals, away_goals)) return;
  mini_competition_save_failed = !mini_competition_save(&mini_competition_draft);
  if (!mini_competition_save_failed) mini_competition = mini_competition_draft;
}
void competition_frontend_mini_restore_after_match(void) {
  if (mini_story_active) {
    mini_story_active = 0u;
    competition_story_page(mini_story_receipt_pending ? MINI_STORY_RECEIPT : MINI_STORY_HUB, 0u);
    frontend_skip_input_tick = 1u;
    if (mini_story_save_failed) competition_set_status("STORY SAVE FAILED");
    return;
  }
  if (!competition_frontend_mini_match_active()) return;
  const int finished = mini_soccer_competition_return_from_match(&mini_competition);
  competition_set_state(COMPETITION_FRONTEND_MINI_COMPETITION, 0u);
  frontend_skip_input_tick = 1u;
  if (mini_competition_save_failed) competition_set_status("SAVE FAILED - FIXTURE STILL PENDING");
  else if (!finished) competition_set_status("MATCH NOT FINISHED - FIXTURE STILL PENDING");
}

void competition_frontend_match_action_result(int opened) {
  if (opened) {
    competition_frontend_finish_close();
    return;
  }
  /* Controller-applet cancellation restores the count picker, not a different
   * Match tile. Preserve the selected count so A can retry connecting P2. */
  const uint32_t restore_mini = competition_frontend_mini_players_open();
  const int mini = frontend_state == COMPETITION_FRONTEND_MINI_MODES;
  competition_set_state(mini ? COMPETITION_FRONTEND_MINI_MODES : COMPETITION_FRONTEND_MATCH_MODE,
      mini ? frontend_focus : 1u);
  mini_players_open = restore_mini;
  frontend_closing = 0;
  frontend_skip_input_tick = 1;
}

void competition_frontend_match_action_failed(const char *message) {
  const uint32_t restore_mini = competition_frontend_mini_players_open();
  const CompetitionFrontendState state = frontend_state == COMPETITION_FRONTEND_MINI_MODES ||
      frontend_state == COMPETITION_FRONTEND_MINI_COMPETITION || frontend_state == COMPETITION_FRONTEND_MINI_STORY
      ? frontend_state : COMPETITION_FRONTEND_MATCH_MODE;
  competition_set_state(state, frontend_focus);
  mini_players_open = restore_mini;
  frontend_closing = 0;
  frontend_skip_input_tick = 1;
  competition_set_status(message);
}

void competition_frontend_open_modes(void) {
  competition_set_state(COMPETITION_FRONTEND_MODES, 0);
  frontend_closing = 0;
  frontend_skip_input_tick = 1;
}

void competition_frontend_open_online_league(void) {
  manager_client_open(0);
  competition_set_state(COMPETITION_FRONTEND_MANAGER_DUMMY,0);
  frontend_closing=0;
  frontend_skip_input_tick=1;
}
void competition_frontend_open_manager_dev(void) {
  manager_client_open(1);
  competition_set_state(COMPETITION_FRONTEND_MANAGER_DUMMY,0);
  frontend_closing=0;
  frontend_skip_input_tick=1;
}

void competition_frontend_close(void) {
  if(frontend_state==COMPETITION_FRONTEND_MANAGER_DUMMY)manager_client_close();
  frontend_confirm_kind = COMPETITION_CONFIRM_NONE;
  mini_players_open = mini_players_pending = 0u;
  mini_picker_kind = cup_team_picker_active = 0u;
  frontend_pending_action = COMPETITION_ACTION_NONE;
  if (frontend_state != COMPETITION_FRONTEND_NONE)
    frontend_closing = 1;
  frontend_state = COMPETITION_FRONTEND_NONE;
  frontend_focus = 0;
  frontend_controller_gate_request = 0;
  frontend_skip_input_tick = 0;
  frontend_buttons_latched = 0;
  cup_opening_rule_popup = 0u;
  cup_champion_presentation_pending = 0u;
  competition_clear_status();
}

void competition_frontend_finish_close(void) {
  if(frontend_state==COMPETITION_FRONTEND_MANAGER_DUMMY)manager_client_close();
  frontend_confirm_kind = COMPETITION_CONFIRM_NONE;
  mini_players_open = mini_players_pending = 0u;
  mini_picker_kind = cup_team_picker_active = 0u;
  frontend_pending_action = COMPETITION_ACTION_NONE;
  frontend_closing = 0;
  frontend_state = COMPETITION_FRONTEND_NONE;
  frontend_focus = 0;
  frontend_controller_gate_request = 0;
  frontend_skip_input_tick = 0;
  frontend_buttons_latched = 0;
  cup_opening_rule_popup = 0u;
  competition_clear_status();
}

int competition_frontend_active(void) {
  return frontend_state != COMPETITION_FRONTEND_NONE || frontend_closing;
}

int competition_frontend_closing(void) {
  return frontend_closing != 0;
}

CompetitionFrontendState competition_frontend_state(void) {
  return frontend_state;
}

uint32_t competition_frontend_focus(void) {
  return frontend_focus;
}

uint32_t competition_frontend_item_count(void) {
  return competition_item_count_for_state();
}

const char *competition_frontend_title(void) {
  if (cup_team_picker_active)
    return "SELECT TEAM";
  switch (frontend_state) {
    case COMPETITION_FRONTEND_MATCH_MODE:
      return "SELECT MATCH MODE";
    case COMPETITION_FRONTEND_MINI_MODES:
    case COMPETITION_FRONTEND_MINI_COMPETITION:
      return "MINI SOCCER";
    case COMPETITION_FRONTEND_MODES:
      return "SELECT MODES";
    case COMPETITION_FRONTEND_CUP_LANDING:
      return "CUP";
    case COMPETITION_FRONTEND_CUP_SLOTS:
      return cup_slots_saving ? "SAVE CUP" : "SELECT CUP SAVE";
    case COMPETITION_FRONTEND_CUP_SETTINGS:
      return "CUP SETTINGS";
    case COMPETITION_FRONTEND_CUP_TEAMS:
      return "SELECT TEAMS";
    case COMPETITION_FRONTEND_CUP_BRACKET:
      return competition_frontend_cup_name();
    case COMPETITION_FRONTEND_CUP_CHECKPOINT:
      return "MATCH CHECKPOINT";
    case COMPETITION_FRONTEND_LEAGUE_LANDING:
      return "LEAGUE";
    case COMPETITION_FRONTEND_LEAGUE_SLOTS:
      return league_slots_saving ? "SAVE LEAGUE" : "SELECT LEAGUE SAVE";
    case COMPETITION_FRONTEND_LEAGUE_SETTINGS:
      return "LEAGUE SETTINGS";
    case COMPETITION_FRONTEND_LEAGUE_HUB:
      return competition_league_entry()->name;
    case COMPETITION_FRONTEND_NOTICE:
      return "SELECT MODES";
    default:
      return "";
  }
}

const char *competition_frontend_subtitle(void) {
  switch (frontend_state) {
    case COMPETITION_FRONTEND_MATCH_MODE:
      return "LOCAL MATCH";
    case COMPETITION_FRONTEND_MINI_MODES:
      return "CHOOSE HOW YOU PLAY";
    case COMPETITION_FRONTEND_MINI_COMPETITION:
      return "COMPETITION";
    case COMPETITION_FRONTEND_MODES:
      return "COMPETITION MODES";
    case COMPETITION_FRONTEND_CUP_LANDING:
      return "NEW OR CONTINUE CUP";
    case COMPETITION_FRONTEND_CUP_SLOTS:
      return "THREE SAVE SLOTS";
    case COMPETITION_FRONTEND_CUP_SETTINGS:
      return "P1 SETUP";
    case COMPETITION_FRONTEND_CUP_TEAMS:
      return "P1 SELECTS ALL TEAMS";
    case COMPETITION_FRONTEND_CUP_BRACKET:
      return cup_tournament.champion ? "CUP COMPLETE" : "BRACKET";
    case COMPETITION_FRONTEND_CUP_CHECKPOINT:
      return "MATCH ROUTE NOT ENABLED";
    case COMPETITION_FRONTEND_LEAGUE_LANDING:
      return "NEW OR CONTINUE LEAGUE";
    case COMPETITION_FRONTEND_LEAGUE_SLOTS:
      return "THREE SAVE SLOTS";
    case COMPETITION_FRONTEND_LEAGUE_SETTINGS:
      return "LEAGUE SETUP";
    case COMPETITION_FRONTEND_LEAGUE_HUB:
      return league_tournament.phase == LEAGUE_PHASE_COMPLETE
          ? "LEAGUE COMPLETE"
          : league_tournament.phase == LEAGUE_PHASE_KNOCKOUT
              ? "KNOCKOUT STAGE" : "LEAGUE PHASE";
    case COMPETITION_FRONTEND_NOTICE:
      return frontend_status;
    default:
      return "";
  }
}

const char *competition_frontend_item_label(uint32_t index) {
  static const char *const match_labels[2] = {
      "EXHIBITION", "2 PLAYER"};
  static const char *const mini_labels[3] = {
      "EXHIBITION", "COMPETITION", "BECOME FOOTBALLER"};
  static const char *const mode_labels[3] = {"CUP", "LEAGUE", "MASTER LEAGUE"};
  static const char *const landing_labels[2] = {"NEW", "CONTINUE"};
  static const char *const settings_labels[6] = {
      "CUP TYPE", "NUMBER OF PLAYER", "NUMBER OF TEAMS", "HOME AWAY",
      "3RD PLACE MATCH", "NEXT"};
  static const char *const checkpoint_labels[1] = {"BACK TO BRACKET"};
  static const char *const league_settings_labels[6] = {
      "LEAGUE TYPE", "NUMBER OF PLAYER", "NUMBER OF TEAMS",
      "HOME AWAY", "LEAGUE SYSTEM", "NEXT"};
  switch (frontend_state) {
    case COMPETITION_FRONTEND_MATCH_MODE:
      return index < 2u ? match_labels[index] : "";
    case COMPETITION_FRONTEND_MINI_MODES:
      return index < 3u ? mini_labels[index] : "";
    case COMPETITION_FRONTEND_MINI_COMPETITION:
      return mini_soccer_competition_complete(&mini_competition) ? "NEW SEASON" : "NEXT MATCH";
    case COMPETITION_FRONTEND_MODES:
      return index < 3 ? mode_labels[index] : "";
    case COMPETITION_FRONTEND_CUP_LANDING:
      return index < 2 ? landing_labels[index] : "";
    case COMPETITION_FRONTEND_CUP_SLOTS: {
      static char slot_label[24];
      if (index < COMPETITION_SAVE_SLOT_COUNT) {
        snprintf(slot_label, sizeof(slot_label), "SLOT %u", index + 1u);
        return slot_label;
      }
      return "";
    }
    case COMPETITION_FRONTEND_CUP_SETTINGS:
      return index < 6u ? settings_labels[index] : "";
    case COMPETITION_FRONTEND_LEAGUE_LANDING:
      return index < 2u ? landing_labels[index] : "";
    case COMPETITION_FRONTEND_LEAGUE_SLOTS: {
      static char slot_label[24];
      if (index < LEAGUE_SAVE_SLOTS) {
        snprintf(slot_label, sizeof(slot_label), "SLOT %u", index + 1u);
        return slot_label;
      }
      return "";
    }
    case COMPETITION_FRONTEND_LEAGUE_SETTINGS:
      return index < 6u ? league_settings_labels[index] : "";
    case COMPETITION_FRONTEND_LEAGUE_HUB:
      switch (index) {
        case 0u: return "TEAMS";
        case 1u: return "GENERAL SETTING";
        case 2u: return "NEXT";
        case 3u: return "SAVE";
        case 4u: return "STANDINGS";
        case 5u: return "MATCH CENTRE";
        default: return "";
      }
    case COMPETITION_FRONTEND_CUP_TEAMS:
      if (index < cup_player_count) {
        static char player_label[24];
        snprintf(player_label, sizeof(player_label), "P%u TEAM", index + 1u);
        return player_label;
      }
      return index == cup_player_count ? "NEXT" : "";
    case COMPETITION_FRONTEND_CUP_BRACKET:
      switch (index) {
        case CUP_HUB_ACTION_TEAMS: return "TEAMS";
        case CUP_HUB_ACTION_NEXT: return cup_tournament.champion ? "TOP MENU" : "NEXT";
        case CUP_HUB_ACTION_GENERAL: return "GENERAL SETTING";
        case CUP_HUB_ACTION_SAVE: return "SAVE";
        case CUP_HUB_ACTION_BRACKET: return "BRACKET";
        case CUP_HUB_ACTION_NEWS: return "MATCH CENTRE";
        default: return "";
      }
    case COMPETITION_FRONTEND_CUP_CHECKPOINT:
    case COMPETITION_FRONTEND_NOTICE:
      return index == 0 ? checkpoint_labels[0] : "";
    default:
      return "";
  }
}

const char *competition_frontend_item_value(uint32_t index) {
  static char value[32];
  value[0] = '\0';
  if (frontend_state == COMPETITION_FRONTEND_CUP_SETTINGS) {
    switch (index) {
      case 0:
        return competition_cup_entry()->name;
      case 1:
        snprintf(value, sizeof(value), "%u", cup_player_count);
        return value;
      case 2:
        snprintf(value, sizeof(value), "%u", competition_cup_effective_team_count());
        return value;
      case 3:
        return cup_home_away ? "ON" : "OFF";
      case 4:
        return cup_third_place ? "ON" : "OFF";
      default:
        return "";
    }
  }
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SETTINGS) {
    switch (index) {
      case 0u: return competition_league_entry()->name;
      case 1u:
        snprintf(value, sizeof(value), "%u", league_player_count);
        return value;
      case 2u:
        snprintf(value, sizeof(value), "%u", league_team_count);
        return value;
      case 3u: return league_home_away ? "ON" : "OFF";
      case 4u: return league_system == LEAGUE_SYSTEM_STANDINGS
          ? "BY STANDING" : "KNOCKOUT STAGES";
      default: return "";
    }
  }
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SLOTS &&
      index < LEAGUE_SAVE_SLOTS)
    return league_slot_valid[index]
        ? league_slot_completed[index] ? "COMPLETED" : "IN PROGRESS"
        : league_slot_occupied[index] ? "UNREADABLE DATA" : "EMPTY";
  if (frontend_state == COMPETITION_FRONTEND_CUP_SLOTS &&
      index < COMPETITION_SAVE_SLOT_COUNT)
    return cup_slot_valid[index]
               ? (cup_slot_completed[index] ? "COMPLETED" : "IN PROGRESS")
               : cup_slot_occupied[index] ? "UNREADABLE DATA" : "EMPTY";
  if (frontend_state == COMPETITION_FRONTEND_CUP_TEAMS &&
      index < cup_player_count) {
    if (!cup_team_selected[index])
      return "SELECT TEAM";
    return exhibition_team_catalog_name(cup_team_catalog_index[index]);
  }
  if (frontend_state == COMPETITION_FRONTEND_CUP_BRACKET &&
      index == CUP_HUB_ACTION_NEXT)
    return cup_tournament.champion ? "COMPLETE"
           : !cup_tournament_valid ? "ASSIGN TEAMS"
           : competition_frontend_cup_controllers_ready() ? "READY" : "WAITING";
  return "";
}

const char *competition_frontend_slot_competition(uint32_t index) {
  if (frontend_state == COMPETITION_FRONTEND_CUP_SLOTS &&
      index < COMPETITION_SAVE_SLOT_COUNT)
    return cup_slot_valid[index] ? cup_slot_competition[index]
        : cup_slot_occupied[index] ? "EXISTING SAVE DATA" : "NO SAVE DATA";
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SLOTS &&
      index < LEAGUE_SAVE_SLOTS)
    return league_slot_valid[index] ? league_slot_competition[index]
        : league_slot_occupied[index] ? "EXISTING SAVE DATA" : "NO SAVE DATA";
  return "";
}

const char *competition_frontend_slot_progress(uint32_t index) {
  if (frontend_state == COMPETITION_FRONTEND_CUP_SLOTS &&
      index < COMPETITION_SAVE_SLOT_COUNT)
    return cup_slot_valid[index] ? cup_slot_progress[index] : "";
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SLOTS &&
      index < LEAGUE_SAVE_SLOTS)
    return league_slot_valid[index] ? league_slot_progress[index] : "";
  return "";
}

int competition_frontend_item_enabled(uint32_t index) {
  if (frontend_state == COMPETITION_FRONTEND_CUP_SETTINGS) {
    return index == 5u || competition_cup_setting_visible(index);
  }
  if (frontend_state == COMPETITION_FRONTEND_CUP_TEAMS &&
      index == cup_player_count)
    return competition_cup_teams_complete();
  if (frontend_state == COMPETITION_FRONTEND_CUP_SLOTS &&
      index < COMPETITION_SAVE_SLOT_COUNT)
    return cup_slots_saving || cup_slot_valid[index] != 0;
  if (frontend_state == COMPETITION_FRONTEND_CUP_BRACKET) {
    if (index == CUP_HUB_ACTION_TEAMS) return !cup_first_match_started && !cup_tournament.champion;
    if (index == CUP_HUB_ACTION_NEXT)
      return cup_tournament.champion || (cup_tournament_valid &&
             (cup_first_match_started ||
              competition_cup_opening_all_players_play(&cup_draft)));
    return index == CUP_HUB_ACTION_GENERAL || index == CUP_HUB_ACTION_BRACKET ||
           index == CUP_HUB_ACTION_NEWS || index == CUP_HUB_ACTION_SAVE;
  }
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SETTINGS)
    return index < 6u;
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SLOTS &&
      index < LEAGUE_SAVE_SLOTS)
    return league_slots_saving || league_slot_valid[index];
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB) {
    if (index == 2u) return league_tournament_valid != 0u;
    return index < 6u;
  }
  return index < competition_item_count_for_state();
}

uint32_t competition_frontend_status_serial(void) { return frontend_status_serial; }
int competition_frontend_save_pending(void) {
  return (cup_save_pending && (frontend_state == COMPETITION_FRONTEND_CUP_BRACKET ||
                           frontend_state == COMPETITION_FRONTEND_CUP_SLOTS)) ||
      (league_save_pending && (frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB ||
                              frontend_state == COMPETITION_FRONTEND_LEAGUE_SLOTS));
}
const char *competition_frontend_status(void) {
  if (competition_frontend_save_pending())
    return "SAVE FAILED - UNSAVED PROGRESS. OPEN SAVE TO RETRY";
  if (frontend_status[0])
    return frontend_status;
  if (frontend_state == COMPETITION_FRONTEND_CUP_BRACKET &&
      !competition_draft_ready(&cup_draft)) {
    static char assignment[64];
    snprintf(assignment, sizeof(assignment), "ASSIGN TEAMS  %u OF %u",
             competition_draft_assigned_count(&cup_draft),
             cup_draft.team_count);
    return assignment;
  }
  if (frontend_state == COMPETITION_FRONTEND_CUP_BRACKET &&
      !cup_tournament.champion &&
      !competition_frontend_cup_controllers_ready())
    return cup_player_count > 1 ? "WAITING FOR CONTROLLERS 1 + 2"
                                : "WAITING FOR CONTROLLER 1";
  return "";
}

uint32_t competition_frontend_cup_team_count(void) {
  return competition_cup_effective_team_count();
}

uint32_t competition_frontend_cup_setting_count(void) {
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SETTINGS) return 5u;
  uint32_t count = 0;
  for (uint32_t row = 0; row < 5u; row++)
    if (competition_cup_setting_visible(row))
      count++;
  return count;
}

uint32_t competition_frontend_cup_setting_row(uint32_t visible_index) {
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SETTINGS)
    return visible_index < 5u ? visible_index : 5u;
  for (uint32_t row = 0; row < 5u; row++) {
    if (!competition_cup_setting_visible(row))
      continue;
    if (!visible_index)
      return row;
    visible_index--;
  }
  return 5u;
}

uint32_t competition_frontend_cup_setting_focus(void) {
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_SETTINGS)
    return frontend_focus;
  if (frontend_focus >= 5u)
    return competition_frontend_cup_setting_count();
  uint32_t visible = 0;
  for (uint32_t row = 0; row < frontend_focus; row++)
    if (competition_cup_setting_visible(row))
      visible++;
  return visible;
}

int competition_frontend_cup_general_open(void) {
  return cup_general_open != 0u;
}

uint32_t competition_frontend_cup_general_count(void) {
  return 8u + (frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB) - competition_general_first_row();
}

uint32_t competition_frontend_cup_general_focus(void) {
  return cup_general_focus;
}

const char *competition_frontend_cup_general_label(uint32_t index) {
  static const char *const labels[9] = {
      "COM LEVEL", "MATCH TIME", "OVERTIME", "SUBSTITUTIONS",
      "INJURIES", "BALL", "VAR", "PLAYER CONDITION", "TABLE TIE-BREAK"};
  return index < competition_frontend_cup_general_count()
      ? labels[index + competition_general_first_row()] : "";
}

const char *competition_frontend_cup_general_value(uint32_t index) {
  static char value[24];
  static const char *const levels[7] = {
      "BEGINNER", "AMATEUR", "REGULAR", "PROFESSIONAL",
      "TOP PLAYER", "SUPERSTAR", "LEGEND"};
  static const char *const balls[10] = {
      "TRIPLETTA", "UNIFORIA EURO", "WE-PES CLASSIC", "REGISTA",
      "MOMENTO", "SPECIAL BRONZE", "SPECIAL SILVER", "SPECIAL GOLD",
      "SPECIAL BLACK", "METALLIC EDITION"};
  switch (competition_general_row(index)) {
    case 0: return levels[cup_com_level <= 6u ? cup_com_level : 3u];
    case 1:
      snprintf(value, sizeof(value), "%u MIN", cup_game_time);
      return value;
    case 2: return cup_extra_time ? "ON" : "OFF";
    case 4:
      snprintf(value, sizeof(value), "%u", cup_max_substitutions);
      return value;
    case 5: return cup_injuries ? "ON" : "OFF";
    case 6: return balls[cup_ball_index % 10u];
    case 7: return cup_var ? "ON" : "OFF";
    case 8: return cup_player_condition == 2u ? "NORMAL" : "RANDOM";
    case 9: return league_tournament_tiebreak_label((LeagueTiebreak)league_tiebreak);
    default: return "";
  }
}

const char *competition_frontend_cup_team_name(uint32_t index) {
  static char fallback[24];
  if (index >= competition_cup_effective_team_count())
    return "";
  const uint32_t slot = index < cup_player_count ? index
                             : index % COMPETITION_MAX_PLAYER_SLOTS;
  const uint32_t team_id = cup_team_selected[slot]
                               ? cup_team_catalog_index[slot]
                               : exhibition_team_catalog_first_id();
  const char *name = exhibition_team_catalog_name(team_id);
  if (name[0])
    return name;
  snprintf(fallback, sizeof(fallback), "TEAM %u", index + 1u);
  return fallback;
}

uint32_t competition_frontend_cup_player_count(void) {
  return cup_player_count;
}

uint32_t competition_frontend_cup_required_controller_mask(void) {
  return cup_player_count > 1 ? 3u : 1u;
}

uint32_t competition_frontend_cup_connected_controller_mask(void) {
  return pes_controller_native_hid_connected_mask() & 3u;
}

int competition_frontend_cup_controllers_ready(void) {
  const uint32_t required = competition_frontend_cup_required_controller_mask();
  return (competition_frontend_cup_connected_controller_mask() & required) ==
         required;
}

int competition_frontend_cup_team_selected(uint32_t index) {
  return index < cup_player_count && cup_team_selected[index] != 0;
}

int competition_frontend_cup_teams_ready(void) {
  return competition_cup_teams_complete();
}

int competition_frontend_cup_team_picker_active(void) {
  return cup_team_picker_active != 0;
}

uint32_t competition_frontend_cup_picker_phase(void) {
  return cup_team_picker_active ? cup_team_picker_phase : 0u;
}

uint32_t competition_frontend_cup_picker_focus(void) {
  return cup_team_picker_focus;
}

uint32_t competition_frontend_cup_picker_scroll(void) {
  return cup_team_picker_scroll;
}

uint32_t competition_frontend_cup_picker_visible_count(void) {
  const uint32_t count = competition_cup_picker_count();
  if (cup_team_picker_scroll >= count)
    return 0;
  const uint32_t remaining = count - cup_team_picker_scroll;
  return remaining < 5u ? remaining : 5u;
}

uint32_t competition_frontend_cup_picker_focused_team(void) {
  if (cup_team_picker_phase == 2 && !competition_picker_unrestricted()) {
    uint32_t count = 0u;
    const uint32_t *pool = competition_picker_pool(&count);
    return cup_team_picker_focus < count
        ? pool[cup_team_picker_focus] : 0u;
  }
  if (cup_team_picker_phase != 2 ||
      cup_team_picker_category >= EXHIBITION_TEAM_CATEGORY_COUNT)
    return 0u;
  const ExhibitionTeamCategory *category =
      &exhibition_team_categories[cup_team_picker_category];
  return cup_team_picker_focus < category->team_count
             ? category->teams[cup_team_picker_focus] : 0u;
}

const char *competition_frontend_cup_picker_title(void) {
  if (!competition_picker_unrestricted())
    return frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB
        ? competition_league_entry()->name : competition_cup_entry()->name;
  return cup_team_picker_phase == 2 &&
                 cup_team_picker_category < EXHIBITION_TEAM_CATEGORY_COUNT
             ? exhibition_team_categories[cup_team_picker_category].label
             : "SELECT LEAGUE";
}

const char *competition_frontend_cup_picker_label(uint32_t index) {
  if (cup_team_picker_phase == 1)
    return index < competition_cup_picker_count()
               ? exhibition_team_categories[mini_picker_kind ? manager_club_category_at(index) : index].label : "";
  if (!competition_picker_unrestricted()) {
    uint32_t count = 0u;
    const uint32_t *pool = competition_picker_pool(&count);
    return index < count ? exhibition_team_catalog_name(pool[index]) : "";
  }
  if (cup_team_picker_category >= EXHIBITION_TEAM_CATEGORY_COUNT)
    return "";
  const ExhibitionTeamCategory *category =
      &exhibition_team_categories[cup_team_picker_category];
  return index < category->team_count
             ? exhibition_team_catalog_name(category->teams[index]) : "";
}

uint32_t competition_frontend_cup_picker_badge(uint32_t index) {
  if (cup_team_picker_phase == 1)
    return index < competition_cup_picker_count()
               ? exhibition_team_categories[mini_picker_kind ? manager_club_category_at(index) : index].badge_slot : 0u;
  if (!competition_picker_unrestricted()) {
    uint32_t count = 0u;
    const uint32_t *pool = competition_picker_pool(&count);
    return index < count ? exhibition_team_catalog_badge(pool[index]) : 0u;
  }
  if (cup_team_picker_category >= EXHIBITION_TEAM_CATEGORY_COUNT)
    return 0u;
  const ExhibitionTeamCategory *category =
      &exhibition_team_categories[cup_team_picker_category];
  return index < category->team_count
             ? exhibition_team_catalog_badge(category->teams[index]) : 0u;
}

uint32_t competition_frontend_cup_team_picker_index(void) {
  return competition_frontend_cup_picker_focused_team();
}

const char *competition_frontend_cup_team_picker_name(void) {
  return competition_frontend_cup_picker_label(cup_team_picker_focus);
}

const char *competition_frontend_cup_team_picker_name_at(int relative) {
  const int index = (int)cup_team_picker_focus + relative;
  return index >= 0 ? competition_frontend_cup_picker_label((uint32_t)index)
                    : "";
}

uint32_t competition_frontend_cup_team_badge(uint32_t slot) {
  if (slot >= cup_player_count || !cup_team_selected[slot])
    return 0u;
  return exhibition_team_catalog_badge(cup_team_catalog_index[slot]);
}

uint32_t competition_frontend_cup_picker_category_count(void) {
  return mini_picker_kind ? manager_club_category_count() : EXHIBITION_TEAM_CATEGORY_COUNT;
}

uint32_t competition_frontend_cup_picker_category(uint32_t index) {
  if (mini_picker_kind) return manager_club_category_at(index);
  return index < EXHIBITION_TEAM_CATEGORY_COUNT ? index : 0u;
}

int competition_frontend_cup_team_allowed(uint32_t team_id) {
  return competition_team_is_allowed(team_id);
}

const CupTournament *competition_frontend_cup_tournament(void) {
  return cup_tournament.round_count ? &cup_tournament : NULL;
}

const CompetitionEntryDraft *competition_frontend_cup_draft(void) {
  return cup_draft.team_count ? &cup_draft : NULL;
}

int competition_frontend_cup_bracket_editing(void) {
  return cup_bracket_editing != 0;
}

int competition_frontend_cup_opening_rule_popup(void) {
  return cup_opening_rule_popup != 0u;
}

uint32_t competition_frontend_cup_bracket_slot_focus(void) {
  return cup_bracket_slot_focus;
}

uint32_t competition_frontend_cup_bracket_swap_source(void) {
  return cup_bracket_swap_source;
}

int competition_frontend_cup_bracket_editable(void) {
  return cup_draft.team_count && !cup_first_match_started;
}

uint32_t competition_frontend_cup_view_round(void) {
  return cup_bracket_stage;
}

uint32_t competition_frontend_cup_view_first_fixture(void) {
  return cup_bracket_page * 2u;
}

uint32_t competition_frontend_cup_view_count(void) {
  return competition_bracket_view_count();
}

uint32_t competition_frontend_cup_view_index(void) {
  uint32_t index = cup_bracket_page;
  for (uint32_t stage = 0; stage < cup_bracket_stage; stage++)
    index += competition_bracket_stage_pages(stage);
  return index;
}

uint32_t competition_frontend_cup_view_stage_count(void) {
  return competition_bracket_stage_count();
}

uint32_t competition_frontend_cup_view_page_count(void) {
  return competition_bracket_stage_pages(cup_bracket_stage);
}

uint32_t competition_frontend_cup_view_page_index(void) {
  return cup_bracket_page;
}

const char *competition_frontend_cup_name(void) {
  return competition_cup_entry()->name;
}

uint32_t competition_frontend_cup_catalog_index(void) {
  return cup_select;
}

const char *competition_frontend_cup_logo_file(void) {
  return competition_cup_entry()->logo_file;
}

const char *competition_frontend_league_name(void) {
  return competition_league_entry()->name;
}

uint32_t competition_frontend_league_catalog_index(void) {
  return league_select;
}

const char *competition_frontend_league_logo_file(void) {
  return competition_league_entry()->logo_file;
}

const char *competition_frontend_cup_round_name(uint32_t round) {
  return competition_round_progress(cup_tournament.round_count, round);
}

int competition_frontend_cup_next_fixture(uint32_t *round, uint32_t *index) {
  return cup_tournament_valid &&
         cup_tournament_next_human(&cup_tournament, round, index);
}

int competition_frontend_cup_team_is_human(uint32_t team) {
  for (uint32_t i = 0; i < cup_player_count; i++)
    if (cup_team_catalog_index[i] == team) return 1;
  return 0;
}

uint32_t competition_frontend_cup_player_slot(uint32_t team) {
  for (uint32_t i = 0; i < cup_player_count; i++)
    if (cup_team_catalog_index[i] == team) return i + 1u;
  return 0u;
}

static uint32_t competition_cup_human_slot(uint32_t team) {
  for (uint32_t i = 0; i < cup_player_count; i++)
    if (cup_team_catalog_index[i] == team) return i;
  return UINT32_MAX;
}

int competition_frontend_cup_match_teams(uint32_t *home, uint32_t *away) {
  const CupFixture *fixture = cup_tournament_valid
      ? cup_tournament_fixture(&cup_tournament, cup_pending_round,
                               cup_pending_index) : NULL;
  if (!fixture || fixture->complete || !fixture->home || !fixture->away)
    return 0;
  /* Native pad 1 controls HOME.  Put the sole human there, or the earlier
   * assigned player slot when two human teams meet.  Physical pads 1 and 2
   * then control the two selected teams in slot order, even with >2 logical
   * cup entrants rotating through later fixtures. */
  cup_match_swapped =
      competition_cup_human_slot(fixture->away) <
      competition_cup_human_slot(fixture->home);
  if (home) *home = cup_match_swapped ? fixture->away : fixture->home;
  if (away) *away = cup_match_swapped ? fixture->home : fixture->away;
  return 1;
}

uint32_t competition_frontend_cup_game_time(void) {
  return ml_frontend_match_active() ? ml_frontend_career()->settings.match_minutes : cup_game_time;
}
uint32_t competition_frontend_cup_com_level(void) {
  return ml_frontend_match_active() ? ml_frontend_career()->settings.difficulty : cup_com_level;
}
uint32_t competition_frontend_cup_max_substitutions(void) {
  return ml_frontend_match_active() ? ml_frontend_career()->settings.max_substitutions : cup_max_substitutions;
}
uint32_t competition_frontend_cup_injuries(void) {
  return ml_frontend_match_active() ? ml_frontend_career()->settings.injuries : cup_injuries;
}
uint32_t competition_frontend_cup_ball_index(void) { return cup_ball_index; }
uint32_t competition_frontend_cup_var(void) { return cup_var; }
uint32_t competition_frontend_cup_player_condition(void) {
  if (ml_frontend_match_active()) return ml_frontend_career()->settings.condition;
  return cup_player_condition == 2u ? 2u : 5u;
}
int competition_frontend_cup_home_away(void) { return cup_home_away != 0; }
int competition_frontend_cup_third_place(void) { return cup_third_place != 0; }
static int competition_cup_first_leg_pending(void) {
  const CupFixture *fixture = cup_tournament_valid
      ? cup_tournament_fixture(&cup_tournament, cup_pending_round,
                               cup_pending_index) : NULL;
  return fixture && cup_tournament_has_second_leg(&cup_tournament,
         cup_pending_round, cup_pending_index) &&
         !fixture->first_leg_complete;
}
int competition_frontend_cup_extra_time(void) {
  return !competition_cup_first_leg_pending() && cup_extra_time != 0;
}
int competition_frontend_cup_penalty(void) {
  return !competition_cup_first_leg_pending();
}
uint32_t competition_frontend_match_leg(uint8_t *first_home,
                                         uint8_t *first_away) {
  if (first_home) *first_home = 0;
  if (first_away) *first_away = 0;
  if (ml_frontend_match_active()) return 0u; /* Current career knockouts are single-leg; table return fixtures are separate matches. */
  const CupTournament *bracket = NULL;
  const CupFixture *fixture = NULL;
  uint32_t round = 0, index = 0, swapped = 0;
  if ((cup_match_active ||
       frontend_state == COMPETITION_FRONTEND_CUP_BRACKET) &&
      cup_tournament_valid) {
    bracket = &cup_tournament;
    round = cup_pending_round;
    index = cup_pending_index;
    swapped = cup_match_swapped;
    fixture = cup_tournament_fixture(bracket, round, cup_pending_index);
  } else if ((league_match_active ||
              frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB) &&
             league_tournament_valid &&
             league_tournament.phase == LEAGUE_PHASE_KNOCKOUT) {
    bracket = &league_tournament.knockout;
    round = league_pending_round;
    index = league_pending_index;
    swapped = league_match_swapped;
    fixture = cup_tournament_fixture(bracket, round, league_pending_index);
  }
  if (!bracket || !fixture || !cup_tournament_has_second_leg(bracket, round, index) || fixture->complete ||
      !fixture->home || !fixture->away)
    return 0;
  if (!fixture->first_leg_complete) return 1;
  if (first_home) *first_home = swapped ? fixture->first_leg_away_goals
                                       : fixture->first_leg_home_goals;
  if (first_away) *first_away = swapped ? fixture->first_leg_home_goals
                                       : fixture->first_leg_away_goals;
  return 2;
}
static int league_deciding_fixture(void) {
  if (ml_frontend_match_active()) return ml_frontend_match_is_cup();
  if (league_tournament.phase != LEAGUE_PHASE_KNOCKOUT) return 0;
  const CupFixture *fixture = cup_tournament_fixture(
      &league_tournament.knockout, league_pending_round, league_pending_index);
  return fixture && (!cup_tournament_has_second_leg(&league_tournament.knockout,
                     league_pending_round, league_pending_index) ||
                     fixture->first_leg_complete);
}
int competition_frontend_league_extra_time(void) {
  if (ml_frontend_match_active()) return ml_frontend_match_is_cup();
  return cup_extra_time && league_deciding_fixture();
}
int competition_frontend_league_penalty(void) {
  return league_deciding_fixture();
}
int competition_frontend_cup_match_active(void) { return cup_match_active != 0; }
int competition_frontend_cup_live_final_context(
    CompetitionCupFinalContext *context) {
  if (!context) return 0;
  memset(context, 0, sizeof(*context));
  if (cup_match_active != 1u || cup_match_result_received ||
      cup_tournament_valid != 1u || league_match_active ||
      ml_frontend_match_active() || frontend_state != COMPETITION_FRONTEND_NONE ||
      frontend_closing || !cup_tournament.round_count ||
      cup_tournament.round_count > CUP_MAX_ROUNDS ||
      cup_pending_round != cup_tournament.round_count - 1u ||
      cup_pending_round != cup_tournament.active_round ||
      cup_pending_index != 0u || cup_tournament.champion ||
      !cup_player_count || cup_player_count > COMPETITION_MAX_PLAYER_SLOTS ||
      cup_match_swapped > 1u)
    return 0;
  const CupFixture *fixture = cup_tournament_fixture(
      &cup_tournament, cup_pending_round, cup_pending_index);
  if (!fixture || fixture->complete || fixture->simulated || fixture->winner ||
      !fixture->home || !fixture->away || fixture->home == fixture->away ||
      (!competition_frontend_cup_team_is_human(fixture->home) &&
       !competition_frontend_cup_team_is_human(fixture->away)))
    return 0;
  const int two_legs = cup_tournament_has_second_leg(&cup_tournament,
      cup_pending_round, cup_pending_index);
  if (two_legs ? fixture->first_leg_complete != 1u
      : (fixture->first_leg_complete || fixture->first_leg_home_goals ||
         fixture->first_leg_away_goals)) return 0;
  /* Only the deciding leg may own the trophy. Copy prior goals in the exact
   * native HOME/AWAY order without changing the fixture or controller mapping. */
  context->native_home_team = cup_match_swapped ? fixture->away : fixture->home;
  context->native_away_team = cup_match_swapped ? fixture->home : fixture->away;
  context->round = cup_pending_round;
  context->fixture_index = cup_pending_index;
  context->two_leg_decider = two_legs != 0;
  if (two_legs) {
    context->first_home_goals = cup_match_swapped ? fixture->first_leg_away_goals
                                                : fixture->first_leg_home_goals;
    context->first_away_goals = cup_match_swapped ? fixture->first_leg_home_goals
                                                : fixture->first_leg_away_goals;
  }
  return 1;
}
uint32_t competition_frontend_scoreboard(uint32_t home, uint32_t away) {
  if (ml_frontend_match_active()) return ml_frontend_scoreboard();
  if (cup_match_active) return nx_score_key(1, competition_cup_entry()->competition_id);
  if (league_match_active) return nx_score_key(0, competition_league_entry()->competition_id);
  if (!home || !away) return NX_SCORE_DEFAULT;
  for (uint32_t i=0; i<FL26_LEAGUE_CATALOG_COUNT; ++i) {
    const Fl26LeagueCatalogEntry *e=&fl26_league_catalog[i];
    if (!e->competition_id) continue;
    int h=0, a=0;
    for (uint32_t j=0; j<e->pool_count; ++j) {
      h |= e->team_ids[j]==home; a |= e->team_ids[j]==away;
    }
    if (h && a) return e->competition_id;
  }
  return NX_SCORE_DEFAULT;
}

int competition_frontend_cup_take_champion_presentation(void) {
  if (frontend_state != COMPETITION_FRONTEND_CUP_BRACKET ||
      !cup_champion_presentation_pending)
    return 0;
  cup_champion_presentation_pending = 0;
  return 1;
}

void competition_frontend_cup_handoff_result(int opened) {
  if (opened) {
    cup_first_match_started = 1;
    cup_bracket_editing = 0;
    cup_bracket_swap_source = UINT32_MAX;
    if (cup_active_slot < COMPETITION_SAVE_SLOT_COUNT)
      competition_save_cup_slot(cup_active_slot);
    cup_match_active = 1;
    cup_match_result_received = 0;
    cup_shootout_winner = 0u;
    cup_champion_presentation_pending = 0;
    frontend_state = COMPETITION_FRONTEND_NONE;
    frontend_focus = 0;
    frontend_closing = 0;
    frontend_buttons_latched = 0;
    competition_clear_status();
  } else {
    competition_set_status("MATCH HUB UNAVAILABLE - TRY NEXT AGAIN");
  }
}

void competition_frontend_cup_match_result(uint32_t home_goals,
                                           uint32_t away_goals) {
  if (!cup_match_active || cup_match_result_received) return;
  if (cup_match_swapped) {
    const uint32_t tmp = home_goals;
    home_goals = away_goals;
    away_goals = tmp;
  }
  if (!cup_tournament_record_decided(&cup_tournament, cup_pending_round,
          cup_pending_index, home_goals, away_goals, cup_shootout_winner))
    return;
  cup_match_result_received = 1;
  cup_champion_presentation_pending = cup_tournament.champion &&
      competition_frontend_cup_team_is_human(cup_tournament.champion);
  competition_bracket_view_active();
  if (cup_active_slot < COMPETITION_SAVE_SLOT_COUNT)
    competition_save_cup_slot(cup_active_slot);
}

void competition_frontend_penalty_result(uint32_t home, uint32_t away) {
  if (ml_frontend_match_active()) {
    ml_frontend_penalty_result(home, away);
    return;
  }
  uint32_t native_home = 0u, native_away = 0u;
  const int valid = home != away && home <= 99u && away <= 99u;
  if (cup_match_active && !cup_match_result_received) {
    cup_shootout_winner = 0u;
    if (valid && competition_frontend_cup_match_teams(&native_home, &native_away))
      cup_shootout_winner = home > away ? native_home : native_away;
  }
  if (league_match_active && !league_match_result_received) {
    league_shootout_winner = 0u;
    if (valid && competition_frontend_league_match_teams(&native_home, &native_away))
      league_shootout_winner = home > away ? native_home : native_away;
  }
}

void competition_frontend_cup_restore_after_match(void) {
  if (!cup_match_active) return;
  cup_match_active = 0;
  competition_set_state(COMPETITION_FRONTEND_CUP_BRACKET,
                        CUP_HUB_ACTION_NEXT);
  frontend_skip_input_tick = 1;
  if (!cup_match_result_received)
    competition_set_status("MATCH NOT FINISHED - FIXTURE STILL PENDING");
  else if (cup_tournament.champion)
    competition_set_status(
        competition_frontend_cup_team_is_human(cup_tournament.champion)
            ? "CUP COMPLETE - CHAMPION"
            : "GAME OVER - CUP COMPLETE");
}

const LeagueTournament *competition_frontend_league_tournament(void) {
  return league_draft.team_count ? &league_tournament : NULL;
}
LeagueFrontendPage competition_frontend_league_page(void) { return league_page; }
uint32_t competition_frontend_league_news_index(void) { return league_news_index; }
float competition_frontend_league_news_progress(void) { return (float)league_news_elapsed / 6000.f; }
uint32_t competition_frontend_league_view_matchday(void) { return league_view_matchday; }
uint32_t competition_frontend_league_team_count(void) { return league_team_count; }
uint32_t competition_frontend_league_player_count(void) { return league_player_count; }
int competition_frontend_league_home_away(void) { return league_home_away != 0u; }
LeagueSystem competition_frontend_league_system(void) { return (LeagueSystem)league_system; }
int competition_frontend_league_slots_saving(void) { return league_slots_saving != 0u; }
int competition_frontend_league_slot_valid(uint32_t slot) { return slot < LEAGUE_SAVE_SLOTS && league_slot_valid[slot]; }

const CompetitionEntryDraft *competition_frontend_league_draft(void) {
  return league_draft.team_count ? &league_draft : NULL;
}

uint32_t competition_frontend_league_table_page(void) {
  return league_table_page;
}

uint32_t competition_frontend_league_schedule_page(void) {
  return league_schedule_page;
}

uint32_t competition_frontend_league_bracket_round(void) {
  return league_bracket_round;
}

uint32_t competition_frontend_league_bracket_page(void) {
  return league_bracket_page;
}

int competition_frontend_league_scorers_open(void) {
  return league_page == LEAGUE_PAGE_SCORERS;
}

int competition_frontend_league_teams_editing(void) {
  return league_teams_editing != 0u;
}

uint32_t competition_frontend_league_team_slot_focus(void) {
  return league_team_slot_focus;
}

int competition_frontend_league_team_is_human(uint32_t team) {
  if (ml_frontend_match_active()) {
    uint32_t home=0u;ml_frontend_match_teams(&home,NULL);
    return home==team; /* career handoff places the managed club/nation at HOME */
  }
  for (uint32_t i = 0; i < league_draft.team_count; i++)
    if (league_draft.teams[i] == team)
      return league_draft.owners[i] != 0u;
  return 0;
}

static uint32_t competition_league_human_slot(uint32_t team) {
  for (uint32_t i = 0; i < league_draft.team_count; i++)
    if (league_draft.teams[i] == team && league_draft.owners[i])
      return league_draft.owners[i] - 1u;
  return UINT32_MAX;
}

int competition_frontend_league_match_teams(uint32_t *home,
                                             uint32_t *away) {
  if (ml_frontend_match_active()) return ml_frontend_match_teams(home, away);
  if (!league_tournament_valid ||
      league_tournament.phase == LEAGUE_PHASE_COMPLETE) return 0;
  uint32_t fixture_home = 0u, fixture_away = 0u;
  if (league_tournament.phase == LEAGUE_PHASE_TABLE) {
    if (league_pending_fixture >= league_tournament.fixture_count) return 0;
    const LeagueFixture *fixture =
        &league_tournament.fixtures[league_pending_fixture];
    if (fixture->complete) return 0;
    fixture_home = fixture->home;
    fixture_away = fixture->away;
  } else {
    const CupFixture *fixture = cup_tournament_fixture(
        &league_tournament.knockout, league_pending_round,
        league_pending_index);
    if (!fixture || fixture->complete) return 0;
    fixture_home = fixture->home;
    fixture_away = fixture->away;
  }
  if (!fixture_home || !fixture_away) return 0;
  league_match_swapped = competition_league_human_slot(fixture_away) <
                         competition_league_human_slot(fixture_home);
  if (home) *home = league_match_swapped ? fixture_away : fixture_home;
  if (away) *away = league_match_swapped ? fixture_home : fixture_away;
  return 1;
}

int competition_frontend_league_match_active(void) {
  return ml_frontend_match_active() || league_match_active != 0u;
}

int competition_frontend_league_match_is_knockout(void) {
  if (ml_frontend_match_active()) return ml_frontend_match_is_cup();
  return league_tournament.phase == LEAGUE_PHASE_KNOCKOUT;
}

void competition_frontend_league_handoff_result(int opened) {
  if (ml_frontend_match_active()) {
    ml_frontend_handoff_result(opened);
    if (opened) {
      frontend_state = COMPETITION_FRONTEND_NONE;
      frontend_focus = frontend_closing = frontend_buttons_latched = 0u;
      competition_clear_status();
    }
    return;
  }
  if (!opened) {
    competition_set_status("MATCH HUB UNAVAILABLE - TRY NEXT AGAIN");
    return;
  }
  league_tournament.first_match_started = 1u;
  league_teams_editing = 0u;
  if (league_active_slot < LEAGUE_SAVE_SLOTS)
    competition_save_league_slot(league_active_slot);
  league_match_active = 1u;
  league_match_result_received = 0u;
  league_shootout_winner = 0u;
  frontend_state = COMPETITION_FRONTEND_NONE;
  frontend_focus = 0u;
  frontend_closing = 0u;
  frontend_buttons_latched = 0u;
  competition_clear_status();
}

void competition_frontend_league_match_result_with_scorers(
    uint32_t home_goals, uint32_t away_goals,
    const LeagueScorer *scorers, uint32_t scorer_count) {
  if (ml_frontend_match_active()) {
    ml_frontend_result(home_goals, away_goals, scorers, scorer_count);
    return;
  }
  if (!league_match_active || league_match_result_received) return;
  if (league_match_swapped) {
    const uint32_t tmp = home_goals;
    home_goals = away_goals;
    away_goals = tmp;
  }
  if (!league_tournament_record_decided(&league_tournament,
                                 league_pending_fixture,
                                 league_pending_round,
                                 league_pending_index,
                                 home_goals, away_goals, league_shootout_winner)) return;
  if (scorers) {
    const uint32_t limit = scorer_count < 80u ? scorer_count : 80u;
    for (uint32_t i = 0; i < limit; i++) {
      const LeagueScorer *scorer = &scorers[i];
      league_tournament_credit_goals(&league_tournament, scorer->team,
          scorer->base_id, scorer->portrait_id, scorer->name,
          scorer->goals);
    }
  }
  league_match_result_received = 1u;
  league_schedule_page = 0u;
  league_bracket_round = league_tournament.knockout.active_round;
  league_bracket_page = 0u;
  if (league_active_slot < LEAGUE_SAVE_SLOTS)
    competition_save_league_slot(league_active_slot);
}

void competition_frontend_league_match_result(uint32_t home_goals,
                                               uint32_t away_goals) {
  competition_frontend_league_match_result_with_scorers(
      home_goals, away_goals, NULL, 0u);
}

void competition_frontend_league_restore_after_match(void) {
  if (manager_dummy_restore()) {
    competition_set_state(COMPETITION_FRONTEND_MANAGER_DUMMY,0u);
    frontend_skip_input_tick=1u;
    return;
  }
  if (ml_frontend_restore()) {
    competition_set_state(COMPETITION_FRONTEND_MASTER_LEAGUE, 0u);
    frontend_skip_input_tick = 1u;
    return;
  }
  if (!league_match_active) return;
  league_match_active = 0u;
  competition_set_state(COMPETITION_FRONTEND_LEAGUE_HUB,
      2u);
  frontend_skip_input_tick = 1u;
  if (!league_match_result_received)
    competition_set_status("MATCH NOT FINISHED - FIXTURE STILL PENDING");
  else if (league_tournament.phase == LEAGUE_PHASE_COMPLETE)
    competition_set_status("LEAGUE COMPLETE - CHAMPION");
}

void competition_frontend_cup_team_picker_result(uint32_t team_id) {
  if (mini_picker_kind && cup_team_picker_active) {
    if (!manager_club_team_allowed(team_id)) return;
    mini_selected_team = team_id;
    if (mini_picker_kind == 1u) {
      uint32_t pool[EXHIBITION_TEAM_CATALOG_COUNT];
      const uint32_t count = competition_mini_club_pool(pool);
      mini_soccer_competition_reset(&mini_competition_draft);
      if (!mini_soccer_competition_begin(&mini_competition_draft, team_id, pool, count,
          competition_new_seed(team_id))) {
        competition_set_status("NOT ENOUGH CLUBS TO START COMPETITION");
        return;
      }
      if (!mini_competition_save(&mini_competition_draft)) {
        competition_set_status("COMPETITION SAVE FAILED - TRY AGAIN");
        return;
      }
      mini_competition = mini_competition_draft;
      mini_picker_kind = cup_team_picker_active = 0u;
      competition_set_state(COMPETITION_FRONTEND_MINI_COMPETITION, 0u);
    } else if (mini_picker_kind == 3u) {
      mini_story_club = team_id;
      pes_mini_story_used_shirts(team_id, mini_story_shirts);
      if (mini_story_shirts[mini_story_player.shirt]) competition_story_choose_shirt(1);
      mini_picker_kind = cup_team_picker_active = 0u;
      competition_story_page(MINI_STORY_SHIRT, 0u);
    } else {
      const uint32_t action = mini_picker_kind == 4u ? COMPETITION_ACTION_MINI_STORY_BENCH_TEST :
          COMPETITION_ACTION_MINI_FOOTBALLER;
      mini_picker_kind = cup_team_picker_active = 0u;
      frontend_pending_action = action;
    }
    return;
  }
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB &&
      league_teams_editing && cup_team_picker_active &&
      league_team_slot_focus < league_draft.team_count &&
      exhibition_team_catalog_find(team_id)) {
    if (!competition_draft_assign(&league_draft,
                                   league_team_slot_focus, team_id)) {
      competition_set_status("TEAM ALREADY ASSIGNED");
      return;
    }
    competition_rebuild_league();
    cup_team_picker_active = 0u;
    competition_clear_status();
    return;
  }
  if (frontend_state != COMPETITION_FRONTEND_CUP_BRACKET ||
      !cup_bracket_editing || !cup_team_picker_active ||
      cup_bracket_slot_focus >= cup_draft.team_count ||
      !competition_team_is_allowed(team_id))
    return;
  if (!competition_draft_assign_or_swap(
          &cup_draft, cup_bracket_slot_focus, team_id)) {
    competition_set_status("TEAM SELECTION FAILED");
    return;
  }
  competition_rebuild_cup_bracket();
  competition_focus_cup_slot(cup_bracket_slot_focus);
  cup_team_picker_active = 0;
  competition_clear_status();
}

void competition_frontend_manager_name_result(const char *text) {
  if(frontend_state==COMPETITION_FRONTEND_MANAGER_DUMMY)manager_client_name_result(text);
  else ml_frontend_name_result(text);
  frontend_skip_input_tick = 1u;
}

CupFrontendPage competition_frontend_cup_page(void) { return cup_page; }
int competition_frontend_cup_slots_saving(void) { return cup_slots_saving != 0u; }
int competition_frontend_cup_slot_valid(uint32_t slot) {
  return slot < COMPETITION_SAVE_SLOT_COUNT && cup_slot_valid[slot];
}
uint32_t competition_frontend_cup_news_index(void) { return cup_news_index; }
float competition_frontend_cup_news_progress(void) { return (float)cup_news_elapsed / 6000.f; }
void competition_frontend_tick(uint64_t milliseconds) {
  if(frontend_state==COMPETITION_FRONTEND_MANAGER_DUMMY)manager_client_tick(milliseconds);
  const uint64_t league_delta = league_news_tick && milliseconds >= league_news_tick ? milliseconds - league_news_tick : 0u;
  league_news_tick = milliseconds;
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB && league_page == LEAGUE_PAGE_HOME &&
      !cup_general_open && !cup_team_picker_active && !frontend_confirm_kind && !frontend_closing && league_delta <= 1000u) {
    league_news_elapsed += league_delta;
    if (league_news_elapsed >= 6000u) {
      league_news_elapsed %= 6000u;
      league_news_index = (league_news_index + 1u) % 4u;
    }
  }
  const uint64_t delta = cup_news_tick && milliseconds >= cup_news_tick ? milliseconds - cup_news_tick : 0u;
  cup_news_tick = milliseconds;
  if (frontend_state != COMPETITION_FRONTEND_CUP_BRACKET || cup_page != CUP_PAGE_HOME ||
      cup_general_open || cup_team_picker_active || cup_opening_rule_popup || frontend_confirm_kind || frontend_closing) return;
  /* Ignore suspended/app-switch gaps. Rendering and browsing never advance a fixture. */
  if (delta > 1000u) return;
  cup_news_elapsed += delta;
  if (cup_news_elapsed >= 6000u) {
    cup_news_elapsed %= 6000u;
    cup_news_index = (cup_news_index + 1u) % 4u;
  }
}

void competition_frontend_discard_input(uint32_t buttons) {
  frontend_buttons_latched=buttons;frontend_skip_input_tick=1u;
  memset(&frontend_axis,0,sizeof(frontend_axis));
}
void competition_frontend_axis_event(uint32_t buttons,uint32_t previous_buttons,
                                    int32_t x,int32_t y,uint64_t now_ms) {
  frontend_sample_x=x;frontend_sample_y=y;
  buttons=nx_menu_axis_buttons(buttons,x,y);
  frontend_axis_repeat=nx_menu_axis_repeat(&frontend_axis,buttons,now_ms);
  competition_frontend_pad_event(buttons,previous_buttons);
  frontend_axis_repeat=0;frontend_sample_x=frontend_sample_y=0;
}
void competition_frontend_pad_event(uint32_t buttons,
                                    uint32_t previous_buttons) {
  if (!competition_frontend_active())
    return;
  (void)previous_buttons;
  frontend_input_consumed = 1;
  if (frontend_closing || frontend_state == COMPETITION_FRONTEND_NONE)
    return;
  const uint32_t pressed =
      ((buttons & ~frontend_buttons_latched) | frontend_axis_repeat) &
      (COMPETITION_BUTTON_A | COMPETITION_BUTTON_B |
       COMPETITION_BUTTON_X | COMPETITION_BUTTON_Y | COMPETITION_BUTTON_UP |
       COMPETITION_BUTTON_DOWN | COMPETITION_BUTTON_LEFT |
       COMPETITION_BUTTON_RIGHT | COMPETITION_BUTTON_L |
       COMPETITION_BUTTON_R | ((frontend_state==COMPETITION_FRONTEND_MANAGER_DUMMY ||
           frontend_state==COMPETITION_FRONTEND_MINI_STORY) ? COMPETITION_BUTTON_ZL : 0u));
  frontend_buttons_latched =
      buttons & (COMPETITION_BUTTON_A | COMPETITION_BUTTON_B |
                 COMPETITION_BUTTON_X | COMPETITION_BUTTON_Y |
                 COMPETITION_BUTTON_UP | COMPETITION_BUTTON_DOWN |
                 COMPETITION_BUTTON_LEFT | COMPETITION_BUTTON_RIGHT |
                 COMPETITION_BUTTON_L | COMPETITION_BUTTON_R | ((frontend_state==COMPETITION_FRONTEND_MANAGER_DUMMY ||
                     frontend_state==COMPETITION_FRONTEND_MINI_STORY) ? COMPETITION_BUTTON_ZL : 0u));
  if (frontend_skip_input_tick) {
    frontend_skip_input_tick = 0;
    return;
  }
  if (frontend_state == COMPETITION_FRONTEND_MINI_MODES && frontend_focus == 2u &&
      !cup_team_picker_active && !mini_players_open) {
    if (pressed & COMPETITION_BUTTON_X) {
      competition_story_open(1);
      return;
    }
    if ((pressed & COMPETITION_BUTTON_Y) && mini_story_bench_test) {
      competition_mini_open_picker(4u);
      return;
    }
  }
  if (frontend_state == COMPETITION_FRONTEND_MINI_STORY && !cup_team_picker_active) {
    competition_story_pad(pressed);
    return;
  }
  if (competition_frontend_mini_players_open()) {
    /* The selector owns input until its synchronous native/controller handoff
     * resolves, including after take_action clears the queued action. */
    if (mini_players_pending) return;
    if (pressed & COMPETITION_BUTTON_B) {
      mini_players_open = 0u;
      competition_clear_status();
    } else if (pressed & (COMPETITION_BUTTON_LEFT | COMPETITION_BUTTON_RIGHT |
                          COMPETITION_BUTTON_UP | COMPETITION_BUTTON_DOWN)) {
      const int decrease = (buttons & (COMPETITION_BUTTON_LEFT | COMPETITION_BUTTON_UP)) != 0u;
      const int increase = (buttons & (COMPETITION_BUTTON_RIGHT | COMPETITION_BUTTON_DOWN)) != 0u;
      /* Clamp endpoints: holding a stick cannot wrap repeatedly between 1/2.
       * Opposite directions are neutral, and moving never also confirms. */
      if (decrease != increase) {
        mini_player_count = increase ? 2u : 1u;
        competition_clear_status();
      }
    } else if (pressed & COMPETITION_BUTTON_A) {
      mini_players_pending = 1u;
      frontend_pending_action = mini_player_count == 2u
          ? COMPETITION_ACTION_MINI_SOCCER_TWO_PLAYER : COMPETITION_ACTION_MINI_SOCCER;
      frontend_controller_gate_request = 0u;
      competition_clear_status();
    }
    return;
  }
  if (frontend_confirm_kind) {
    /* Modal input is exclusive. B wins even when pressed with A; navigation
     * cannot also accept in the same tick. The target slot is captured above. */
    if (pressed & COMPETITION_BUTTON_B) frontend_confirm_kind = COMPETITION_CONFIRM_NONE;
    else if (pressed & COMPETITION_BUTTON_LEFT) frontend_confirm_focus = 0u;
    else if (pressed & COMPETITION_BUTTON_RIGHT) frontend_confirm_focus = 1u;
    else if (pressed & COMPETITION_BUTTON_A) {
      const uint32_t kind = frontend_confirm_kind, slot = frontend_confirm_slot;
      frontend_confirm_kind = COMPETITION_CONFIRM_NONE;
      if (frontend_confirm_focus) return;
      if (kind == COMPETITION_CONFIRM_SAVE_CUP) {
        const int saved = competition_save_cup_slot(slot);
        if (saved) competition_set_state(COMPETITION_FRONTEND_CUP_BRACKET, CUP_HUB_ACTION_SAVE);
        competition_set_status(saved ? "CUP SAVED" : "CUP SAVE FAILED");
      } else if (kind == COMPETITION_CONFIRM_SAVE_LEAGUE) {
        const int saved = competition_save_league_slot(slot);
        if (saved) competition_set_state(COMPETITION_FRONTEND_LEAGUE_HUB, 3u);
        competition_set_status(saved ? "LEAGUE SAVED" : "LEAGUE SAVE FAILED");
      } else if (kind == COMPETITION_CONFIRM_LEAVE_CUP && cup_save_pending &&
                 !competition_save_cup_slot(cup_active_slot)) {
        competition_set_status("SAVE FAILED - STAYING HERE. OPEN SAVE TO RETRY");
      } else if (kind == COMPETITION_CONFIRM_LEAVE_LEAGUE && league_save_pending &&
                 !competition_save_league_slot(league_active_slot)) {
        competition_set_status("SAVE FAILED - STAYING HERE. OPEN SAVE TO RETRY");
      } else competition_frontend_close();
    }
    return;
  }
  if(frontend_state==COMPETITION_FRONTEND_MANAGER_DUMMY) {
    manager_client_sample(buttons,pressed,frontend_sample_x,frontend_sample_y);
    switch(manager_client_take_action()) {
      case MD_ACTION_NAME: frontend_pending_action=COMPETITION_ACTION_MANAGER_NAME;break;
      case MD_ACTION_PLAN: frontend_pending_action=COMPETITION_ACTION_MANAGER_PLAN;break;
      case MD_ACTION_EXIT: competition_frontend_close();break;
      default:break;
    }
    return;
  }
  if (frontend_state == COMPETITION_FRONTEND_MASTER_LEAGUE) {
    ml_frontend_pad(pressed);
    switch (ml_frontend_take_action()) {
      case ML_ACTION_MATCH: frontend_pending_action = COMPETITION_ACTION_LEAGUE_FIXTURE; break;
      case ML_ACTION_NAME_INPUT: frontend_pending_action = COMPETITION_ACTION_MANAGER_NAME; break;
      case ML_ACTION_EXIT: competition_frontend_close(); break;
      default: break;
    }
    return;
  }
  if (cup_opening_rule_popup) {
    if (pressed & (COMPETITION_BUTTON_A | COMPETITION_BUTTON_B)) {
      cup_opening_rule_popup = 0u;
      competition_clear_status();
    }
    return;
  }
  if (frontend_state == COMPETITION_FRONTEND_CUP_TEAMS ||
      (frontend_state == COMPETITION_FRONTEND_CUP_BRACKET &&
       cup_team_picker_active) ||
      (frontend_state == COMPETITION_FRONTEND_MINI_MODES && cup_team_picker_active) ||
      (frontend_state == COMPETITION_FRONTEND_MINI_STORY && cup_team_picker_active) ||
      (frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB &&
       cup_team_picker_active)) {
    if (cup_team_picker_active) {
      if (pressed & COMPETITION_BUTTON_B) {
        if (cup_team_picker_phase == 2 &&
            competition_picker_unrestricted()) {
          cup_team_picker_phase = 1;
          cup_team_picker_focus = mini_picker_kind ? manager_club_category_ordinal(cup_team_picker_category) : cup_team_picker_category;
          competition_cup_picker_center_scroll();
        } else {
          cup_team_picker_active = 0;
          mini_picker_kind = 0u;
        }
        competition_clear_status();
        return;
      }
      if (pressed & (COMPETITION_BUTTON_LEFT | COMPETITION_BUTTON_UP)) {
        if (cup_team_picker_focus > 0u)
          cup_team_picker_focus--;
        competition_cup_picker_center_scroll();
        return;
      }
      if (pressed & (COMPETITION_BUTTON_RIGHT | COMPETITION_BUTTON_DOWN)) {
        if (cup_team_picker_focus + 1u < competition_cup_picker_count())
          cup_team_picker_focus++;
        competition_cup_picker_center_scroll();
        return;
      }
      if (pressed & COMPETITION_BUTTON_A) {
        if (cup_team_picker_phase == 1) {
          cup_team_picker_category = mini_picker_kind ? manager_club_category_at(cup_team_picker_focus) : cup_team_picker_focus;
          cup_team_picker_phase = 2;
          cup_team_picker_focus = 0;
          cup_team_picker_scroll = 0;
        } else {
          competition_frontend_cup_team_picker_result(
              competition_frontend_cup_picker_focused_team());
        }
      }
      return;
    }
    if (pressed & COMPETITION_BUTTON_B) {
      competition_back();
      return;
    }
    if (pressed & COMPETITION_BUTTON_LEFT) {
      if (frontend_focus < cup_player_count)
        frontend_focus = frontend_focus ? frontend_focus - 1u
                                        : cup_player_count - 1u;
      return;
    }
    if (pressed & COMPETITION_BUTTON_RIGHT) {
      if (frontend_focus < cup_player_count)
        frontend_focus = (frontend_focus + 1u) % cup_player_count;
      return;
    }
    if (pressed & COMPETITION_BUTTON_DOWN) {
      if (frontend_focus < cup_player_count)
        frontend_focus = cup_player_count;
      return;
    }
    if (pressed & COMPETITION_BUTTON_UP) {
      if (frontend_focus == cup_player_count)
        frontend_focus = cup_player_count ? cup_player_count - 1u : 0u;
      return;
    }
    if (pressed & COMPETITION_BUTTON_A)
      competition_confirm();
    return;
  }
  if ((frontend_state == COMPETITION_FRONTEND_CUP_BRACKET ||
       frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB) &&
      cup_general_open) {
    const uint32_t count = competition_frontend_cup_general_count();
    if (pressed & COMPETITION_BUTTON_B)
      cup_general_open = 0u;
    else if (pressed & COMPETITION_BUTTON_UP)
      cup_general_focus = cup_general_focus ? cup_general_focus - 1u
                                            : count - 1u;
    else if (pressed & COMPETITION_BUTTON_DOWN)
      cup_general_focus = (cup_general_focus + 1u) % count;
    else if (pressed & COMPETITION_BUTTON_LEFT)
      competition_adjust_general(-1);
    else if (pressed & (COMPETITION_BUTTON_RIGHT | COMPETITION_BUTTON_A))
      competition_adjust_general(1);
    return;
  }
  if (frontend_state == COMPETITION_FRONTEND_CUP_BRACKET &&
      cup_bracket_editing) {
    if (pressed & COMPETITION_BUTTON_B) {
      competition_back();
    } else if (pressed & (COMPETITION_BUTTON_LEFT | COMPETITION_BUTTON_RIGHT)) {
      const uint32_t step = cup_draft.team_count > 4u ? 4u : 1u;
      const uint32_t next = (cup_bracket_slot_focus +
          ((pressed & COMPETITION_BUTTON_LEFT) ? cup_draft.team_count - step : step)) % cup_draft.team_count;
      competition_focus_cup_slot(next);
    } else if (pressed & COMPETITION_BUTTON_UP) {
      competition_focus_cup_slot(cup_bracket_slot_focus
          ? cup_bracket_slot_focus - 1u : cup_draft.team_count - 1u);
    } else if (pressed & COMPETITION_BUTTON_DOWN) {
      competition_focus_cup_slot((cup_bracket_slot_focus + 1u) %
                                  cup_draft.team_count);
    } else if (pressed & COMPETITION_BUTTON_A) {
      if (cup_bracket_swap_source == UINT32_MAX) {
        competition_open_cup_team_picker();
      } else if (cup_bracket_swap_source == cup_bracket_slot_focus) {
        cup_bracket_swap_source = UINT32_MAX;
        competition_clear_status();
      } else {
        CompetitionEntryDraft candidate = cup_draft;
        if (competition_draft_swap_slots(
                &candidate, cup_bracket_swap_source,
                cup_bracket_slot_focus)) {
          if (!competition_cup_opening_all_players_play(&candidate)) {
            cup_opening_rule_popup = 1u;
            competition_set_status("PLAYERS CANNOT HAVE A BYE IN ROUND 1");
          } else {
            cup_draft = candidate;
            cup_bracket_swap_source = UINT32_MAX;
            competition_rebuild_cup_bracket();
            competition_focus_cup_slot(cup_bracket_slot_focus);
            competition_set_status("BRACKET SLOTS SWAPPED");
          }
        }
      }
    } else if (pressed & COMPETITION_BUTTON_X) {
      if (competition_random_fill_cup()) {
        cup_bracket_swap_source = UINT32_MAX;
        competition_focus_cup_slot(cup_bracket_slot_focus);
        competition_clear_status();
      } else {
        competition_set_status("NOT ENOUGH ELIGIBLE TEAMS");
      }
    } else if (pressed & COMPETITION_BUTTON_Y) {
      if (cup_bracket_swap_source == UINT32_MAX) {
        cup_bracket_swap_source = cup_bracket_slot_focus;
        competition_set_status("CHOOSE TARGET SLOT AND PRESS A");
      }
    }
    return;
  }
  if (pressed & COMPETITION_BUTTON_B) {
    competition_back();
    return;
  }
  if (frontend_state == COMPETITION_FRONTEND_CUP_BRACKET) {
    if (pressed) competition_clear_status();
    if (cup_page != CUP_PAGE_HOME) {
      const uint32_t stages = competition_bracket_stage_count();
      const uint32_t pages = competition_bracket_stage_pages(cup_bracket_stage);
      if ((pressed & COMPETITION_BUTTON_L) && cup_bracket_stage) {
        cup_bracket_stage--; cup_bracket_page = 0u;
      } else if ((pressed & COMPETITION_BUTTON_R) && cup_bracket_stage + 1u < stages) {
        cup_bracket_stage++; cup_bracket_page = 0u;
      } else if ((pressed & COMPETITION_BUTTON_UP) && cup_bracket_page) {
        cup_bracket_page--;
      } else if ((pressed & (COMPETITION_BUTTON_DOWN | COMPETITION_BUTTON_Y)) && pages > 1u) {
        cup_bracket_page = (cup_bracket_page + 1u) % pages;
      }
      return;
    }
    if (pressed & (COMPETITION_BUTTON_L | COMPETITION_BUTTON_R)) {
      cup_news_index = (cup_news_index + ((pressed & COMPETITION_BUTTON_L) ? 3u : 1u)) % 4u;
      cup_news_elapsed = 0u;
    } else if (pressed & (COMPETITION_BUTTON_UP | COMPETITION_BUTTON_DOWN)) {
      /* Two large cards over four actions. Disabled cards stay inspectable. */
      if (frontend_focus == CUP_HUB_ACTION_NEWS) frontend_focus = CUP_HUB_ACTION_TEAMS;
      else if (frontend_focus == CUP_HUB_ACTION_NEXT) frontend_focus = CUP_HUB_ACTION_GENERAL;
      else frontend_focus = (frontend_focus == CUP_HUB_ACTION_TEAMS || frontend_focus == CUP_HUB_ACTION_BRACKET)
          ? CUP_HUB_ACTION_NEWS : CUP_HUB_ACTION_NEXT;
    } else if (pressed & (COMPETITION_BUTTON_LEFT | COMPETITION_BUTTON_RIGHT)) {
      if (frontend_focus == CUP_HUB_ACTION_NEXT || frontend_focus == CUP_HUB_ACTION_NEWS)
        frontend_focus = frontend_focus == CUP_HUB_ACTION_NEXT ? CUP_HUB_ACTION_NEWS : CUP_HUB_ACTION_NEXT;
      else {
        static const uint32_t row[4] = {CUP_HUB_ACTION_TEAMS,CUP_HUB_ACTION_BRACKET,CUP_HUB_ACTION_GENERAL,CUP_HUB_ACTION_SAVE};
        for (uint32_t i=0;i<4u;i++) if (row[i]==frontend_focus) {
          frontend_focus=row[(i+((pressed & COMPETITION_BUTTON_LEFT) ? 3u : 1u))%4u]; break;
        }
      }
    } else if (pressed & COMPETITION_BUTTON_A) competition_confirm();
    return;
  }
  if (frontend_state == COMPETITION_FRONTEND_LEAGUE_HUB) {
    if (pressed) competition_clear_status();
    if (league_page == LEAGUE_PAGE_TEAMS) {
      const uint32_t count = league_draft.team_count;
      if (!count) return;
      if (pressed & (COMPETITION_BUTTON_LEFT | COMPETITION_BUTTON_RIGHT)) {
        const uint32_t step = count > 4u ? 4u : 1u;
        league_team_slot_focus = (league_team_slot_focus +
            ((pressed & COMPETITION_BUTTON_LEFT) ? count - step : step)) % count;
      } else if (pressed & COMPETITION_BUTTON_UP) {
        league_team_slot_focus = (league_team_slot_focus + count - 1u) % count;
      } else if (pressed & COMPETITION_BUTTON_DOWN) {
        league_team_slot_focus = (league_team_slot_focus + 1u) % count;
      } else if (pressed & COMPETITION_BUTTON_Y) {
        const uint32_t start = ((league_team_slot_focus / 8u + 1u) % ((count + 7u) / 8u)) * 8u;
        league_team_slot_focus = start;
      } else if ((pressed & COMPETITION_BUTTON_A) && league_teams_editing) {
        cup_team_picker_active = 1u;
        cup_team_picker_phase = competition_league_is_custom() ? 1u : 2u;
        cup_team_picker_category = competition_league_is_custom() ? 0u : competition_league_entry()->category_index;
        cup_team_picker_focus = cup_team_picker_scroll = 0u;
      } else if ((pressed & COMPETITION_BUTTON_X) && league_teams_editing) {
        if (!competition_random_fill_league()) competition_set_status("NOT ENOUGH ELIGIBLE TEAMS");
      }
      return;
    }
    if (league_page == LEAGUE_PAGE_TABLE) {
      const uint32_t pages = (league_team_count + ML_TABLE_PAGE_ROWS - 1u) / ML_TABLE_PAGE_ROWS;
      if ((pressed & (COMPETITION_BUTTON_L | COMPETITION_BUTTON_UP)) && league_table_page) league_table_page--;
      else if ((pressed & (COMPETITION_BUTTON_R | COMPETITION_BUTTON_DOWN)) && league_table_page + 1u < pages) league_table_page++;
      else if ((pressed & COMPETITION_BUTTON_Y) && league_tournament.knockout.round_count) {
        league_page = LEAGUE_PAGE_BRACKET;
        league_bracket_round = league_tournament.knockout.active_round < league_tournament.knockout.round_count
            ? league_tournament.knockout.active_round : league_tournament.knockout.round_count - 1u;
        league_bracket_page = 0u;
      }
      return;
    }
    if (league_page == LEAGUE_PAGE_MATCHES || league_page == LEAGUE_PAGE_SCORERS) {
      if (pressed & COMPETITION_BUTTON_X) {
        league_page = league_page == LEAGUE_PAGE_MATCHES ? LEAGUE_PAGE_SCORERS : LEAGUE_PAGE_MATCHES;
        return;
      }
      if (league_page == LEAGUE_PAGE_SCORERS) return;
      if ((pressed & COMPETITION_BUTTON_L) && league_view_matchday) {
        league_view_matchday--; league_schedule_page = 0u;
      } else if ((pressed & COMPETITION_BUTTON_R) && league_view_matchday + 1u < league_tournament.matchday_count) {
        league_view_matchday++; league_schedule_page = 0u;
      } else if ((pressed & COMPETITION_BUTTON_UP) && league_schedule_page) league_schedule_page--;
      else if (pressed & (COMPETITION_BUTTON_DOWN | COMPETITION_BUTTON_Y)) {
        const uint32_t count = league_view_matchday < league_tournament.matchday_count
            ? league_tournament.matchday_fixture_count[league_view_matchday] : 0u;
        if (count) league_schedule_page = (league_schedule_page + 1u) % ((count + 3u) / 4u);
      }
      return;
    }
    if (league_page == LEAGUE_PAGE_BRACKET) {
      const uint32_t rounds = league_tournament.knockout.round_count;
      if ((pressed & COMPETITION_BUTTON_X)) league_page = LEAGUE_PAGE_TABLE;
      else if ((pressed & COMPETITION_BUTTON_L) && league_bracket_round) { league_bracket_round--; league_bracket_page = 0u; }
      else if ((pressed & COMPETITION_BUTTON_R) && league_bracket_round + 1u < rounds) { league_bracket_round++; league_bracket_page = 0u; }
      else if ((pressed & COMPETITION_BUTTON_UP) && league_bracket_page) league_bracket_page--;
      else if (pressed & (COMPETITION_BUTTON_DOWN | COMPETITION_BUTTON_Y)) {
        const uint32_t count = cup_tournament_fixture_count(&league_tournament.knockout, league_bracket_round);
        if (count) league_bracket_page = (league_bracket_page + 1u) % ((count + 1u) / 2u);
      }
      return;
    }
    if (pressed & (COMPETITION_BUTTON_L | COMPETITION_BUTTON_R)) {
      league_news_index = (league_news_index + ((pressed & COMPETITION_BUTTON_L) ? 3u : 1u)) % 4u;
      league_news_elapsed = 0u;
    } else if (pressed & (COMPETITION_BUTTON_UP | COMPETITION_BUTTON_DOWN)) {
      if (frontend_focus == 5u) frontend_focus = 0u;
      else if (frontend_focus == 2u) frontend_focus = 1u;
      else frontend_focus = frontend_focus == 0u || frontend_focus == 4u ? 5u : 2u;
    } else if (pressed & (COMPETITION_BUTTON_LEFT | COMPETITION_BUTTON_RIGHT)) {
      if (frontend_focus == 5u || frontend_focus == 2u) frontend_focus = frontend_focus == 5u ? 2u : 5u;
      else {
        static const uint32_t row[4] = {0u,4u,1u,3u};
        for (uint32_t i=0;i<4u;i++) if (row[i]==frontend_focus) {
          frontend_focus = row[(i + ((pressed & COMPETITION_BUTTON_LEFT) ? 3u : 1u)) % 4u]; break;
        }
      }
    } else if (pressed & COMPETITION_BUTTON_A) competition_confirm();
    return;
  }
  if (pressed & COMPETITION_BUTTON_UP) {
    competition_move_focus(1);
    return;
  }
  if (pressed & COMPETITION_BUTTON_DOWN) {
    competition_move_focus(2);
    return;
  }
  if (pressed & COMPETITION_BUTTON_LEFT) {
    competition_adjust_setting(-1);
    return;
  }
  if (pressed & COMPETITION_BUTTON_RIGHT) {
    competition_adjust_setting(1);
    return;
  }
  if (pressed & COMPETITION_BUTTON_A)
    competition_confirm();
}

uint32_t competition_frontend_take_action(void) {
  const uint32_t action = frontend_pending_action;
  frontend_pending_action = COMPETITION_ACTION_NONE;
  return action;
}

int competition_frontend_take_controller_gate_request(void) {
  const int request = frontend_controller_gate_request != 0;
  frontend_controller_gate_request = 0;
  return request;
}

int competition_frontend_take_input_consumed(void) {
  const int consumed = frontend_input_consumed != 0;
  frontend_input_consumed = 0;
  return consumed;
}
