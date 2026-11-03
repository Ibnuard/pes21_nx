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
  assert(competition_frontend_item_count() == 3);
  assert(!strcmp(competition_frontend_item_label(2), "MINI SOCCER 6V6"));
  press(BUTTON_DOWN);press(BUTTON_DOWN);
  assert(competition_frontend_focus() == 2);
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_SOCCER);
  assert(!competition_frontend_take_action());
  competition_frontend_match_action_failed("NATIVE SETUP UNAVAILABLE");
  assert(competition_frontend_state() == COMPETITION_FRONTEND_MATCH_MODE);
  assert(competition_frontend_focus() == 2);
  assert(strstr(competition_frontend_status(), "UNAVAILABLE"));
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_MINI_SOCCER);
  competition_frontend_match_action_result(1);
  assert(competition_frontend_state() == COMPETITION_FRONTEND_NONE);
  competition_frontend_open_match_mode();
  press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_EXHIBITION);
  competition_frontend_match_action_result(1);
  competition_frontend_open_match_mode();
  press(BUTTON_DOWN);press(BUTTON_A);
  assert(competition_frontend_take_action() == COMPETITION_ACTION_TWO_PLAYER);
  competition_frontend_match_action_result(0);
  assert(competition_frontend_focus() == 1);
  return 0;
}
''', encoding="utf-8")
    (tmp_path / "ue4_hooks.h").write_text(
        (ROOT / "source/ue4_hooks.h").read_text().replace(
            '#include "so_util.h"', 'typedef struct so_module so_module;'))
    shutil.copy2(ROOT / "source/competition_frontend.c", tmp_path / "competition_frontend.c")
    modules = ("competition_entry_draft.c", "cup_tournament.c", "cup_save.c",
               "league_tournament.c", "league_save.c", "master_league.c",
               "master_league_save.c", "master_league_frontend.c", "manager_league_dummy.c",
               "manager_league_client.c", "manager_league_online.c", "manager_online_json.c",
               "manager_online_http.c", "loading_popup.c", "manager_league_motion.c",
               "manager_league_plan.c", "master_league_catalog.c", "gameplan_preset.c")
    binary = tmp_path / "frontend.exe"
    tool = compiler()
    clang = "clang" in subprocess.check_output([tool, "--version"], text=True).lower()
    built = subprocess.run([tool, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    *(["-Wno-constant-logical-operand"] if clang else []),
                    "-DPES_MINI_SOCCER_EXPERIMENT=1", "-I", str(tmp_path),
                    "-I", str(ROOT / "source"), "-I", str(ROOT / "tests"),
                    str(source), str(tmp_path / "competition_frontend.c"),
                    *[str(ROOT / "source" / name) for name in modules], "-o", str(binary)],
                   capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], cwd=tmp_path, check=True)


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
    assert(!strcmp(pes_controller_custom_info_popup_title(), "MINI SOCCER 6V6"));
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
