"""Office automatic entry must wait for the native search-window admission."""
from pathlib import Path
import shutil
import subprocess

import pytest

from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]


def test_office_auto_open_waits_for_native_admission_and_handles_failed_admission(tmp_path):
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("Host C compiler required")
    hooks = (ROOT / "source/ue4_hooks.c").read_text()
    dispatcher = function(hooks, "main_menu_2p_prematch_hub_process_pending")
    start = dispatcher.index("  if (native_office_plan_editor()")
    end = dispatcher.index("\n  }\n", start) + len("\n  }\n")
    # Exact office dispatch block; native uniform handling before it and the
    # ordinary non-office hub dispatcher after it have independent tests.
    source = r'''
#include <assert.h>
#include <stdint.h>
static uint32_t exhibition_hub_squad_state,main_menu_2p_selector_postbootstrap_host;
static unsigned office,hub_active,custom_active,opens,closes,errors,ordinary_ticks;
static unsigned can_open=1;
static int native_office_plan_editor(void){return office!=0;}
static int manager_dummy_plan_editor(void){return office==2;}
static int pes_controller_2p_prematch_hub_active(void){return hub_active;}
static int pes_controller_custom_prematch_gameplan_active(void){return custom_active;}
static int exhibition_gameplan_open_custom(void){opens++;custom_active=can_open;return can_open;}
static void manager_dummy_plan_error(void){assert(office==2);errors++;}
static void ml_frontend_plan_error(void){assert(office==1);errors++;}
static void main_menu_2p_team_selector_close(void){
 assert(main_menu_2p_selector_postbootstrap_host);closes++;hub_active=0;custom_active=0;
}
static void dispatch(void){
''' + dispatcher[start:end] + r'''
 ordinary_ticks++;
}
int main(void){
 for(office=1;office<=2;office++){
  unsigned before=opens,closed=closes,failed=errors;
  hub_active=1;custom_active=0;exhibition_hub_squad_state=0;can_open=1;
  /* Pad updates can precede SearchWindow's completed matching records. */
  for(unsigned frame=0;frame<4;frame++)dispatch();
  assert(opens==before && closes==closed && errors==failed && !custom_active);
  exhibition_hub_squad_state=1;dispatch();
  assert(opens==before+1 && custom_active && closes==closed && errors==failed);
  dispatch();assert(opens==before+1); /* no second initialization of an editor */
  custom_active=0;exhibition_hub_squad_state=2;dispatch();
  assert(opens==before+1 && closes==closed+1 && errors==failed+1 && !hub_active);
  hub_active=1;custom_active=0;exhibition_hub_squad_state=1;can_open=0;dispatch();
  assert(opens==before+2 && closes==closed+2 && errors==failed+2 && !hub_active);
 }
 office=0;hub_active=1;custom_active=0;exhibition_hub_squad_state=0;
 unsigned before=ordinary_ticks;dispatch();assert(ordinary_ticks==before+1);
 return 0;
}
'''
    path = tmp_path / "admission.c"
    path.write_text(source)
    exe = tmp_path / "admission.exe"
    result = subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
        str(path), "-o", str(exe)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(exe)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
