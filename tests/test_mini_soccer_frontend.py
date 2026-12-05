"""Experimental mode admission and real frontend dispatch; no native payload."""
from pathlib import Path
import os
import re
import shutil
import subprocess

import pytest
from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]


def compiler():
    tool = shutil.which("gcc") or shutil.which("clang")
    if not tool:
        pytest.skip("Host C compiler required")
    return tool


def run_frontend_harness(tmp_path, source):
    (tmp_path / "ue4_hooks.h").write_text(
        (ROOT / "source/ue4_hooks.h").read_text().replace(
            '#include "so_util.h"', 'typedef struct so_module so_module;'))
    shutil.copy2(ROOT / "source/competition_frontend.c", tmp_path / "competition_frontend.c")
    modules = ("competition_entry_draft.c", "cup_tournament.c", "cup_save.c",
               "league_tournament.c", "mini_soccer_competition.c", "league_save.c",
               "mini_soccer_story.c", "mini_soccer_save.c",
               "master_league.c", "master_league_save.c", "master_league_frontend.c",
               "manager_league_dummy.c", "manager_league_client.c", "manager_league_online.c",
               "manager_online_json.c", "manager_online_http.c", "loading_popup.c",
               "manager_league_motion.c", "manager_league_plan.c", "master_league_catalog.c",
               "gameplan_preset.c")
    binary = tmp_path / "frontend.exe"
    tool = compiler()
    clang = "clang" in subprocess.check_output([tool, "--version"], text=True).lower()
    built = subprocess.run([tool, "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
                    *(["-Wno-constant-logical-operand"] if clang else []),
                    "-DPES_MINI_SOCCER_EXPERIMENT=1", "-I", str(tmp_path),
                    "-I", str(ROOT / "source"), "-I", str(ROOT / "tests"),
                    str(source), str(ROOT / "tests/mini_soccer_story_runtime_stub.c"),
                    str(tmp_path / "competition_frontend.c"),
                    *[str(ROOT / "source" / name) for name in modules], "-lm", "-lz", "-o", str(binary)],
                   capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], cwd=tmp_path, check=True)


@pytest.mark.parametrize("enabled", [0, 1])
def test_mode_requires_every_native_capability_and_explicit_selection(tmp_path, enabled):
    source = tmp_path / "policy.c"
    source.write_text(r'''
#include <assert.h>
#include "mini_soccer.h"
int main(void) {
  assert(!mini_soccer_active() && !mini_soccer_available());
  assert(!mini_soccer_begin());
  mini_soccer_set_capability(MINI_SOCCER_CAP_PLAYERS, 1);
  assert(!mini_soccer_begin());
  mini_soccer_set_capability(MINI_SOCCER_CAP_PITCH, 1);
  assert(!mini_soccer_begin());
  mini_soccer_set_capability(MINI_SOCCER_CAP_ARENA, 1);
  assert(!mini_soccer_begin());
  mini_soccer_set_capability(MINI_SOCCER_CAP_INTRO, 1);
  assert(!mini_soccer_begin());
  mini_soccer_set_capability(MINI_SOCCER_CAP_SETPIECES, 1);
  assert(!mini_soccer_begin());
  mini_soccer_set_capability(MINI_SOCCER_CAP_PRESENTATION, 1);
  assert(!mini_soccer_begin());
  mini_soccer_set_capability(MINI_SOCCER_CAP_FENCE, 1);
  assert(mini_soccer_available() == PES_MINI_SOCCER_EXPERIMENT);
  assert(!mini_soccer_active());
  assert(mini_soccer_begin() == PES_MINI_SOCCER_EXPERIMENT);
  assert(mini_soccer_active() == PES_MINI_SOCCER_EXPERIMENT);
  mini_soccer_end();
  assert(!mini_soccer_active());
  assert(mini_soccer_available() == PES_MINI_SOCCER_EXPERIMENT);
  mini_soccer_begin();
  mini_soccer_set_capability(MINI_SOCCER_CAP_PITCH, 0);
  assert(!mini_soccer_active() && !mini_soccer_begin());
  mini_soccer_set_capability(MINI_SOCCER_CAP_PITCH, 1);
  assert(!mini_soccer_active());
  assert(mini_soccer_begin() == PES_MINI_SOCCER_EXPERIMENT);
  mini_soccer_set_capability(MINI_SOCCER_CAP_PLAYERS, 0);
  assert(!mini_soccer_active() && !mini_soccer_begin());
  return 0;
}
''', encoding="utf-8")
    binary = tmp_path / "policy.exe"
    subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    f"-DPES_MINI_SOCCER_EXPERIMENT={enabled}", "-I", str(ROOT / "source"),
                    str(source), str(ROOT / "source/mini_soccer.c"), "-o", str(binary)],
                   check=True, capture_output=True, text=True)
    subprocess.run([str(binary)], check=True)


