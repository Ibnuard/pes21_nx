"""Execute loading ownership, native handoff and the production PCM lease."""
from pathlib import Path

import test_custom_playlist_v120 as playlist
from test_custom_playlist_native_v120 import run_c
from test_custom_playlist_native_v121 import HARNESS, run_adapter
from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]
SCENE_STUBS = r'''
#define PES_MOBILE_CONTROL_UNKNOWN 0
#define COMPETITION_FRONTEND_NONE 0
#define MAIN_MENU_2P_TRANSITION_NONE 0u
#define MAIN_MENU_2P_TRANSITION_LOADING 1u
#define MAIN_MENU_2P_TRANSITION_VS 2u
#define debugPrintf(...) ((void)0)
static unsigned main_menu_2p_transition_active,main_menu_2p_transition_kind,kickoff_loading_armed;
static int main_menu,frontend,selector,hub,control,pause_scene,result_scene;
static uint64_t stamp;
static int pes_main_menu_controller_active(void){return main_menu;}
static int competition_frontend_state(void){return frontend;}
static int pes_controller_2p_team_selector_active(void){return selector;}
static int pes_controller_2p_prematch_hub_active(void){return hub;}
static int pes_controller_2p_transition_active(void){return main_menu_2p_transition_active;}
static int pes_mobile_control_active_mode(void){return control;}
static int pes_controller_pause_skin_active(void){return pause_scene;}
static int pes_controller_match_result_skin(void){return result_scene;}
static uint64_t scene_runtime_ms(void){return stamp;}
'''


def test_selector_loading_hub_vs_and_actual_match_keep_one_music_owner(tmp_path):
    hooks = (ROOT / "source/ue4_hooks.c").read_text()
    policy = function(hooks, "custom_playlist_scene_mode")
    reveal = function(hooks, "kickoff_loading_reveal")
    adapter = (ROOT / "source/custom_playlist_native.inc").read_text().split(
        "static void custom_playlist_native_install")[0]
    run_c(tmp_path, HARNESS + SCENE_STUBS + policy + reveal + adapter + r'''
static void tick(uint64_t now){
 stamp=now;custom_playlist_native_tick(custom_playlist_scene_mode(0),now);
}
int main(void){
 playlist_native_acf_registered=acf_registered;playlist_native_mute=mute;
 playlist_native_is_muted=is_muted;playlist_native_volume=volume;ready=1;
 main_menu=1;tick(1000);assert(audible&&muted&&mute_calls==1);
 main_menu=0;selector=1;tick(1100);assert(audible&&muted);
 /* Both visible menu owners retire before the hub has been constructed. */
 selector=0;main_menu_2p_transition_active=1;
 main_menu_2p_transition_kind=MAIN_MENU_2P_TRANSITION_LOADING;
 assert(custom_playlist_scene_mode(0)==CUSTOM_PLAYLIST_SCENE_LOADING);
 for(uint64_t now=1200;now<6200;now+=100)tick(now);
 assert(audible&&muted&&mute_calls==1&&volume_calls==2&&!notes);
 hub=1;main_menu_2p_transition_active=0;main_menu_2p_transition_kind=0;
 tick(6200);assert(menu==CUSTOM_PLAYLIST_SCENE_MENU&&audible&&muted);
 /* Play closes the hub, but the VS cover remains an audio owner. */
 hub=0;main_menu_2p_transition_active=1;main_menu_2p_transition_kind=MAIN_MENU_2P_TRANSITION_VS;
 kickoff_loading_armed=1;control=1;
 for(uint64_t now=6300;now<12300;now+=100)tick(now);
 assert(menu==CUSTOM_PLAYLIST_SCENE_LOADING&&audible&&muted&&mute_calls==1&&!notes);
 /* Real entrance/card/live presentation closes PCM BEFORE another pad tick. */
 stamp=12300;kickoff_loading_reveal();
 assert(!audible&&!menu&&!main_menu_2p_transition_active&&!kickoff_loading_armed);
 assert(muted&&mute_calls==1); /* Native category calls stay on the pad owner. */
 tick(12301);assert(!audible&&!muted&&mute_calls==2&&!notes);
 control=0;tick(13000);assert(!audible&&!muted); /* A stale control heartbeat is not a menu. */
 main_menu=1;tick(15000);assert(audible&&muted&&mute_calls==3);
 custom_playlist_native_tick(custom_playlist_scene_mode(1),15001);
 assert(!audible&&!muted&&mute_calls==4); /* Manager broadcasts retain their own audio. */
 pause_scene=1;assert(custom_playlist_scene_mode(0)==CUSTOM_PLAYLIST_SCENE_OFF);
 pause_scene=0;result_scene=1;assert(custom_playlist_scene_mode(0)==CUSTOM_PLAYLIST_SCENE_OFF);
 result_scene=0;frontend=1;assert(custom_playlist_scene_mode(0)==CUSTOM_PLAYLIST_SCENE_MENU);
 return 0;
}
''')


