"""Exercise the real seven-player editor/input path with bounded SquadData stubs."""
from pathlib import Path
import shutil
import subprocess
import re

import pytest
import test_gameplan_editor as editor

ROOT = Path(__file__).resolve().parents[1]


def test_two_pad_editor_shapes_drag_tactics_and_reopen(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required")
    editor.GameplanEditorTests.setUpClass()
    try:
        source = (Path(editor.GameplanEditorTests.temp.name) / "gameplan-test.c").read_text()
    finally:
        editor.GameplanEditorTests.doClassCleanups()
    hooks = (ROOT / "source/ue4_hooks.c").read_text()
    source = source[:source.index("static uint32_t previous[2];")]
    source = "static int story_gameplan_locked;\n" + source.replace(
        "static int pes_controller_story_gameplan_locked(void) {return 0;}",
        "static int pes_controller_story_gameplan_locked(void) {return story_gameplan_locked;}")
    source = source.replace(
        "#define prematch_formation_presets fnx_gameplan_shapes\n"
        "#define PREMATCH_FORMATION_PRESET_COUNT FNX_GAMEPLAN_SHAPE_COUNT\n"
        "#define PREMATCH_ACTIVE_PLAYER_COUNT 11u",
        '#include "mini_soccer_gameplan.h"\n'
        "#define prematch_formation_presets (mini_soccer_active() ? mini_soccer_shapes : fnx_gameplan_shapes)\n"
        "#define PREMATCH_FORMATION_PRESET_COUNT (mini_soccer_active() ? MINI_SOCCER_SHAPE_COUNT : FNX_GAMEPLAN_SHAPE_COUNT)\n"
        "#define PREMATCH_ACTIVE_PLAYER_COUNT (mini_soccer_active() ? MINI_SOCCER_PLAYERS_PER_SIDE : 11u)")
    # Reuse the native formation memory/stats stubs; execute the production
    # root routing, tactic mutation and compact-pitch handoff, not copies.
    root_support = r'''
static uint32_t pause_editor_transition_tick, live_gameplan_returning_to_pause;
static uint64_t match_gameplan_seen_tick;
static uint32_t exhibition_gameplan_custom_active, main_menu_2p_selector_postbootstrap_host;
static uint32_t main_menu_2p_prematch_hub_input_armed[2];
static unsigned published, footer_calls;
static void live_gameplan_lock_substitutions(uint32_t side,int commit) {}
static void live_gameplan_cancel_portraits(void) {}
static void mock_footer(void *window,uint32_t action) { ++footer_calls; }
static void (*live_gameplan_footer)(void *,uint32_t)=mock_footer;
static int manager_dummy_plan_editor(void) { return 0; }
static void main_menu_2p_team_selector_close(void) {}
static void exhibition_publish_prepared_matchplan(void) { ++published; }
static void main_menu_2p_prematch_hub_cache_lineups(void) {}
static void prematch_gameplan_refresh_preset_slots(uint32_t side) {}
static uint32_t live_gameplan_open_requested;
static TmpdbMatchPlanSettingsValue (*match_squad_data_get_settings)(void *);
static uint32_t (*match_squad_data_get_tactics)(void *);
static void (*match_squad_data_set_tactics)(void *,uint32_t);
static void (*match_squad_data_set_settings)(void *,const void *);
static uint32_t mock_tactics[2];
static uint32_t mock_get_tactics(void *squad) { return mock_tactics[squad==&mock_squads[1]]; }
static void mock_set_tactics(void *squad,uint32_t tactic) { mock_tactics[squad==&mock_squads[1]]=tactic; }
static void mock_set_settings(void *squad,const void *settings) {}
static int prematch_gameplan_save_and_refresh(uint32_t side);
'''
    source = source.replace(editor.function(source, "prematch_gameplan_toggle_formation_setting"),
        root_support + editor.function(hooks, "prematch_gameplan_toggle_formation_setting"))
    source = source.replace(editor.function(source, "prematch_gameplan_process_root"),
        editor.function(hooks, "prematch_gameplan_process_root"))
    anchor = "static int prematch_gameplan_save_and_refresh(uint32_t side) {"
    source = source.replace(anchor, editor.function(hooks, "mini_soccer_capture_squad_plan") + "\n" + anchor)
    anchor = "static void exhibition_gameplan_process_pending(void) {"
    source = source.replace(anchor, editor.function(hooks, "prematch_gameplan_process_tactic") + "\n" + anchor)
    # Keep the production pad bridge helpers (tap/hold/release) from the shared suite.
    cases = (ROOT / "tests/gameplan_editor_cases.inc").read_text()
    source += "\nstatic uint32_t previous[2];\n" + cases[cases.index("static void sample("):cases.index("static void test_tap(")]
    source += r'''
static void setup_mini(void);
int main(void) {
  setup_mini();
  uint8_t duties[52];for(unsigned i=0;i<52;i++)duties[i]=255u;
  for(unsigned i=0;i<18;i++)duties[i]=17-i;
  duties[40]=17-7;duties[41]=17-1;duties[46]=17-3;duties[49]=17-2;
  duties[50]=1;duties[51]=1;
  assert(mini_soccer_normalize_duties(duties));
  assert(duties[40]==10 && duties[41]==7 && duties[46]==255 && duties[49]==15);
  assert(!duties[50] && !duties[51] && !mini_soccer_normalize_duties(duties));
  PrematchGameplanSide *a=&exhibition_gameplan_sides[0],*b=&exhibition_gameplan_sides[1];
  for(unsigned i=0;i<9;i++) {
    tap(0,PES_GAMEPLAN_BUTTON_UP);
    assert(a->page==PES_PREMATCH_GAMEPLAN_PAGE_ROOT && a->root_focus<4u);
    assert(a->selected_area==PREMATCH_GAMEPLAN_NO_SELECTION && !a->position_dragging);
  }
  a->root_focus=0;tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(a->page==PES_PREMATCH_GAMEPLAN_PAGE_SUBSTITUTE && b->page==PES_PREMATCH_GAMEPLAN_PAGE_ROOT);
  a->field_focus=3;const unsigned slot=mini_soccer_plan_slots[3];
  const uint8_t old_depth=mock_position(&mock_squads[0].formation[0],slot,0)[0];
  const TmpdbFormationValue other=mock_squads[1].formation[0];
  begin_drag(0);sample(0,PES_GAMEPLAN_BUTTON_A,0,-1);tick(150);
  sample(0,0,0,0);tick(16);
  assert(mock_position(&mock_squads[0].formation[0],slot,0)[0]>old_depth);
  assert(!memcmp(&other,&mock_squads[1].formation[0],sizeof(other)));
  assert(mock_squads[0].saved && !a->position_dragging);
  tap(0,PES_GAMEPLAN_BUTTON_B);assert(a->page==PES_PREMATCH_GAMEPLAN_PAGE_ROOT);
  a->root_focus=1;tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(a->formation_picker_open && pes_controller_custom_prematch_gameplan_formation_row_count(0)==4);
  assert(pes_controller_custom_prematch_gameplan_formation_scroll(0)==0);
  a->formation_picker_focus=1;tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(a->page==PES_PREMATCH_GAMEPLAN_PAGE_ROOT && !strcmp(a->formation_label,"3-2-1"));
  assert(!strcmp(b->formation_label,"2-3-1"));
  tap(0,PES_GAMEPLAN_BUTTON_A);a->formation_picker_focus=2;tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(!strcmp(a->formation_label,"2-2-2"));
  tap(0,PES_GAMEPLAN_BUTTON_A);a->formation_picker_focus=3;tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(!strcmp(a->formation_label,"2-3-1"));
  a->root_focus=2;tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(a->page==PES_PREMATCH_GAMEPLAN_PAGE_TACTIC);
  tap(0,PES_GAMEPLAN_BUTTON_A);assert(a->tactics==1 && !b->tactics);
  tap(0,PES_GAMEPLAN_BUTTON_DOWN);tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(a->formation_focus==0 && !a->tactics);
  assert(!a->settings.bytes[51] && !b->settings.bytes[51]);
  tap(0,PES_GAMEPLAN_BUTTON_B);
  b->root_focus=0;tap(1,PES_GAMEPLAN_BUTTON_A);
  assert(b->page==PES_PREMATCH_GAMEPLAN_PAGE_SUBSTITUTE);
  b->substitute_area=PES_PREMATCH_GAMEPLAN_AREA_BENCH;b->bench_focus=9;
  tap(1,PES_GAMEPLAN_BUTTON_DOWN);assert(b->bench_focus==10);
  tap(1,PES_GAMEPLAN_BUTTON_B);assert(b->page==PES_PREMATCH_GAMEPLAN_PAGE_ROOT);
  // Live Tactic is enabled although the ordinary live Preset action is locked.
  live_gameplan_window=(void*)1;b->root_focus=2;tap(1,PES_GAMEPLAN_BUTTON_A);
  assert(b->page==PES_PREMATCH_GAMEPLAN_PAGE_TACTIC);
  tap(1,PES_GAMEPLAN_BUTTON_B);live_gameplan_window=NULL;
  const TmpdbFormationValue saved=mock_squads[0].formation[0];
  tap(0,PES_GAMEPLAN_BUTTON_B);assert(published==1);
  prematch_gameplan_refresh_side(0);a->root_focus=0;tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(a->page==PES_PREMATCH_GAMEPLAN_PAGE_SUBSTITUTE);
  assert(!memcmp(&saved,&mock_squads[0].formation[0],sizeof(saved)));
  story_gameplan_locked=1;
  a->page=PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
  a->root_focus=0;
  a->waiting=0;
  live_gameplan_window=(void*)1;
  match_gameplan_seen_tick=1u;
  tap(0,PES_GAMEPLAN_BUTTON_A);
  assert(a->page==PES_PREMATCH_GAMEPLAN_PAGE_ROOT);
  tap(1,PES_GAMEPLAN_BUTTON_B);
  assert(!footer_calls);
  tap(0,PES_GAMEPLAN_BUTTON_B);
  assert(footer_calls==1 && published==1 && !match_gameplan_seen_tick);
  mini_soccer_end();assert(PREMATCH_ACTIVE_PLAYER_COUNT==11u && PREMATCH_FORMATION_PRESET_COUNT==10u);
  return 0;
}
'''
    # Execute roster refresh itself: native IsStarting still reports eleven.
    # This catches a mask accidentally wired to a legacy editor instead of
    # the paired editor, and checks the real seven-field/eleven-bench sort.
    declarations = []
    for name in (
        "exhibition_squad_data_get_player_count", "exhibition_squad_data_get_player_by_index",
        "match_squad_data_get_order_no", "match_squad_data_get_member_id", "match_squad_data_is_starting",
        "match_squad_data_get_tmpdb_player", "match_tmpdb_player_get_name", "live_squad_player_get_player",
        "exhibition_get_player_overall", "match_tmpdb_player_get_data", "match_squad_data_get_team_power",
        "match_squad_data_calc_chemistry",
    ):
        if re.search(r"\(\*" + name + r"\)", source):
            continue
        match = re.search(r"(?m)^static [^\n]*\(\*" + name + r"\)\([^;]+;", hooks)
        assert match, name
        declarations.append(match.group())
    moved = []
    for name in ("live_gameplan_open_requested", "match_squad_data_get_settings", "match_squad_data_get_tactics"):
        match = re.search(r"(?m)^static [^\n]*\b" + name + r"\b[^;]*;", source)
        assert match, name
        moved.append(match.group())
        source = source[:match.start()] + source[match.end():]
    source = source.replace("  uint32_t saved;", "  TmpdbMatchPlanSettingsValue settings;\n  uint32_t saved;")
    source = source.replace("static void mock_set_settings(void *squad,const void *settings) {}",
        "static void mock_set_settings(void *squad,const void *settings) { memcpy(&((MockSquad*)squad)->settings,settings,sizeof(TmpdbMatchPlanSettingsValue)); }")
    support = "\n".join(declarations + moved) + r'''
#include "competition_frontend.h"
#define PES_GAMEPLAN_PORTRAIT_STORY UINT32_MAX
static int mini_story_match_card(uint32_t side, uint32_t order, uint32_t member, MiniStoryPlayer *player) { return 0; }
void competition_frontend_story_view(MiniStoryView *view) { memset(view,0,sizeof(*view)); }
static void mini_soccer_capture_squad_plan(uint32_t side,void *squad);
static void live_gameplan_lock_substitutions(uint32_t side,int commit);
static void live_gameplan_project_reservations(PrematchGameplanSide *s) {}
static uint8_t mock_players[2][18][32];
static uint32_t mock_count(void *squad) { return 18u; }
static void *mock_at(void *squad,const uint32_t *index) { return mock_players[squad==&mock_squads[1]][*index]; }
static uint32_t mock_order(void *squad,const void *id) { return ((const uint8_t*)id)[0]; }
static uint32_t mock_starting(void *squad,const void *id) { return mock_order(squad,id)<11u; }
static TmpdbMatchPlanSettingsValue mock_settings(void *squad) { return ((const MockSquad*)squad)->settings; }
static void *prematch_gameplan_resolve_squad(uint32_t side) { return &mock_squads[side]; }
static uint32_t (*match_player_id_without_data_flag)(uint32_t);
static uint32_t prematch_gameplan_portrait_id(void *player,const void *id) { return 0; }
static uint32_t exhibition_player_overall(void *player,const uint32_t *role,uint32_t mode) { return 60; }
'''
    support += "\n" + "\n".join(editor.function(hooks, name) for name in (
        "match_player_data_id", "match_tmpdb_player_raw_data_id",
        "prematch_gameplan_sort_players", "prematch_gameplan_stabilize_pitch_layout",
        "prematch_gameplan_team_spirit", "prematch_gameplan_refresh_side"))
    source = source.replace(editor.function(source, "prematch_gameplan_refresh_side"), support)
    # Bootstrap from an ordinary eleven-player 4-3-3 through the real seeder.
    source = source.replace("static void setup_mini(void);",
        editor.function(hooks, "mini_soccer_seed_squad_plans") + r'''
static void setup_mini(void) {
  mini_soccer_set_capability(MINI_SOCCER_REQUIRED_CAPS,1);assert(mini_soccer_begin());
  match_squad_data_get_formation=mock_get_formation;match_squad_data_set_formation=mock_set_formation;
  match_formation_copy_assign=mock_copy_formation;match_formation_get_position=mock_position;
  match_formation_set_position=mock_set_position;match_formation_get_role=mock_role;
  match_formation_set_role=mock_set_role;match_squad_data_set_player_role_position=mock_set_player_role;
  match_squad_data_get_tactics=mock_get_tactics;match_squad_data_set_tactics=mock_set_tactics;
  match_squad_data_set_settings=mock_set_settings;
  exhibition_squad_data_get_player_count=mock_count;exhibition_squad_data_get_player_by_index=mock_at;
  match_squad_data_get_order_no=mock_order;match_squad_data_get_member_id=mock_order;
  match_squad_data_is_starting=mock_starting;match_squad_data_get_settings=mock_settings;
  for(unsigned side=0;side<2;side++) {
    prematch_gameplan_reset_side(&exhibition_gameplan_sides[side]);
    memset(&mock_squads[side].settings,255,sizeof(mock_squads[side].settings));
    for(unsigned i=0;i<18;i++){mock_players[side][i][0]=i;mock_squads[side].settings.bytes[i]=i;}
    mock_squads[side].settings.bytes[50]=mock_squads[side].settings.bytes[51]=0;
    for(unsigned i=0;i<11;i++) {
      const FnxGameplanShape *p=&fnx_gameplan_shapes[0];uint8_t pos[]={p->y[i],p->x[i]};
      mock_set_position(&mock_squads[side].formation[0],i,pos,0);
      mock_set_role(&mock_squads[side].formation[0],i,p->role[i],0);
    }
    mock_squads[side].formation[1]=mock_squads[side].formation[0];
  }
  assert(mini_soccer_seed_squad_plans());
  for(unsigned side=0;side<2;side++) {
    prematch_gameplan_refresh_side(side);
    PrematchGameplanSide *s=&exhibition_gameplan_sides[side];
    assert(s->field_count==7 && s->bench_count==11 && !strcmp(s->formation_label,"2-3-1"));
    assert(prematch_gameplan_nth_player(s,0,0)->order_no==11);
    assert(prematch_gameplan_nth_player(s,0,7)->order_no==1);
    assert(mock_squads[side].saved==1 && s->default_formation_valid);
    previous[side]=PES_GAMEPLAN_BUTTON_CONNECTED;
    pes_controller_custom_prematch_gameplan_pad_event(side,previous[side],0,0,0);
  }
}
''')
    cfile = tmp_path / "mini-editor.c"
    cfile.write_text(source)
    binary = tmp_path / "mini-editor.exe"
    result = subprocess.run([compiler, "-std=c11", "-DPES_MINI_SOCCER_EXPERIMENT=1",
        "-I", str(ROOT / "source"), str(cfile), str(ROOT / "source/mini_soccer.c"),
        "-lm", "-o", str(binary)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(binary)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