def test_experimental_menu_dispatch_rejection_retry_and_regular_exhibition(tmp_path):
    # Reuse the established frontend harness's native stubs, without running
    # its full Cup tournament again. The real frontend/competition modules run.
    source = tmp_path / "frontend.c"
    source.write_text(r'''
#define main existing_cup_regression
#include "test_cup_frontend_flow.c"
#undef main
int main(void) {
  competition_frontend_open_match_mode();
  assert(competition_frontend_item_count() == 2u);
  assert(!competition_frontend_item_label(2)[0]);
  competition_frontend_open_mini_modes(0u);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_MODES);
  assert(!strcmp(competition_frontend_title(), "MINI SOCCER"));
  assert(competition_frontend_item_count() == 3u);
  assert(!strcmp(competition_frontend_item_label(0), "EXHIBITION"));
  assert(!strcmp(competition_frontend_item_label(1), "COMPETITION"));
  assert(!strcmp(competition_frontend_item_label(2), "BECOME FOOTBALLER"));
  assert(!competition_frontend_mini_players_open());
  /* Opening Mini cannot also activate its first submenu item. */
  competition_frontend_pad_event(BUTTON_A,BUTTON_A);
  assert(!competition_frontend_mini_players_open());
  competition_frontend_pad_event(0u,0u);
  competition_frontend_pad_event(BUTTON_A,0u);
  assert(competition_frontend_mini_players_open());
  assert(competition_frontend_mini_player_count() == 1);
  assert(!competition_frontend_mini_players_pending());
  assert(!competition_frontend_take_action());
  /* Holding the same A that opened the popup must not enter team selection. */
  competition_frontend_pad_event(BUTTON_A,BUTTON_A);
  assert(!competition_frontend_take_action());
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_SOCCER);
  assert(competition_frontend_mini_players_pending());
  press(BUTTON_A);press(BUTTON_B);press(BUTTON_RIGHT);
  assert(competition_frontend_mini_players_open());
  assert(competition_frontend_mini_player_count() == 1);
  assert(!competition_frontend_take_action());
  competition_frontend_match_action_failed("NATIVE SETUP UNAVAILABLE");
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_MODES);
  assert(competition_frontend_focus() == 0);
  assert(competition_frontend_mini_players_open());
  assert(!competition_frontend_mini_players_pending());
  assert(strstr(competition_frontend_status(), "UNAVAILABLE"));
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_SOCCER);
  competition_frontend_match_action_result(1);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_NONE);
  assert(!competition_frontend_mini_players_open());
  assert(!competition_frontend_mini_players_pending());

  competition_frontend_open_mini_modes(0u);
  press(BUTTON_A);
  press(BUTTON_LEFT);press(BUTTON_LEFT);
  assert(competition_frontend_mini_player_count() == 1);
  press(BUTTON_RIGHT);press(BUTTON_RIGHT);
  assert(competition_frontend_mini_player_count() == 2);
  press(BUTTON_LEFT | BUTTON_RIGHT);
  assert(competition_frontend_mini_player_count() == 2);
  press(BUTTON_UP);
  assert(competition_frontend_mini_player_count() == 1);
  press(BUTTON_DOWN);
  assert(competition_frontend_mini_player_count() == 2);
  /* Analog dead zone, immediate reversal and held-repeat endpoint clamping. */
  competition_frontend_axis_event(0,0,-12000,0,1000);
  assert(competition_frontend_mini_player_count() == 2);
  competition_frontend_axis_event(0,0,-24000,0,1010);
  assert(competition_frontend_mini_player_count() == 1);
  competition_frontend_axis_event(0,0,-24000,0,1400);
  assert(competition_frontend_mini_player_count() == 1);
  competition_frontend_axis_event(0,0,24000,0,1410);
  assert(competition_frontend_mini_player_count() == 2);
  competition_frontend_axis_event(0,0,24000,0,1800);
  assert(competition_frontend_mini_player_count() == 2);
  competition_frontend_axis_event(0,0,0,0,1810);
  press(BUTTON_LEFT);press(BUTTON_RIGHT | BUTTON_A);
  assert(competition_frontend_mini_player_count() == 2);
  assert(!competition_frontend_take_action());
  assert(competition_frontend_focus() == 0);
  press(BUTTON_X);press(BUTTON_Y);press(BUTTON_L);press(BUTTON_R);
  assert(!competition_frontend_take_action());
  press(BUTTON_B | BUTTON_A);
  assert(!competition_frontend_mini_players_open());
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_MODES);
  assert(competition_frontend_focus() == 0 && !competition_frontend_closing());
  assert(!competition_frontend_take_action());
  press(BUTTON_A);
  assert(competition_frontend_mini_players_open());
  assert(competition_frontend_mini_player_count() == 1);
  press(BUTTON_RIGHT);press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_SOCCER_TWO_PLAYER);
  press(BUTTON_A);press(BUTTON_LEFT | BUTTON_B);
  assert(competition_frontend_mini_player_count() == 2);
  assert(!competition_frontend_take_action());
  competition_frontend_match_action_result(0);
  assert(competition_frontend_mini_players_open());
  assert(competition_frontend_mini_player_count() == 2);
  assert(!competition_frontend_mini_players_pending());
  /* The applet's held confirm is discarded on return, just like on entry. */
  competition_frontend_pad_event(BUTTON_A,0);
  competition_frontend_pad_event(BUTTON_A,BUTTON_A);
  assert(!competition_frontend_take_action());
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_SOCCER_TWO_PLAYER);
  competition_frontend_match_action_failed("NATIVE SETUP UNAVAILABLE");
  assert(competition_frontend_mini_player_count() == 2);
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_SOCCER_TWO_PLAYER);
  competition_frontend_match_action_result(1);

  /* Existing non-Mini entries keep their controller gate and return target. */
  competition_frontend_open_match_mode();
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_EXHIBITION);
  competition_frontend_match_action_result(1);
  competition_frontend_open_match_mode();
  press(BUTTON_DOWN);press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_TWO_PLAYER);
  competition_frontend_match_action_result(0);
  assert(competition_frontend_focus() == 1);
  assert(!competition_frontend_mini_players_open());
  competition_frontend_open_mini_modes(0u);
  press(BUTTON_A);press(BUTTON_A);
  assert(competition_frontend_mini_players_pending());
  competition_frontend_close();
  assert(!competition_frontend_mini_players_open());
  assert(!competition_frontend_mini_players_pending());
  assert(!competition_frontend_take_action());
  competition_frontend_finish_close();
  competition_frontend_open_mini_modes(0u);
  press(BUTTON_B);
  assert(competition_frontend_closing());
  competition_frontend_finish_close();
  assert(competition_frontend_state() == COMPETITION_FRONTEND_NONE);
  competition_frontend_open_mini_modes(0u);
  press(BUTTON_A);press(BUTTON_A);
  competition_frontend_open_modes();
  assert(!competition_frontend_mini_players_open());
  return 0;
}
''', encoding="utf-8")
    run_frontend_harness(tmp_path, source)


