"""The actual hub input prefix must consume a failed-Kick-Off notice."""
from pathlib import Path
import shutil
import subprocess

import pytest

from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]


def test_notice_returns_to_same_hub_and_consumes_press(tmp_path):
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("host C compiler required")
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    # Keep the production input preamble through the modal gate. The sentinel
    # represents any settings/navigation/Play action later in that function.
    pad = function(hooks, "pes_controller_2p_prematch_hub_pad_event")
    pad = pad[:pad.index("  if (__atomic_load_n(&exhibition_settings_popup_open")]
    pad += "  unblocked_inputs++;\n}\n"
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define debugPrintf(...) ((void)0)
enum { MAIN_MENU_INFO_CLOSED, MAIN_MENU_INFO_CREDITS,
       MAIN_MENU_INFO_TWO_PLAYER, MAIN_MENU_INFO_PLAYLIST, MAIN_MENU_INFO_KICKOFF };
enum { MATCH_PAUSE_PAGE_ROOT, MATCH_PAUSE_PAGE_GAMEPLAN,
       MATCH_PAUSE_PAGE_SUBSTITUTION, MATCH_PAUSE_PAGE_FORMATION };
enum { MATCH_POSTMATCH_PAGE_GAMEPLAN, MATCH_POSTMATCH_PAGE_SUBSTITUTION,
       MATCH_POSTMATCH_PAGE_FORMATION };
enum { PES_VIRTUAL_CURSOR_NONE };
static uint32_t main_menu_info_popup, main_menu_controller_active;
static uint32_t virtual_cursor_context, main_menu_2p_prematch_hub_input_pending;
static uint32_t main_menu_2p_prematch_hub_input_armed[2];
static uint32_t match_pause_custom_active, match_pause_custom_page;
static uint32_t match_postmatch_custom_active, match_postmatch_custom_page;
static unsigned focus_calls, last_focus, unblocked_inputs, loading, hub_active=1;
static void main_menu_apply_focus(unsigned focus) { focus_calls++;last_focus=focus; }
static int nx_loading_active(void) { return loading; }
static int pes_controller_2p_prematch_hub_active(void) { return hub_active; }
'''
    for name in ("main_menu_info_open", "main_menu_info_close",
                 "pes_controller_custom_info_popup_active",
                 "pes_controller_custom_info_popup_title",
                 "pes_controller_custom_info_popup_line_count"):
        code += function(hooks, name) + "\n"
    code += pad + r'''
int main(void) {
  /* Opening a failure must not switch ownership to the title menu. */
  for(unsigned owner=0;owner<2;owner++) {
    main_menu_controller_active=owner;
    main_menu_info_open(MAIN_MENU_INFO_KICKOFF);
    assert(main_menu_controller_active==owner && hub_active);
    assert(pes_controller_custom_info_popup_active());
    assert(!strcmp(pes_controller_custom_info_popup_title(),"KICK OFF NOT READY"));
    assert(pes_controller_custom_info_popup_line_count()==3);
    main_menu_info_close();
    assert(!focus_calls && !main_menu_2p_prematch_hub_input_armed[0]);
  }
  /* Either face button dismisses once, never queues Play or hub Back.
   * Held buttons stay gated until the controller returns to neutral. */
  for(unsigned close_bit=0;close_bit<2;close_bit++) {
    unsigned button=1u<<close_bit;
    main_menu_info_open(MAIN_MENU_INFO_KICKOFF);
    main_menu_2p_prematch_hub_input_armed[0]=1;
    for(unsigned bit=2;bit<16;bit++) {
      pes_controller_2p_prematch_hub_pad_event(0,1u<<bit,0);
      assert(main_menu_info_popup==MAIN_MENU_INFO_KICKOFF && !unblocked_inputs);
    }
    pes_controller_2p_prematch_hub_pad_event(1,button,0);
    assert(main_menu_info_popup==MAIN_MENU_INFO_KICKOFF);
    main_menu_2p_prematch_hub_input_pending=5;
    pes_controller_2p_prematch_hub_pad_event(0,button,0);
    assert(!main_menu_info_popup && !focus_calls && !unblocked_inputs);
    assert(!main_menu_2p_prematch_hub_input_pending && hub_active);
    pes_controller_2p_prematch_hub_pad_event(0,button,button);
    pes_controller_2p_prematch_hub_pad_event(0,button,0);
    assert(!unblocked_inputs);
    pes_controller_2p_prematch_hub_pad_event(0,0,button);
    pes_controller_2p_prematch_hub_pad_event(0,button,0);
    assert(unblocked_inputs==1);unblocked_inputs=0;
  }
  main_menu_info_open(MAIN_MENU_INFO_CREDITS);
  assert(main_menu_controller_active==1);
  main_menu_info_close();assert(focus_calls==1 && last_focus==1);
  main_menu_info_open(MAIN_MENU_INFO_PLAYLIST);
  main_menu_info_close();assert(focus_calls==1);
  main_menu_info_open(99);assert(main_menu_info_popup==MAIN_MENU_INFO_CLOSED);
  return 0;
}
'''
    src, exe = tmp_path / "notice.c", tmp_path / "notice.exe"
    src.write_text(code, encoding="utf-8")
    subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
