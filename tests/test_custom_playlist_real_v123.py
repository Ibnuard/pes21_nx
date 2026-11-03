"""Optional real MP3 loading handoff through the production worker and adapter."""
import ctypes
import os
import shutil
import subprocess

import pytest
import test_custom_playlist_v120 as playlist
from test_custom_playlist_transitions_v123 import SCENE_STUBS
from test_gameplan_editor import function


def test_real_mp3_continues_loading_without_pad_ticks_then_stops_at_reveal(tmp_path):
    try:
        ctypes.CDLL("libmpg123.so.0")
    except OSError:
        pytest.skip("host libmpg123 required for real MP3 loading integration")
    ffmpeg = os.environ.get("FFMPEG_BINARY") or shutil.which("ffmpeg")
    if not ffmpeg:
        pytest.skip("ffmpeg with MP3 encoding required")
    directory = tmp_path / "playlist"
    directory.mkdir()
    generated = subprocess.run(
        [ffmpeg, "-nostdin", "-v", "error", "-threads", "1", "-filter_threads", "1",
         "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=6",
         "-ac", "1", "-codec:a", "libmp3lame", "-b:a", "192k", "-f", "mp3", "pipe:1"],
        capture_output=True, timeout=30)
    assert generated.returncode == 0, generated.stderr.decode(errors="replace")
    (directory / "tone.mp3").write_bytes(generated.stdout)
    hooks = (playlist.ROOT / "source/ue4_hooks.c").read_text()
    policy = function(hooks, "custom_playlist_scene_mode")
    reveal = function(hooks, "kickoff_loading_reveal")
    adapter = (playlist.ROOT / "source/custom_playlist_native.inc").read_text().split(
        "static void custom_playlist_native_install")[0]
    playlist.compile_run(tmp_path, r'''
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "custom_playlist.c"
static unsigned mute_calls,notes;
static int muted;
static int native_registered(int notify){assert(!notify);return 1;}
static void native_mute(const char *name,int value){(void)name;muted=value;++mute_calls;}
static int native_is_muted(const char *name){(void)name;return muted;}
static float native_volume(const char *name){(void)name;return muted?.00001525f:.5f;}
static void scene_runtime_note(const char *tag,const char *reason){assert(tag&&reason);++notes;}
''' + SCENE_STUBS + policy + reveal + adapter + r'''
static void tick(void){stamp=cp_now_ms();custom_playlist_native_tick(custom_playlist_scene_mode(0),stamp);}
int main(void){
 playlist_native_acf_registered=native_registered;playlist_native_mute=native_mute;
 playlist_native_is_muted=native_is_muted;playlist_native_volume=native_volume;
 assert(custom_playlist_init("playlist",1));selector=1;
 for(unsigned i=0;i<400;++i){
  tick();
  if(cp.audible&&__atomic_load_n(&cp.buffered_frames,__ATOMIC_ACQUIRE)>=CP_RING_FRAMES-CP_CHUNK_FRAMES)break;
  cp_wait(5);
 }
 assert(cp.audible&&muted&&mute_calls==1);
 selector=0;main_menu_2p_transition_active=1;main_menu_2p_transition_kind=MAIN_MENU_2P_TRANSITION_LOADING;
 tick();assert(cp.menu_active==CUSTOM_PLAYLIST_SCENE_LOADING);
 struct timespec deadline;assert(!clock_gettime(CLOCK_MONOTONIC,&deadline));
 uint64_t ns=(uint64_t)deadline.tv_sec*1000000000u+deadline.tv_nsec;
 unsigned short_blocks=0,nonzero=0;
 for(unsigned block=0;block<188;++block){
  /* No controller heartbeat for over 2.5 seconds during hub construction. */
  if(block==120){main_menu_2p_transition_active=0;hub=1;tick();assert(cp.menu_active==CUSTOM_PLAYLIST_SCENE_MENU);}
  if(block==140){
   hub=0;main_menu_2p_transition_active=1;main_menu_2p_transition_kind=MAIN_MENU_2P_TRANSITION_VS;
   kickoff_loading_armed=1;tick();assert(cp.menu_active==CUSTOM_PLAYLIST_SCENE_LOADING);
  }
  int16_t output[2048]={0};unsigned before=cp.read_at;
  custom_playlist_mix_pcm(output,1024,cp_now_ms());
  if(cp.read_at!=(before+1024)%CP_RING_FRAMES)++short_blocks;
  for(unsigned i=0;i<2048;++i)if(output[i])++nonzero;
  ns+=1024u*UINT64_C(1000000000)/CP_RATE;
  deadline.tv_sec=(time_t)(ns/1000000000u);deadline.tv_nsec=(long)(ns%1000000000u);
  assert(!clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&deadline,NULL));
 }
 assert(!short_blocks&&nonzero>300000&&mute_calls==1&&!notes);
 /* This callback closes the PCM lease without waiting for the next tick. */
 stamp=cp_now_ms();kickoff_loading_reveal();assert(!cp.audible&&muted&&mute_calls==1);
 int16_t sentinel[2048];for(unsigned i=0;i<2048;++i)sentinel[i]=777;
 unsigned before=cp.read_at;custom_playlist_mix_pcm(sentinel,1024,cp_now_ms());
 assert(cp.read_at==before);for(unsigned i=0;i<2048;++i)assert(sentinel[i]==777);
 tick();assert(!muted&&!cp.audible&&mute_calls==2&&!notes);
 custom_playlist_shutdown();
 printf("loading_pcm blocks=188 short_blocks=%u nonzero=%u native_mute_calls=%u faults=%u\n",
        short_blocks,nonzero,mute_calls,notes);
 return 0;
}
''', real=True)