def test_mini_submodes_club_picker_competition_and_footballer(tmp_path):
    source = tmp_path / "submodes.c"
    source.write_text(r'''
#define main existing_cup_regression
#include "test_cup_frontend_flow.c"
#undef main
#include "manager_club_picker.h"

static MiniSoccerCompetition before;

static void open_mini(void) {
  competition_frontend_close();competition_frontend_finish_close();
  competition_frontend_open_mini_modes(0u);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_MODES);
  assert(!competition_frontend_mini_players_open());
}

static uint32_t choose_first_club(void) {
  assert(competition_frontend_mini_team_picker());
  assert(competition_frontend_cup_team_picker_active());
  assert(competition_frontend_cup_picker_phase() == 1u);
  const uint32_t count = competition_frontend_cup_picker_category_count();
  assert(count == manager_club_category_count() && count > 0u);
  for (uint32_t i = 0u; i < count; i++) {
    const uint32_t category = competition_frontend_cup_picker_category(i);
    assert(manager_club_category(category));
    assert(strncmp(competition_frontend_cup_picker_label(i), "NATIONAL ", 9));
  }
  press(BUTTON_A);
  assert(competition_frontend_cup_picker_phase() == 2u);
  const uint32_t team = competition_frontend_cup_picker_focused_team();
  assert(team && manager_club_team_allowed(team));
  press(BUTTON_A);
  assert(!competition_frontend_mini_team_picker());
  assert(!competition_frontend_cup_team_picker_active());
  assert(competition_frontend_mini_selected_team() == team);
  return team;
}

int main(void) {
  open_mini();press(BUTTON_DOWN);press(BUTTON_A);
  assert(competition_frontend_mini_team_picker());
  assert(!competition_frontend_mini_footballer_picker());
  assert(!competition_frontend_mini_players_open());
  assert(!competition_frontend_take_action());
  uint32_t national = 0u;
  for (uint32_t i = 0u; i < EXHIBITION_TEAM_CATEGORY_COUNT && !national; i++) {
    const ExhibitionTeamCategory *category = &exhibition_team_categories[i];
    if (!strncmp(category->label, "NATIONAL ", 9))
      for (uint32_t j = 0u; j < category->team_count; j++)
        if (!manager_club_team_allowed(category->teams[j])) {
          national = category->teams[j];break;
        }
  }
  assert(national);
  competition_frontend_cup_team_picker_result(national);
  competition_frontend_cup_team_picker_result(0u);
  assert(competition_frontend_mini_team_picker());
  assert(!competition_frontend_mini_competition());
  press(BUTTON_A);press(BUTTON_B);
  assert(competition_frontend_cup_picker_phase() == 1u);
  press(BUTTON_B);
  assert(!competition_frontend_mini_team_picker());
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_MODES);
  assert(competition_frontend_focus() == 1u);
  press(BUTTON_A);
  const uint32_t selected = choose_first_club();
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_COMPETITION);
  assert(!strcmp(competition_frontend_title(), "MINI SOCCER"));
  assert(competition_frontend_item_count() == 1u);
  assert(!strcmp(competition_frontend_item_label(0), "NEXT MATCH"));
  const MiniSoccerCompetition *competition = competition_frontend_mini_competition();
  assert(competition && competition->selected_team == selected);
  assert(competition->league.team_count == 10u && competition->league.active_matchday == 0u);
  for (uint32_t i = 0u; i < 10u; i++)
    assert(manager_club_team_allowed(competition->league.standings[i].team));
  before = *competition;
  press(BUTTON_B);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_MODES);
  assert(competition_frontend_focus() == 1u);
  press(BUTTON_A);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_COMPETITION);
  assert(!memcmp(&before, competition_frontend_mini_competition(), sizeof(before)));

  uint32_t home = 0u, away = 0u;
  assert(competition_frontend_mini_match_teams(&home, &away) && home == selected);
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_COMPETITION);
  competition_frontend_mini_handoff_result(0);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_COMPETITION);
  assert(!competition_frontend_mini_match_active());
  competition_frontend_mini_match_result(home, away, 2u, 0u);
  assert(!memcmp(&before, competition, sizeof(before)));
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_COMPETITION);
  competition_frontend_mini_handoff_result(1);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_NONE);
  assert(competition_frontend_mini_match_active());
  competition_frontend_mini_restore_after_match();
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_COMPETITION);
  assert(strstr(competition_frontend_status(), "NOT FINISHED"));
  assert(!memcmp(&before, competition, sizeof(before)));

  for (uint32_t day = 0u; day < 9u; day++) {
    assert(competition_frontend_mini_match_teams(&home, &away));
    assert(home == selected && away && away != selected);
    press(BUTTON_A);
    assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_COMPETITION);
    competition_frontend_mini_handoff_result(1);
    assert(competition_frontend_mini_match_active());
    competition_frontend_mini_match_result(home, away, 2u, 0u);
    before = *competition;
    competition_frontend_mini_match_result(home, away, 2u, 0u);
    assert(!memcmp(&before, competition, sizeof(before)));
    uint32_t held_home = 0u, held_away = 0u;
    assert(competition_frontend_mini_match_teams(&held_home, &held_away));
    assert(held_home == home && held_away == away);
    competition_frontend_mini_restore_after_match();
    assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_COMPETITION);
    assert(!competition_frontend_mini_match_active());
    assert(competition->league.active_matchday == day + 1u);
    assert(competition->league.standings[0].points == (day + 1u) * 3u);
    assert(!competition_frontend_cup_match_active());
    assert(!competition_frontend_league_match_active());
  }
  assert(mini_soccer_competition_complete(competition));
  assert(mini_soccer_competition_champion(competition) == selected);
  assert(!strcmp(competition_frontend_item_label(0), "NEW SEASON"));
  press(BUTTON_B);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_MODES);
  assert(competition_frontend_focus() == 1u && competition_frontend_mini_competition());

  press(BUTTON_DOWN);press(BUTTON_A);
  assert(mini_soccer_competition_complete(competition_frontend_mini_competition()));
  MiniStoryView story;
  competition_frontend_story_view(&story);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_STORY);
  assert(story.page == MINI_STORY_LANDING && story.focus == 0u);
  press(BUTTON_DOWN);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_SLOTS && story.loading_slot);
  assert(!story.slots[0].occupied && !story.slots[1].occupied && !story.slots[2].occupied);
  press(BUTTON_A);
  assert(strstr(competition_frontend_status(), "SLOT IS EMPTY"));
  press(BUTTON_B);press(BUTTON_UP);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_SLOTS && !story.loading_slot && story.focus == 0u);
  press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_CREATE && !story.ready);
  assert(!competition_frontend_cup_team_picker_active());
  assert(!competition_frontend_take_action());
  press(1u << 7);
  assert(!competition_frontend_take_action());
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_CREATE && story.focus == 0u);
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_STORY_NAME);
  competition_frontend_story_name_result("Ari Pratama");
  for (unsigned row=0; row<6u; ++row) press(BUTTON_DOWN);
  press(BUTTON_A);
  const uint32_t story_team = choose_first_club();
  assert(!competition_frontend_take_action());
  assert(!mini_story_save_exists());
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_SHIRT && story.player.shirt == 28u);
  press(1u << 7);
  assert(!competition_frontend_take_action());
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_SHIRT && story.player.shirt == 28u);
  press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_HUB && story.focus == 0u && story.opponent);
  assert(!competition_frontend_take_action());
  MiniStory saved_story;
  assert(mini_story_load(&saved_story));
  assert(saved_story.season.selected_team == story_team);
  assert(!strcmp(saved_story.player.name, "Ari Pratama"));
  press(BUTTON_Y);
  assert(!competition_frontend_take_action());
  assert(strstr(competition_frontend_status(), "STORY SAVED"));
  press(1u << 7);
  assert(!competition_frontend_take_action());
  press(BUTTON_A);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_TOURNAMENT && !competition_frontend_take_action());
  assert(strstr(competition_frontend_status(), "STORY MATCHES ARE UNAVAILABLE"));
  press(BUTTON_B);press(BUTTON_LEFT);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_QUESTS && story.focus == 0u && story.level_quests[0].target == 3u);
  press(BUTTON_RIGHT);
  competition_frontend_story_view(&story);
  assert(story.focus == 1u && story.level_quests[0].target == 5u);
  press(BUTTON_LEFT);
  competition_frontend_story_view(&story);
  assert(story.focus == 0u);
  press(1u<<5);
  competition_frontend_story_view(&story);
  assert(story.info);
  press(BUTTON_B);press(BUTTON_B);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_HUB && story.focus == 3u);
  competition_frontend_story_set_ready(1);
  press(BUTTON_RIGHT);press(BUTTON_A);press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_STORY_MATCH);
  MiniStoryFixture fixture;
  MiniStoryPlayer story_player;
  assert(competition_frontend_story_fixture(&fixture, &story_player, NULL));
  assert(fixture.home == story_team && fixture.away == story.opponent);
  assert(fixture.week == 1u && fixture.length == 5u && !fixture.starter && fixture.deadline == 55u);
  assert(!strcmp(story_player.name, "Ari Pratama"));
  competition_frontend_story_handoff_result(0);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MINI_STORY);
  assert(!competition_frontend_story_active());
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_STORY_MATCH);
  competition_frontend_story_handoff_result(1);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_NONE);
  const uint16_t actions[MINI_STORY_ACTION_COUNT] = {1u, 5u, 1u, 1u};
  assert(!competition_frontend_story_result(fixture.away, fixture.home, 2u, 1u, 0u, 73u, actions));
  assert(!competition_frontend_story_result(fixture.home, fixture.away, 1u, 1u, 0u, 73u, actions));
  assert(competition_frontend_story_result(fixture.home, fixture.away, 1u, 1u, fixture.home, 73u, actions));
  assert(!competition_frontend_story_result(fixture.home, fixture.away, 1u, 1u, fixture.home, 73u, actions));
  competition_frontend_mini_restore_after_match();
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_RECEIPT && story.xp == 25u && story.quest_reward_xp == 9u && story.result.entry_minute == 73u);
  press(0);
  press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_TOURNAMENT && story.round == 1u && story.cash);
  assert(story.bracket[0].winner == story_team);
  press(BUTTON_B);press(BUTTON_RIGHT);press(BUTTON_RIGHT);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_UPGRADE && story.costs[0] && story.cash > story.costs[0]);
  for (unsigned i=0u;i<4u;++i) press(BUTTON_DOWN);
  competition_frontend_story_view(&story);
  assert(story.focus == MINI_STORY_ACCELERATION);
  for (unsigned i=0u;i<4u;++i) press(BUTTON_UP);
  const unsigned balance = story.cash, cost = story.costs[0], rating = story.ratings[0];
  press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.cash == balance - cost && story.ratings[0] == rating + 1u);
  press(BUTTON_B);press(BUTTON_LEFT);press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_STORY_MATCH);
  assert(competition_frontend_story_fixture(&fixture, NULL, NULL));
  assert(fixture.kind == MINI_STORY_TRAINING && fixture.starter && fixture.length == 3u);
  competition_frontend_story_handoff_result(1);
  assert(fixture.ratings[0] == rating + 1u);
  assert(competition_frontend_story_result(fixture.home, fixture.away, 2u, 1u, 0u, 0u, actions));
  competition_frontend_mini_restore_after_match();
  press(0);press(BUTTON_A);
  press(BUTTON_B);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_SLOTS && story.loading_slot && story.focus == 0u);
  assert(story.slots[0].available && story.slots[0].xp == 33u);
  press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_HUB && story.club == story_team);
  assert(!strcmp(story.player.name, "Ari Pratama"));
  press(BUTTON_B);press(BUTTON_UP);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_SLOTS && !story.loading_slot && story.focus == 1u);
  press(BUTTON_UP);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.replace_confirm && story.focus == 0u);
  press(BUTTON_B);press(BUTTON_UP);press(BUTTON_A);
  competition_frontend_story_name_result("Second Career");
  for (unsigned row=0; row<6u; ++row) press(BUTTON_DOWN);
  press(BUTTON_A);
  choose_first_club();
  press(BUTTON_A);
  assert(mini_story_load_slot(2u, &saved_story));
  assert(!strcmp(saved_story.player.name, "Second Career"));
  assert(!mini_story_slot_exists(1u));
  press(BUTTON_B);press(BUTTON_A);press(BUTTON_UP);press(BUTTON_A);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_HUB && !strcmp(story.player.name, "Second Career"));
  press(BUTTON_B);press(BUTTON_B);press(BUTTON_X);
  competition_frontend_story_view(&story);
  assert(story.page == MINI_STORY_CREATE && !story.player.name[0]);
  assert(mini_story_load(&saved_story) && saved_story.season.selected_team == story_team);
  assert(saved_story.xp == 33u && !strcmp(saved_story.player.name, "Ari Pratama"));
  return 0;
}
''', encoding="utf-8")
    run_frontend_harness(tmp_path, source)


