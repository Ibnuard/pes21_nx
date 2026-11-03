"""The live custom editor owns its HID; the hidden native child must stay idle."""
from pathlib import Path
import shutil

import pytest

from test_result_flow import build_and_run


ROOT = Path(__file__).resolve().parents[1]


def test_pause_editor_cannot_also_drive_hidden_native_cursor():
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("host C compiler required")
    shim = (ROOT / "source/android_shim.c").read_text(encoding="utf-8")
    # Execute the actual native-input admission chain, including the higher
    # priority transition/set-play/penalty routes, rather than a copied policy.
    start = shim.index("  if (context_changed)\n    disable_native_pad_bridge();")
    end = shim.index("  else if (custom_postmatch_active)", start)
    route = shim[start:end] + "  else route = 0;\n"
    code = r'''
#include <assert.h>
#include <stdint.h>
typedef uint64_t u64;
typedef struct {int32_t x,y;} Stick;
static int context_changed,set_piece_selector_isolated,inmatch_tutorial_isolated;
static int penalty_active,native_pad_lab_active,cinematic_active;
static int custom_prematch_gameplan_active,gameplan_cursor_active,pause_camera_active;
static int controller_connected=1,controller_connected_p2=1,cursor_connected=1;
static int cursor_context=2,pause_cursor_p2,profile_p1,profile_p2;
static u64 buttons=0x48,buttons_p2=0x84,cursor_buttons,replay_pad_buttons;
static Stick left_stick,right_stick,left_stick_p2,right_stick_p2;
static int route,calls;
static void disable_native_pad_bridge(void){route=1;calls++;}
static void emit_native_lab_pad_input(unsigned p,const Stick*l,const Stick*r,int c,u64 b){
 (void)p;(void)l;(void)r;(void)c;(void)b;route=3;calls++;
}
static void emit_replay_pad_input(int c,u64 b){(void)c;(void)b;route=4;calls++;}
static void emit_virtual_cursor_pad_input(int c,u64 b,int ctx,int profile){
 assert(c && ctx==cursor_context);
 assert(b==(pause_cursor_p2?buttons_p2:buttons));
 assert(profile==(pause_cursor_p2?profile_p2:profile_p1));route=2;calls++;
}
static void poll_native(void){route=0;calls=0;
''' + route + r'''
}
int main(void){
 for(int pad=0;pad<2;pad++)for(int profile=0;profile<3;profile++){
  pause_cursor_p2=pad;profile_p1=profile;profile_p2=2-profile;
  cursor_buttons=pad?buttons_p2:buttons;
  /* Pause's native child continues to publish a cursor heartbeat while
   * hidden. It must never admit another native button stream during drag. */
  gameplan_cursor_active=1;custom_prematch_gameplan_active=1;
  poll_native();assert(route==1 && calls==1);
  custom_prematch_gameplan_active=0;
  poll_native();assert(route==2 && calls==1);
  gameplan_cursor_active=0;custom_prematch_gameplan_active=1;
  poll_native();assert(route==1 && calls==1);
 }
 custom_prematch_gameplan_active=0;gameplan_cursor_active=1;
 context_changed=1;poll_native();assert(route==1);context_changed=0;
 set_piece_selector_isolated=1;poll_native();assert(route==1);set_piece_selector_isolated=0;
 inmatch_tutorial_isolated=1;poll_native();assert(route==1);inmatch_tutorial_isolated=0;
 penalty_active=1;native_pad_lab_active=1;
 poll_native();assert(route==3 && calls==2);
 native_pad_lab_active=0;poll_native();assert(route==1);penalty_active=0;
 cinematic_active=1;poll_native();assert(route==4);cinematic_active=0;
 gameplan_cursor_active=0;pause_camera_active=1;poll_native();assert(route==1);
 return 0;
}
'''
    build_and_run(cc, code)
