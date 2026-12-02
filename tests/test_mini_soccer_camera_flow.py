"""Native camera wrapper handoff and ordinary-mode preference isolation."""
from pathlib import Path
import subprocess

from test_gameplan_editor import function
from test_mini_soccer_frontend import compiler

ROOT = Path(__file__).resolve().parents[1]


def test_locked_player_camera_survives_conversion_and_preserves_normal_preference(tmp_path):
    hooks = (ROOT / "source/ue4_hooks.c").read_text()
    footballer = (ROOT / "source/mini_soccer_footballer.inc").read_text()
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
#define debugPrintf(...) ((void)0)
static int mini, player;
static int mini_soccer_active(void) {return mini;}
static int mini_soccer_footballer_active(void) {return mini && player;}
typedef struct {uint32_t native_type,dynamic_wide_custom,stadium_v2;} PauseCameraPreset;
static const PauseCameraPreset pause_camera_presets[]={{5,0,0},{3,0,0}};
static uint32_t pause_camera_saved_valid=1, pause_camera_dynamic_wide_custom;
static uint32_t pause_camera_saved_dynamic_wide_custom, pause_camera_saved_stadium_v2;
static uint32_t pause_camera_stadium_v2,pause_camera_revision,applied,converted;
static unsigned char settings[16],pause_camera_saved_settings[16]={3};
static unsigned char *pause_settings_tmpdb_camera(void *unused) {(void)unused;return settings;}
static uint32_t pause_camera_preset_index(uint32_t type,uint32_t custom,uint32_t stadium) {
  (void)custom;(void)stadium;assert(type==3);return 1;
}
static void pause_settings_apply_camera(void *window) {(void)window;applied++;}
static void native_convert(void *dst,const void *src,void *resident) {
  (void)src;(void)resident;converted++;memset(dst,0xa5,16);
}
static void (*pause_set_tmpdb_camera_original)(void*,const void*,void*)=native_convert;
'''
    for name in ("pause_settings_capture_camera", "pause_settings_prepare_match_camera",
                 "pause_settings_restore_camera"):
        code += function(hooks, name) + "\n"
    code += function(footballer, "mini_soccer_footballer_camera_settings") + "\n"
    code += function(hooks, "pause_set_tmpdb_camera_settings") + r'''
int main(void) {
  unsigned char camera[16];
  for(unsigned pass=0;pass<4;pass++) {
    mini=pass==1 || pass==2;player=pass==2;
    memset(settings,0xa5,sizeof(settings));
    pause_settings_prepare_match_camera();
    assert(settings[0]==(player?10:mini?5:3));
    if(player)assert(settings[1]==1);
    assert(pause_camera_saved_settings[0]==3);
    pause_set_tmpdb_camera_settings(camera,settings,NULL);
    assert(converted==pass+1);
    for(unsigned i=0;i<16;i++) {
      const int type=i==0 || i==6 || i==11;
      const int target=i==1 || i==7 || i==12;
      assert(camera[i]==(player && type?4:player && target?1:0xa5));
    }
    pause_settings_restore_camera(NULL);
    assert(applied==pass+1 && settings[0]==(player?10:mini?5:3));
    assert(pause_camera_saved_settings[0]==3);
  }
  assert(pause_camera_revision==4);
  return 0;
}
'''
    source, binary = tmp_path / "camera.c", tmp_path / "camera.exe"
    source.write_text(code)
    built = subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(source), "-o", str(binary)], capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], check=True)