@pytest.mark.parametrize("enabled", [0, 1])
def test_player_count_routes_through_existing_controller_gate(tmp_path, enabled):
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    code = r'''
#include <assert.h>
#include <stdint.h>
#include "mini_soccer.h"
#include "competition_frontend.h"
#define debugPrintf(...) ((void)0)
static uint32_t main_menu_2p_team_selector_exhibition_mode;
static uint32_t exhibition_home_team_id, exhibition_away_team_id;
static unsigned opened, results, failures, gates, prepared, reset_pitch, mini_routes;
static int last_footballer;
static int connected, last_result;
static void scene_runtime_note(const char *area,const char *text) {(void)area;(void)text;}
static void mini_soccer_players_prepare_match(void) {prepared++;}
static void mini_soccer_pitch_reset_scene(void) {reset_pitch++;}
static void mini_soccer_footballer_end(void) {}
static void main_menu_activate_mini_fixture(int footballer) {mini_routes++;last_footballer=footballer;}
static void main_menu_activate_story_bench_test(void) {mini_routes++;}
static void main_menu_activate_story_match(void) {mini_routes++;}
static int main_menu_show_two_controller_support(int preserve) {
  assert(preserve==1);gates++;return connected;
}
static void main_menu_2p_team_selector_open(void) {opened++;}
void competition_frontend_match_action_failed(const char *message) {
  assert(message && *message);failures++;
}
void competition_frontend_match_action_result(int result) {results++;last_result=result;}
'''
    code += function(hooks, "main_menu_activate_match_mode") + r'''
int main(void) {
  main_menu_activate_match_mode(COMPETITION_ACTION_EXHIBITION);
  assert(opened==1 && last_result==1 && main_menu_2p_team_selector_exhibition_mode==1);
  assert(!gates && !mini_soccer_active());
  main_menu_activate_match_mode(COMPETITION_ACTION_TWO_PLAYER);
  assert(opened==1 && last_result==0 && gates==1);
  connected=1;
  main_menu_activate_match_mode(COMPETITION_ACTION_TWO_PLAYER);
  assert(opened==2 && last_result==1 && gates==2);
  assert(!main_menu_2p_team_selector_exhibition_mode);
  assert(exhibition_home_team_id==108 && exhibition_away_team_id==114);
#if PES_MINI_SOCCER_EXPERIMENT
  main_menu_activate_match_mode(COMPETITION_ACTION_MINI_FOOTBALLER);
  assert(mini_routes==1 && last_footballer==1 && opened==2);
  main_menu_activate_match_mode(COMPETITION_ACTION_MINI_COMPETITION);
  assert(mini_routes==2 && last_footballer==0 && opened==2);
  main_menu_activate_match_mode(COMPETITION_ACTION_MINI_SOCCER);
  assert(failures==1 && opened==2 && !mini_soccer_active());
  mini_soccer_set_capability(MINI_SOCCER_CAP_PLAYERS | MINI_SOCCER_CAP_PITCH |
      MINI_SOCCER_CAP_ARENA | MINI_SOCCER_CAP_INTRO | MINI_SOCCER_CAP_SETPIECES |
      MINI_SOCCER_CAP_PRESENTATION | MINI_SOCCER_CAP_FENCE,1);
  main_menu_activate_match_mode(COMPETITION_ACTION_MINI_SOCCER);
  assert(opened==3 && last_result==1 && gates==2 && mini_soccer_active());
  assert(main_menu_2p_team_selector_exhibition_mode==1 && prepared==1 && reset_pitch==1);
  connected=0;
  main_menu_activate_match_mode(COMPETITION_ACTION_MINI_SOCCER_TWO_PLAYER);
  assert(opened==3 && last_result==0 && gates==3 && !mini_soccer_active());
  connected=1;
  main_menu_activate_match_mode(COMPETITION_ACTION_MINI_SOCCER_TWO_PLAYER);
  assert(opened==4 && last_result==1 && gates==4 && mini_soccer_active());
  assert(!main_menu_2p_team_selector_exhibition_mode && prepared==3 && reset_pitch==3);
  main_menu_activate_match_mode(COMPETITION_ACTION_EXHIBITION);
  assert(opened==5 && !mini_soccer_active() && prepared==3 && reset_pitch==3);
#endif
  return 0;
}
'''
    source, binary = tmp_path / "handoff.c", tmp_path / "handoff.exe"
    source.write_text(code, encoding="utf-8")
    built = subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-Wno-unused-function", f"-DPES_MINI_SOCCER_EXPERIMENT={enabled}",
                            "-I", str(ROOT / "source"), str(source),
                            str(ROOT / "source/mini_soccer.c"), "-o", str(binary)],
                           capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], check=True)


