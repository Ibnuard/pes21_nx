"""Execute actual Mini general/camera controls with a small native tmpdb stub."""
from pathlib import Path
import re
import shutil

import pytest

from test_gameplan_editor import function
from test_result_flow import build_and_run
from pause_audio_test_support import AUDIO_SUPPORT

ROOT = Path(__file__).resolve().parents[1]


@pytest.mark.parametrize("profiling", [False, True])
def test_mini_settings_mapping_camera_lock_and_ordinary_restore(profiling):
    compiler = shutil.which("gcc")
    if not compiler:
        pytest.skip("Host GCC required for the actual settings function probe")
    source = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    header = (ROOT / "source/ue4_hooks.h").read_text(encoding="utf-8")
    constants = "\n".join(re.findall(r"^#define PES_PAUSE_INPUT_\w+ .*$", header, re.M))
    pages = re.search(r"enum \{\s*PAUSE_SETTINGS_PAGE_GENERAL.*?\};", source, re.S)[0]
    presets = re.search(
        r"typedef struct \{\s*uint8_t native_type;.*?static const PauseCameraPreset "
        r"pause_camera_presets\[\] = \{.*?\};", source, re.S)[0]
    stub = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
#define PESNX_STADIUM_V2_ENABLED 0
static int mini;
static int mini_soccer_active(void) { return mini; }
static int mini_soccer_footballer_active(void) { return 0; }
static int story_settings_locked;
static int pes_controller_story_pause_settings_locked(void) { return story_settings_locked; }
static uint32_t pause_settings_page, pause_settings_focus;
static uint32_t pause_camera_dynamic_wide_custom, pause_camera_stadium_v2;
static uint32_t pause_camera_saved_dynamic_wide_custom, pause_camera_saved_stadium_v2;
static uint32_t pause_camera_saved_valid, pause_camera_revision;
static unsigned char pause_camera_saved_settings[15];
static uint32_t pause_settings_radar, pause_settings_chant=1;
static uint32_t pause_settings_show_replay=1, pause_settings_show_nameplate=1;
static unsigned char manager[80], resident[0x18400];
static void *get_manager(void) { return manager; }
static void *(*exhibition_tmpdb_manager_get_instance)(void)=get_manager;
static unsigned speed_calls, target_calls, replay_calls, volume_calls, volume_kind, chant_calls;
static unsigned camera_calls, applied_type, log_calls;
static float volume_value;
static char last_log[256];
static unsigned char *pause_settings_tmpdb_system(void);
static unsigned char *pause_settings_resident_work(void);
static unsigned char *pause_settings_tmpdb_camera(uint8_t *type);
static void pause_settings_set_game_speed(uint32_t action) {
  ++speed_calls; pause_settings_tmpdb_system()[0x14]=3;
}
static void pause_settings_toggle_next_target(void) {
  ++target_calls; resident[0x47]=!resident[0x47];
}
static void pause_settings_toggle_replay(void) {
  ++replay_calls; pause_settings_show_replay=!pause_settings_show_replay;
}
static int32_t set_volume(uint32_t kind,float value) {
  ++volume_calls; volume_kind=kind; volume_value=value; return 0;
}
static int mini_soccer_presentation_sync(uint32_t enabled) { ++chant_calls; return 1; }
static void pause_settings_apply_camera(void *window) {
  ++camera_calls; applied_type=pause_settings_tmpdb_camera(NULL)[0];
}
static uint64_t perf_trace_now_ns(void) { return 77; }
static void perf_trace_log_line(const char *line) {
  ++log_calls; snprintf(last_log,sizeof(last_log),"%s",line);
}
static void debugPrintf(const char *format,...) {}
static void *match_pause_camera_window=(void*)9;
static uint32_t (*match_pause_camera_update_original)(void*,uint32_t);
static void *(*match_setplay_get_root)(void*);
static void (*match_node_set_alpha)(void*,float);
static uint64_t match_pause_camera_seen_tick, pause_editor_transition_tick;
static uint32_t match_pause_camera_action, live_gameplan_returning_to_pause;
static void (*match_pause_camera_footer)(void*,uint32_t);
static uint64_t armGetSystemTick(void) { return 100; }
'''
    names = (
        "pause_settings_general_index", "pes_controller_pause_settings_editable",
        "pes_controller_pause_settings_count", "pes_controller_pause_settings_label",
        "pause_settings_resident_work", "pause_settings_tmpdb_system",
        "pause_settings_tmpdb_camera", "pause_settings_camera_field",
        "pause_camera_preset_index", "match_pause_camera_page",
        "pes_controller_pause_settings_value", "pause_settings_capture_camera",
        "pause_settings_prepare_match_camera", "pause_settings_restore_camera",
        "pause_settings_adjust_camera", "pause_settings_cycle_camera",
        "pause_settings_adjust_general", "pes_match_pause_camera_update",
    )
    functions = "\n".join(function(source, name) for name in names)
    body = r'''