def test_loading_lease_survives_pad_gap_but_off_and_expiry_stop_pcm(tmp_path):
    playlist.compile_run(tmp_path, playlist.PREFIX + r'''
int main(void){
 prime();int16_t output[4]={0};
 custom_playlist_publish(CUSTOM_PLAYLIST_SCENE_MENU,100);
 custom_playlist_set_audible(1,1.f);unsigned before=cp.count;
 custom_playlist_mix_pcm(output,2,5100);assert(cp.count==before&&!output[0]);
 custom_playlist_publish(CUSTOM_PLAYLIST_SCENE_LOADING,100);
 assert(cp.menu_active==CUSTOM_PLAYLIST_SCENE_LOADING);
 custom_playlist_set_audible(1,1.f);
 custom_playlist_mix_pcm(output,2,5100);assert(cp.count==before-2&&output[0]);
 before=cp.count;memset(output,0,sizeof output);
 custom_playlist_mix_pcm(output,2,60101);assert(cp.count==before&&!output[0]);
 custom_playlist_publish(CUSTOM_PLAYLIST_SCENE_LOADING,61000);
 custom_playlist_set_audible(1,1.f);assert(cp.audible);
 custom_playlist_publish(CUSTOM_PLAYLIST_SCENE_OFF,61001);assert(!cp.audible);
 custom_playlist_mix_pcm(output,2,61001);assert(cp.count==before&&!output[0]);
 custom_playlist_publish(CUSTOM_PLAYLIST_SCENE_LOADING,62000);
 custom_playlist_set_audible(1,1.f);custom_playlist_enable(0);
 custom_playlist_mix_pcm(output,2,62001);assert(!cp.audible&&cp.count==before);
 return 0;
}
''')


def test_native_reinitialization_is_bounded_per_confirmed_loading_handoff(tmp_path):
    run_adapter(tmp_path, r'''
 ready=1;custom_playlist_native_tick(CUSTOM_PLAYLIST_SCENE_MENU,1000);
 for(unsigned handoff=0;handoff<8;++handoff){
  /* The new native surface reclaims playback during scene construction. */
  muted=0;
  unsigned scene=handoff%2 ? CUSTOM_PLAYLIST_SCENE_MENU : CUSTOM_PLAYLIST_SCENE_LOADING;
  custom_playlist_native_tick(scene,1100+handoff*1000);
  assert(audible&&muted&&!playlist_native_failed&&!notes);
 }
 /* An unstable owner inside the same scene still cannot retry forever. */
 muted=0;custom_playlist_native_tick(CUSTOM_PLAYLIST_SCENE_MENU,10000);
 muted=0;custom_playlist_native_tick(CUSTOM_PLAYLIST_SCENE_MENU,10500);
 muted=0;custom_playlist_native_tick(CUSTOM_PLAYLIST_SCENE_MENU,11000);
 assert(!muted&&!audible&&playlist_native_failed&&notes==1);
''')


def test_worker_refills_loading_after_ordinary_menu_heartbeat_has_expired(tmp_path):
    directory = tmp_path / "playlist"
    directory.mkdir()
    (directory / "tone.mp3").write_bytes(b"project-authored decoder transport")
    playlist.compile_run(tmp_path, r'''
#include <assert.h>
#include "custom_playlist.c"
int main(void){
 assert(custom_playlist_init("playlist",1));
 custom_playlist_publish(CUSTOM_PLAYLIST_SCENE_LOADING,100);
 for(unsigned i=0;i<400;++i){
  if(__atomic_load_n(&cp.buffered_frames,__ATOMIC_ACQUIRE)>=CP_RING_FRAMES-CP_CHUNK_FRAMES)break;
  cp_wait(5);
 }
 assert(custom_playlist_ready());
 /* Simulate a synchronous loader: its admitted owner has not ticked for 5s. */
 __atomic_store_n(&cp.local_publication_ms,cp_now_ms()-5000u,__ATOMIC_RELEASE);
 assert(custom_playlist_ready());custom_playlist_set_audible(1,1.f);
 unsigned before=cp.read_at,reads=__atomic_load_n(&fake_reads,__ATOMIC_RELAXED);
 int16_t output[9600*2]={0};
 for(unsigned i=0;i<100&&cp.read_at==before;++i){custom_playlist_mix_pcm(output,9600,5100);cp_wait(1);}
 assert(cp.read_at!=before);
 for(unsigned i=0;i<100&&__atomic_load_n(&fake_reads,__ATOMIC_RELAXED)==reads;++i)cp_wait(5);
 assert(__atomic_load_n(&fake_reads,__ATOMIC_RELAXED)>reads);
 custom_playlist_publish(CUSTOM_PLAYLIST_SCENE_OFF,5101);
 custom_playlist_shutdown();assert(!fake_live);return 0;
}
''')