def test_native_controller_applet_entry_pairing_cancel_and_kickoff_recovery(tmp_path):
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t Result;
#define R_SUCCEEDED(x) ((x)==0)
#define debugPrintf(...) ((void)0)
enum {PES_VIRTUAL_CURSOR_NONE};
typedef struct {uint8_t r,g,b,a;} HidLaControllerSupportArgColor;
typedef struct {
  struct {int player_count_min,player_count_max,enable_take_over_connection,
    enable_left_justify,enable_permit_joy_dual,enable_single_mode,
    enable_identification_color;} hdr;
  HidLaControllerSupportArgColor identification_color[8];
} HidLaControllerSupportArg;
typedef struct {int player_count;unsigned selected_id;} HidLaControllerSupportResultInfo;
static uint32_t mask,main_menu_controller_active,virtual_cursor_context;
static unsigned applets,updates,focus_calls;
static Result applet_rc;
static int paired;
static uint32_t pes_controller_native_hid_connected_mask(void) {return mask;}
static void pes_controller_native_hid_connection_update(uint32_t x) {updates++;mask=x;}
static void main_menu_apply_focus(unsigned x) {assert(x==2);focus_calls++;}
static void hidLaCreateControllerSupportArg(HidLaControllerSupportArg *arg) {
  memset(arg,0,sizeof(*arg));
}
static Result hidLaShowControllerSupport(HidLaControllerSupportResultInfo *result,
    HidLaControllerSupportArg *arg) {
  applets++;
  assert(arg->hdr.player_count_min==2 && arg->hdr.player_count_max==2);
  assert(arg->hdr.enable_take_over_connection && arg->hdr.enable_left_justify);
  assert(arg->hdr.enable_permit_joy_dual && !arg->hdr.enable_single_mode);
  assert(arg->hdr.enable_identification_color);
  assert(arg->identification_color[0].b==255 && arg->identification_color[1].r==255);
  result->player_count=paired;return applet_rc;
}
'''
    for name in ("main_menu_show_two_controller_support", "main_menu_require_two_controller_slots"):
        code += function(hooks, name) + "\n"
    code += r'''
