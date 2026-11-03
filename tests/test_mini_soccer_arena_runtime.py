"""Real stadium callback: Mini arena, repeat loads and ordinary restoration."""
from pathlib import Path
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def test_mini_carrier_restoration_crowd_and_mismatched_dimensions(tmp_path):
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc: pytest.skip("Host C compiler required")
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
#define PESNX_STADIUM_CANARY_HOST_TEST 1
#define PESNX_MINI_SOCCER_ARENA_HOST_TEST 1
#define PESNX_SCENE_RUNTIME_LOG_H 1
#include "mini_soccer_geometry.h"
typedef struct {void *data;int32_t num,max;} Ue4Array;
static int active=1,failed,missing;
static int mini_soccer_active(void) {return active;}
static int mini_soccer_pitch_stadium_loaded(void) {return 1;}
static void mini_soccer_check_setup(void) {}
static uint64_t scene_runtime_ms(void) {return 0;}
static void scene_runtime_note(const char *a,const char *b) {(void)a;(void)b;}
static void fatal_error(const char *s) {(void)s;failed++;}
static uint32_t pes_controller_2p_prematch_hub_stadium_index(void) {return 0;}
static MiniSoccerVector mini_pitch_location(const void *p) {return *(const MiniSoccerVector *)((const char*)p+0x200);}
static MiniSoccerVector mini_pitch_scale(const void *p) {return *(const MiniSoccerVector *)((const char*)p+0x210);}
static int mini_pitch_vector_matches(MiniSoccerVector a,MiniSoccerVector b,float t) {
 return isfinite(a.x)&&isfinite(a.y)&&isfinite(a.z)&&fabsf(a.x-b.x)<=t&&fabsf(a.y-b.y)<=t&&fabsf(a.z-b.z)<=t;
}
#include "stadium_canary.inc"
static unsigned char actors[8][0x200],components[8][0x600],meshes[9][0x100];
static unsigned changed,drained,hidden[8],original_calls;
static void original(void *p) {(void)p;original_calls++;}
static void *aclass(void) {return (void*)11;}
static void *cclass(void) {return (void*)12;}
static void *mclass(void) {return (void*)14;}
static void actors_list(const void *w,void *c,Ue4Array *out) {
 assert(w==(void*)13 && c==(void*)11);
 void **list=malloc(8*sizeof(void*));for(unsigned i=0;i<8;i++)list[i]=actors[i];
 *out=(Ue4Array){list,8,8};
}
static void name(const void *p,Ue4Array *out) {
 size_t n=strlen(p)+1;uint16_t *wide=malloc(n*2);
 for(unsigned i=0;i<n;i++)wide[i]=((const unsigned char*)p)[i];
 *out=(Ue4Array){wide,(int)n,(int)n};
}
static void *load(void *c,void *o,const uint16_t *path,const uint16_t *a,uint32_t f,void *m,int b,void *s) {
 assert(c==(void*)14);char text[192];for(unsigned i=0;i<192;i++){text[i]=(char)path[i];if(!path[i])break;}
 if(strstr(text,"MiniSoccerShell"))return missing?NULL:meshes[8];
 assert(strstr(text,"st029_b"));return meshes[0];
}
static int set_mesh(void *c,void *m) {*(void**)((char*)c+0x5b0)=m;changed++;return 1;}
static void hide(void *a,int v) {unsigned i=((unsigned char*)a-&actors[0][0])/sizeof actors[0];assert(i<8);hidden[i]=v;}
static void noop(void *p) {(void)p;}
static void noop_int(void *p,int v) {(void)p;(void)v;}
static void noop_uint(void *p,uint32_t v) {(void)p;(void)v;}
static void begin(void *r,void *p) {(void)r;(void)p;}
static void flush(int v) {(void)v;drained++;}
static int lods(void *p,uint32_t a,uint32_t b) {(void)p;assert(!a&&!b);return 1;}
int main(void) {
 void *world=(void*)13;stadium_world=&world;stadium_loaded_original=original;
 stadium_actor_class=aclass;stadium_component_class=cclass;stadium_mesh_class=mclass;
 stadium_get_actors=actors_list;stadium_fname_string=name;stadium_engine_free=free;
 stadium_load_object=load;stadium_set_mesh=set_mesh;stadium_hide_actor=hide;
 stadium_set_mobility=noop_uint;stadium_set_collision=noop_uint;stadium_set_cast_shadow=noop_int;
 stadium_reregister_begin=begin;stadium_reregister_end=noop;stadium_release_resources=noop;
 stadium_flush_rendering=flush;stadium_set_lod_count=lods;stadium_set_forced_lod=noop_int;
 stadium_empty_materials=noop;
 const char *names[]={"st029_b","st029_audi_b","st029_pitch_2","mobile_goal_L",
   "mobile_bill_myclub","mobile_goal_R","frame","light_ad","MiniSoccerShell"};
 for(unsigned i=0;i<9;i++)strcpy((char*)meshes[i]+0x18,names[i]);
 for(unsigned i=0;i<8;i++) {
  *(void**)(actors[i]+0x158)=components[i];*(void**)(components[i]+0x10)=(void*)12;
  *(void**)(components[i]+0x5b0)=meshes[i];
  *(float*)(components[i]+0x19c)=1;
  *(MiniSoccerVector*)(components[i]+0x210)=(MiniSoccerVector){1,1,1};
 }
 stadium_loaded_canary(NULL);assert(changed==1&&drained==1&&!failed);
 assert(*(void**)(components[0]+0x5b0)==meshes[8]);
 assert(!hidden[0]&&hidden[1]&&!hidden[2]&&!hidden[3]);
 for(unsigned i=4;i<8;i++)assert(hidden[i]==(i!=5));
 assert(stadium_canary_active==0); /* Mini never selects a full-stadium shader profile. */
 stadium_loaded_canary(NULL);assert(changed==1&&drained==1&&!failed);
 active=0;stadium_loaded_canary(NULL);assert(changed==2&&drained==2&&!failed);
 assert(*(void**)(components[0]+0x5b0)==meshes[0]&&!hidden[1]);
 for(unsigned i=4;i<8;i++)assert(!hidden[i]);
 stadium_loaded_canary(NULL);assert(changed==2&&drained==2);
 active=1;missing=1;stadium_loaded_canary(NULL);assert(failed==1&&changed==2);
 missing=0;*(float*)(components[0]+0x200)=100;
 stadium_loaded_canary(NULL);assert(failed==2&&changed==2);
 unsigned char metadata[68]={0};memcpy(metadata,"NXMINI02",8);
 float d[]={MINI_SOCCER_HALF_LENGTH_M,MINI_SOCCER_HALF_WIDTH_M,MINI_SOCCER_GOAL_HALF_WIDTH_M,MINI_SOCCER_GOAL_HEIGHT_M,
   MINI_SOCCER_FENCE_APRON_M,MINI_SOCCER_FENCE_HEIGHT_M,MINI_SOCCER_FENCE_GATE_HALF_WIDTH_M};
 memcpy(metadata+8,d,sizeof d);assert(mini_arena_metadata_valid(metadata));
 memcpy(metadata,"NXMINI01",8);assert(!mini_arena_metadata_valid(metadata));
 memcpy(metadata,"NXMINI02",8);
 for(unsigned i=0;i<7;i++){
  float before=d[i];d[i]+=1;memcpy(metadata+8,d,sizeof d);
  assert(!mini_arena_metadata_valid(metadata));d[i]=before;
 }
 d[0]/=.75f;memcpy(metadata+8,d,sizeof d);assert(!mini_arena_metadata_valid(metadata));
 d[0]=NAN;memcpy(metadata+8,d,sizeof d);assert(!mini_arena_metadata_valid(metadata));
 assert(original_calls==6);
}
'''
    source, exe = tmp_path/"arena.c", tmp_path/"arena.exe"
    source.write_text(code)
    compiled = subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "-I", str(ROOT/"source"),
                    str(source), "-o", str(exe), "-lm"], capture_output=True, text=True)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    subprocess.run([str(exe)], check=True, timeout=15)