static void input(uint32_t action) {
  match_pause_camera_action=action;
  pes_match_pause_camera_update((void*)9,0);
}
int main(void) {
  void *resident_ptr=resident;
  memcpy(manager+72,&resident_ptr,sizeof(resident_ptr));
  const char *labels[]={"RADAR","GAME SPEED","NEXT TARGET INDICATOR",
                        "SHOW NAME PLATE","SHOW REPLAY","COMMENTARY VOLUME",
                        "MATCH SFX VOLUME","MENU SFX VOLUME","MUSIC VOLUME"};
  const char *before[]={"OFF","0","ON","ON","ON","100%","100%","100%","100%"};
  const char *after[]={"ON","+1","OFF","OFF","OFF"};
  const uint32_t actions[]={PES_PAUSE_INPUT_LEFT,PES_PAUSE_INPUT_RIGHT,PES_PAUSE_INPUT_DECIDE};
  mini=1; pause_settings_page=PAUSE_SETTINGS_PAGE_GENERAL;
  assert(pes_controller_pause_settings_count()==9);
  for(unsigned p=0;p<2;++p) for(unsigned a=0;a<3;++a) for(unsigned row=0;row<9;++row) {
    pause_settings_radar=0; pause_settings_chant=p;
    pause_audio_test_reset();
    pause_settings_tmpdb_system()[0x14]=2; resident[0x47]=0;
    pause_settings_show_nameplate=pause_settings_show_replay=1;
    speed_calls=target_calls=replay_calls=volume_calls=chant_calls=log_calls=0;
    pause_settings_focus=row;
    for(unsigned i=0;i<9;++i) {
      assert(!strcmp(pes_controller_pause_settings_label(i),labels[i]));
      assert(!strcmp(pes_controller_pause_settings_value(i),before[i]));
    }
    input(actions[a]);
    const char *changed = row < 5 ? after[row] : a == 0 ? "90%" : a == 1 ? "100%" : "0%";
    const unsigned adjusted = a != 1;
    for(unsigned i=0;i<9;++i)
      assert(!strcmp(pes_controller_pause_settings_value(i),i==row?changed:before[i]));
    assert(pause_settings_chant==p && chant_calls==(row==6 && adjusted));
    assert(volume_calls==(row>=5 && adjusted));
    if(row>=5 && adjusted) {
      const unsigned kinds[]={2,3,0,1};
      assert(volume_kind==kinds[row-5]);
      assert(fabsf(volume_value-(a==0?.9f:0.f))<.0001f);
    }
    assert(speed_calls==(row==1) && target_calls==(row==2) && replay_calls==(row==4));
#ifdef PERF_TRACE
    assert(log_calls==1 && strstr(last_log,labels[row]));
#else
    assert(log_calls==0);
#endif
  }
  story_settings_locked=1;
  pause_settings_focus=0;
  const unsigned locked_radar=pause_settings_radar;
  input(PES_PAUSE_INPUT_DECIDE);
  assert(pause_settings_radar==locked_radar);
  for(unsigned i=0;i<5;++i) assert(!pes_controller_pause_settings_editable(i));
  for(unsigned i=5;i<9;++i) assert(pes_controller_pause_settings_editable(i));
  pause_audio_test_reset();
  pause_settings_focus=5;
  input(PES_PAUSE_INPUT_LEFT);
  assert(!strcmp(pes_controller_pause_settings_value(5),"90%"));
  assert(saved_kind==3 && volume_kind==2);
  story_settings_locked=0;
  for(unsigned i=9;i<12;++i) {
    assert(!strcmp(pes_controller_pause_settings_label(i),""));
    assert(!strcmp(pes_controller_pause_settings_value(i),""));
    unsigned calls=volume_calls, chants=chant_calls;
    pause_settings_adjust_general(i,PES_PAUSE_INPUT_DECIDE);
    assert(volume_calls==calls && chant_calls==chants);
  }
  pause_settings_focus=0;
  input(PES_PAUSE_INPUT_UP); assert(pause_settings_focus==8);
  input(PES_PAUSE_INPUT_DOWN); assert(pause_settings_focus==0);
  pause_settings_focus=9; input(0); assert(pause_settings_focus==0);

  // Keep every ordinary preset across Mini, including the custom FootballNX one.
  const unsigned count=sizeof(pause_camera_presets)/sizeof(pause_camera_presets[0]);
  pause_settings_page=PAUSE_SETTINGS_PAGE_CAMERA;
  unsigned char *settings=pause_settings_tmpdb_camera(NULL);
  for(unsigned preset=0;preset<count;++preset) {
    mini=0;
    for(unsigned i=0;i<15;++i) settings[i]=(unsigned char)(30+i);
    settings[0]=pause_camera_presets[preset].native_type;
    pause_camera_dynamic_wide_custom=pause_camera_presets[preset].dynamic_wide_custom;
    pause_camera_stadium_v2=pause_camera_presets[preset].stadium_v2;
    pause_settings_capture_camera();
    unsigned char saved[15]; memcpy(saved,pause_camera_saved_settings,15);
    const unsigned saved_custom=pause_camera_saved_dynamic_wide_custom;
    const unsigned saved_stadium=pause_camera_saved_stadium_v2;

    mini=1;
    for(unsigned i=1;i<15;++i) settings[i]=(unsigned char)(60+i);
    pause_settings_prepare_match_camera();
    assert(settings[0]==5 && pause_camera_dynamic_wide_custom==0 && pause_camera_stadium_v2==0);
    assert(!memcmp(saved,pause_camera_saved_settings,15));
    assert(saved_custom==pause_camera_saved_dynamic_wide_custom && saved_stadium==pause_camera_saved_stadium_v2);
    for(unsigned i=1;i<15;++i) assert(settings[i]==60+i);
    assert(pes_controller_pause_settings_count()==1);
    assert(!strcmp(pes_controller_pause_settings_label(0),"CAMERA TYPE"));
    assert(!strcmp(pes_controller_pause_settings_value(0),"DYNAMIC WIDE"));
    unsigned available=99;
    assert(match_pause_camera_page((void*)9,&available)==0 && available==1);
    for(unsigned a=0;a<3;++a) {
      const unsigned previous_calls=camera_calls;
      for(unsigned f=0;f<4;++f) pause_settings_adjust_camera((void*)9,f,actions[a]);
      pause_settings_cycle_camera((void*)9,actions[a]);
      pause_settings_focus=3; input(actions[a]);
      assert(pause_settings_focus==0 && camera_calls==previous_calls);
      assert(settings[0]==5 && pause_camera_dynamic_wide_custom==0);
    }
    input(PES_PAUSE_INPUT_UP); assert(pause_settings_focus==0);
    input(PES_PAUSE_INPUT_DOWN); assert(pause_settings_focus==0);

    // Native pause re-entry cannot re-enable an old camera behind the label.
    settings[0]=2; pause_camera_dynamic_wide_custom=pause_camera_stadium_v2=1;
    pause_settings_restore_camera((void*)9);
    assert(applied_type==5 && settings[0]==5);
    assert(!pause_camera_dynamic_wide_custom && !pause_camera_stadium_v2);
    assert(!memcmp(saved,pause_camera_saved_settings,15));

    mini=0;
    pause_settings_prepare_match_camera();
    assert(settings[0]==pause_camera_presets[preset].native_type);
    assert(pause_camera_dynamic_wide_custom==saved_custom && pause_camera_stadium_v2==saved_stadium);
    for(unsigned i=1;i<15;++i) assert(settings[i]==60+i);
    available=0; assert(match_pause_camera_page((void*)9,&available)==preset && available==count);
  }
  mini=0; pause_settings_page=PAUSE_SETTINGS_PAGE_GENERAL;
  assert(pes_controller_pause_settings_count()==10);
  assert(!strcmp(pes_controller_pause_settings_label(5),"CHANT SFX"));
  assert(!strcmp(pes_controller_pause_settings_label(6),"COMMENTARY VOLUME"));
  return 0;
}
'''
    build_and_run(compiler, ("#define PERF_TRACE\n" if profiling else "")
                  + constants + "\n" + pages + stub + AUDIO_SUPPORT + presets + functions + body)