int main(void) {
  mask=1;virtual_cursor_context=123;applet_rc=1;
  assert(!main_menu_show_two_controller_support(1));
  assert(applets==1 && !updates && !focus_calls && virtual_cursor_context==123);
  applet_rc=0;paired=2;
  assert(main_menu_show_two_controller_support(1));
  assert(applets==2 && updates==1 && mask==3); /* Stale HID sampler recovered. */
  assert(main_menu_require_two_controller_slots(1));
  assert(applets==2); /* No duplicate prompt at Kick Off. */
  assert(main_menu_show_two_controller_support(1));
  assert(applets==3); /* New P2 selection always opens native pairing. */
  applet_rc=1;paired=0;
  assert(!main_menu_show_two_controller_support(1));
  assert(applets==4 && mask==3 && updates==2); /* Cancel despite connected pads. */
  paired=2;
  assert(!main_menu_show_two_controller_support(1)); /* Failed applet is not paired. */
  assert(updates==2);
  applet_rc=0;paired=1;
  assert(!main_menu_show_two_controller_support(1));
  mask=1;paired=2;
  assert(main_menu_require_two_controller_slots(0));
  assert(applets==7 && updates==3 && main_menu_controller_active==1);
  assert(focus_calls==1 && virtual_cursor_context==PES_VIRTUAL_CURSOR_NONE);
  return 0;
}
'''
    source, binary = tmp_path / "controller.c", tmp_path / "controller.exe"
    source.write_text(code, encoding="utf-8")
    built = subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(source), "-o", str(binary)], capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], check=True)


def test_mini_submode_native_handoff_capability_failures_and_cleanup(tmp_path):
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    code = r'''
#include <assert.h>
#include <stdint.h>
#include "mini_soccer.h"
#include "competition_frontend.h"
enum {MAIN_MENU_2P_PREMATCH_BOOT_HUB = 3u};
static uint32_t exhibition_home_team_id, exhibition_away_team_id;
static uint32_t main_menu_2p_team_selector_exhibition_mode, main_menu_2p_prematch_bootstrap_mode;
static uint32_t exhibition_settings_extra_time = 1u, exhibition_settings_penalties = 1u;
static uint32_t local_rematch_session = 1u;
static uint32_t selected = 108u, opponent = 114u;
static unsigned starts, preparations, pitch_resets, failures, footballer_starts;
static unsigned generic_results, competition_results;
static int teams_available = 1, started, footballer_ready, footballer_active;
static int last_competition_result;
static uint64_t armGetSystemTick(void) {return 123456u;}
uint32_t competition_frontend_mini_selected_team(void) {return selected;}
uint32_t competition_frontend_mini_random_opponent(uint32_t team) {
  assert(team == selected);return opponent;
}
int competition_frontend_mini_match_teams(uint32_t *home, uint32_t *away) {
  if (!teams_available) return 0;
  *home = selected;*away = opponent;return 1;
}
void competition_frontend_mini_handoff_result(int opened) {
  competition_results++;last_competition_result = opened;
}
void competition_frontend_match_action_failed(const char *message) {
  assert(message && *message);failures++;
}
void competition_frontend_match_action_result(int opened) {
  assert(opened);generic_results++;
}
static void mini_soccer_footballer_end(void) {footballer_active = 0;}
static int mini_soccer_footballer_begin(uint32_t seed) {
  assert(seed == 123456u);footballer_starts++;
  footballer_active = footballer_ready;return footballer_ready;
}
static void mini_soccer_players_prepare_match(void) {preparations++;}
static void mini_soccer_pitch_reset_scene(void) {pitch_resets++;}
static int main_menu_start_exhibition_match(void) {
  assert(mini_soccer_active());starts++;return started;
}
'''
    code += function(hooks, "main_menu_activate_mini_fixture") + r'''
int main(void) {
  main_menu_activate_mini_fixture(0);
  assert(failures == 1u && !starts && !competition_results);
  teams_available = 0;
  main_menu_activate_mini_fixture(0);
  assert(competition_results == 1u && !last_competition_result && !starts);
  teams_available = 1;
  mini_soccer_set_capability(MINI_SOCCER_CAP_PLAYERS | MINI_SOCCER_CAP_PITCH |
      MINI_SOCCER_CAP_ARENA | MINI_SOCCER_CAP_INTRO | MINI_SOCCER_CAP_SETPIECES |
      MINI_SOCCER_CAP_PRESENTATION | MINI_SOCCER_CAP_FENCE, 1);
  opponent = selected;
  main_menu_activate_mini_fixture(1);
  assert(failures == 2u && !starts && !footballer_starts);
  opponent = 114u;
  main_menu_activate_mini_fixture(1);
  assert(failures == 3u && !starts && footballer_starts == 1u);
  assert(!mini_soccer_active() && !footballer_active);
  footballer_ready = 1;
  main_menu_activate_mini_fixture(1);
  assert(failures == 4u && starts == 1u && !generic_results);
  assert(!mini_soccer_active() && !footballer_active);
  started = 1;
  main_menu_activate_mini_fixture(1);
  assert(starts == 2u && generic_results == 1u && competition_results == 1u);
  assert(mini_soccer_active() && footballer_active);
  assert(exhibition_home_team_id == selected && exhibition_away_team_id == opponent);
  assert(main_menu_2p_team_selector_exhibition_mode == 1u);
  assert(main_menu_2p_prematch_bootstrap_mode == MAIN_MENU_2P_PREMATCH_BOOT_HUB);
  main_menu_activate_mini_fixture(0);
  assert(starts == 3u && generic_results == 1u && competition_results == 2u);
  assert(last_competition_result && mini_soccer_active() && !footballer_active);
  assert(!exhibition_settings_extra_time && !exhibition_settings_penalties);
  assert(!local_rematch_session);
  started = 0;
  main_menu_activate_mini_fixture(0);
  assert(starts == 4u && competition_results == 3u && !last_competition_result);
  assert(!mini_soccer_active() && !footballer_active);
  assert(preparations == 4u && pitch_resets == 4u);
  return 0;
}
'''
    source, binary = tmp_path / "mini-handoff.c", tmp_path / "mini-handoff.exe"
    source.write_text(code, encoding="utf-8")
    built = subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-DPES_MINI_SOCCER_EXPERIMENT=1",
                            "-I", str(ROOT / "source"), str(source),
                            str(ROOT / "source/mini_soccer.c"), "-o", str(binary)],
                           capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], check=True)


def test_rules_modal_preserves_gameplay_owner_and_consumes_hub_inputs(tmp_path):
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    pad = function(hooks, "pes_controller_2p_prematch_hub_pad_event")
    pad = pad[:pad.index("  if (__atomic_load_n(&exhibition_settings_popup_open")]
    pad += "  unblocked_inputs++;\n}\n"
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
#define debugPrintf(...) ((void)0)
enum { MAIN_MENU_INFO_CLOSED, MAIN_MENU_INFO_CREDITS, MAIN_MENU_INFO_TWO_PLAYER,
       MAIN_MENU_INFO_PLAYLIST, MAIN_MENU_INFO_KICKOFF, MAIN_MENU_INFO_MINI_SOCCER };
enum { MATCH_PAUSE_PAGE_ROOT, MATCH_PAUSE_PAGE_GAMEPLAN,
       MATCH_PAUSE_PAGE_SUBSTITUTION, MATCH_PAUSE_PAGE_FORMATION };
enum { MATCH_POSTMATCH_PAGE_GAMEPLAN, MATCH_POSTMATCH_PAGE_SUBSTITUTION,
       MATCH_POSTMATCH_PAGE_FORMATION };
enum { PES_VIRTUAL_CURSOR_NONE };
static uint32_t main_menu_info_popup, main_menu_controller_active, virtual_cursor_context;
static uint32_t main_menu_2p_prematch_hub_input_pending, main_menu_2p_prematch_hub_input_armed[2];
static uint32_t match_pause_custom_active, match_pause_custom_page;
static uint32_t match_postmatch_custom_active, match_postmatch_custom_page;
static uint32_t match_pause_custom_action, match_result_input_action;
static unsigned focus_calls, unblocked_inputs;
static void main_menu_apply_focus(unsigned focus) {(void)focus;focus_calls++;}
static int nx_loading_active(void) {return 0;}
static int pes_controller_2p_prematch_hub_active(void) {return 1;}
'''
    for name in ("pes_controller_mini_soccer_rules_active", "main_menu_info_open",
                 "main_menu_info_close", "pes_controller_custom_info_popup_title",
                 "pes_controller_custom_info_popup_line_count"):
        code += function(hooks, name) + "\n"
    code += pad + r'''
int main(void) {
  for(unsigned owner=0;owner<2;owner++) {
    main_menu_controller_active=owner;
    virtual_cursor_context=123;
    match_pause_custom_active=1;match_postmatch_custom_active=1;
    main_menu_info_open(MAIN_MENU_INFO_MINI_SOCCER);
    assert(main_menu_controller_active==owner && virtual_cursor_context==123);
    assert(pes_controller_mini_soccer_rules_active());
    assert(!strcmp(pes_controller_custom_info_popup_title(), "MINI SOCCER"));
    assert(pes_controller_custom_info_popup_line_count()==5);
    main_menu_2p_prematch_hub_input_armed[0]=1;
    pes_controller_2p_prematch_hub_pad_event(0,1u<<11,0);
    assert(!unblocked_inputs && pes_controller_mini_soccer_rules_active());
    match_pause_custom_action=4;match_result_input_action=4;
    main_menu_2p_prematch_hub_input_pending=3;
    pes_controller_2p_prematch_hub_pad_event(0,1u<<1,0);
    assert(!pes_controller_mini_soccer_rules_active() && !unblocked_inputs);
    assert(!match_pause_custom_action && !match_result_input_action);
    assert(!main_menu_2p_prematch_hub_input_pending && !focus_calls);
    assert(virtual_cursor_context==123);
    pes_controller_2p_prematch_hub_pad_event(0,1u<<1,0);
    assert(!unblocked_inputs);
  }
}
'''
    source, binary = tmp_path / "rules.c", tmp_path / "rules.exe"
    source.write_text(code, encoding="utf-8")
    built = subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(source), "-o", str(binary)], capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], check=True)


@pytest.mark.parametrize("enabled", [None, "1"])
def test_generated_build_command_keeps_experiment_opt_in(enabled):
    bash = shutil.which("bash")
    if not bash:
        pytest.skip("Bash required for generated build command")
    source = (ROOT / "build-wsl.ps1").read_text()
    body = source.split("$buildScript = @'", 1)[1].split("'@", 1)[0]
    select = re.search(r'^lto_jobs=.*$', body, re.M)[0]
    command = body[body.index('make -j"$jobs"'):body.index('\n\ncp pes21_nx.nro')]
    script = ('set -eu\njobs=1\n' + select + '\nlink_build_id=test\n'
              'make(){ printf "%s\\n" "$@"; }\n' + command)
    env = os.environ.copy()
    env.pop("PES21_NX_MINI_SOCCER_EXPERIMENT", None)
    if enabled:
        env["PES21_NX_MINI_SOCCER_EXPERIMENT"] = enabled
    result = subprocess.run([bash, "-c", script], env=env, check=True,
                            capture_output=True, text=True)
    assert f"PES_MINI_SOCCER_EXPERIMENT={enabled or '0'}" in result.stdout.splitlines()
    assert 'PES_MINI_SOCCER_EXPERIMENT ?= 0' in (ROOT / "Makefile").read_text()
    assert '$env:PES21_NX_MINI_SOCCER_EXPERIMENT = $oldMiniSoccerExperiment' in source
