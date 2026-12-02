"""Generated court calls: bounded PCM, state gating and ordinary-mode identity."""
from pathlib import Path
import hashlib
import json
import sys
import wave
from test_trophy_audio_v88 import compile_run
from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]
PREFIX = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "mini_soccer_audio_mixer.h"
static uint8_t bank[32+4800*4];
static void put32(unsigned at,uint32_t value) {
 for(unsigned i=0;i<4;++i) bank[at+i]=(uint8_t)(value>>(i*8));
}
static void make_bank(void) {
 memset(bank,0,sizeof bank);memcpy(bank,"FNXCALL1",8);put32(8,48000);put32(12,2);
 put32(16,32);put32(20,4800);put32(24,32+9600);put32(28,4800);
 for(unsigned i=32;i<sizeof bank;i+=2){bank[i]=0xff;bank[i+1]=0x7f;}
}
'''


def test_bank_validation_rejects_truncation_and_hostile_ranges(tmp_path):
    compile_run(tmp_path, PREFIX + r'''
int main(void) {
 make_bank();MsaMixer m={0};assert(msa_bind(&m,bank,sizeof bank));
 assert(!msa_bind(&m,bank,sizeof bank));
 for(unsigned size=0;size<sizeof bank;++size){m=(MsaMixer){0};assert(!msa_bind(&m,bank,size));}
 const unsigned offsets[]={8,12,16,20,24,28};
 for(unsigned i=0;i<6;++i){make_bank();put32(offsets[i],0xffffffffu);m=(MsaMixer){0};assert(!msa_bind(&m,bank,sizeof bank));assert(!m.bank);}
 return 0;
}
''')


def test_sparse_calls_no_repeat_no_overlap_native_unchanged_between_calls(tmp_path):
    compile_run(tmp_path, PREFIX + r'''
int main(void) {
 make_bank();MsaMixer m={0};assert(msa_bind(&m,bank,sizeof bank));
 int16_t out[2048],original[2048];for(unsigned i=0;i<2048;++i)out[i]=original[i]=(int16_t)(i-1024);
 msa_mix(&m,out,1024,0,32768,1000);assert(!memcmp(out,original,sizeof out));
 msa_mix(&m,out,1024,1,32768,1000);assert(m.next_ms>=4500&&m.next_ms<=7500);
 msa_mix(&m,out,1024,1,32768,m.next_ms-1);assert(!m.playing&&!memcmp(out,original,sizeof out));
 unsigned previous=99;
 for(unsigned call=0;call<100;++call){
   uint64_t now=m.next_ms;msa_mix(&m,out,1024,1,32768,now);
   assert(m.playing&&m.started==call+1&&m.clip!=previous);previous=m.clip;
   assert(m.position==1024);
   while(m.playing){memset(out,0,sizeof out);msa_mix(&m,out,1024,1,32768,now);}
   assert(m.next_ms>=now+7000&&m.next_ms<=now+14000);
   memcpy(out,original,sizeof out);msa_mix(&m,out,1024,1,32768,m.next_ms-1);
   assert(!memcmp(out,original,sizeof out));
 }
 assert(m.mixed_frames==100u*4800u);return 0;
}
''')


def test_pause_fade_mute_resume_delay_and_saturating_mix(tmp_path):
    compile_run(tmp_path, PREFIX + r'''
int main(void) {
 make_bank();MsaMixer m={0};assert(msa_bind(&m,bank,sizeof bank));int16_t out[4096];
 msa_mix(&m,out,1,1,32768,1000);uint64_t now=m.next_ms;
 for(unsigned i=0;i<4096;++i)out[i]=32000;
 msa_mix(&m,out,1024,1,32768,now);assert(m.playing&&out[0]==32000&&out[1000]==32767);
 memset(out,0,sizeof out);msa_mix(&m,out,1024,0,32768,now+22);
 assert(m.playing&&m.release==MSA_RELEASE-1024&&out[0]>out[2000]);
 memset(out,0,sizeof out);msa_mix(&m,out,1024,0,32768,now+44);assert(!m.playing&&out[2047]==0);
 msa_mix(&m,out,1024,1,32768,now+1000);assert(!m.playing&&m.next_ms>=now+4500);
 memset(out,0,sizeof out);msa_mix(&m,out,1024,1,0,m.next_ms+100000);assert(!m.playing);
 for(unsigned i=0;i<4096;++i)assert(!out[i]);
 m.playing=1;m.clip=0;m.position=500;m.gain_left=m.gain_right=32768;m.live=1;m.release=0;
 for(unsigned i=32;i<32+9600;i+=2){bank[i]=0;bank[i+1]=0x80;}
 for(unsigned i=0;i<4096;++i)out[i]=-32000;
 msa_mix(&m,out,1024,1,32768,now+200000);assert(out[1000]==-32768);return 0;
}
''')


def test_native_scene_gate_covers_modes_menus_pauses_demos_and_replays(tmp_path):
    body = function((ROOT/"source/ue4_hooks.c").read_text(), "mini_soccer_audio_scene_tick")
    compile_run(tmp_path, r'''
#include <assert.h>
#include <stdint.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
#define MATCH_PHASE_INVALID 0xffffffffu
#define PES_MOBILE_CONTROL_UNKNOWN 0
static unsigned selected,phase,flags,mode,observed_live,observed_selected;
static int mini_soccer_active(void){return selected;}
static unsigned match_result_current_phase(void){return phase;}
static int pes_mobile_control_active_mode(void){return mode;}
#define gate(name,bit) static int name(void){return (flags>>(bit))&1u;}
gate(pes_controller_2p_transition_active,0)
gate(pes_controller_pause_skin_active,1)
gate(pes_controller_pause_transition,2)
gate(pes_controller_match_result_skin,3)
gate(pes_controller_match_result_transition,4)
gate(referee_recorded_replay_active,5)
gate(pes_controller_fix_demo_skip_active,6)
static void mini_soccer_audio_tick(int s,int live,uint64_t now){
 assert(now==1234);observed_live=live;observed_selected=s;
}
''' + body + r'''
int main(void){
 for(selected=0;selected<2;++selected)for(phase=0;phase<16;++phase)
 for(mode=0;mode<3;++mode)for(flags=0;flags<128;++flags){
   mini_soccer_audio_scene_tick(1234);
   assert(observed_selected==selected);
   assert(observed_live==(selected&&mode&&!flags&&(phase==1||phase==3||phase==5||phase==7)));
 }
 return 0;
}
''')


def test_output_blend_runs_only_after_native_render_before_existing_submission(tmp_path):
    body = function((ROOT/"source/aaudio_shim.c").read_text(), "aaudio_fill_output_buffer")
    compile_run(tmp_path, r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef struct {void *buffer;unsigned data_size;} AudioOutBuffer;
typedef struct {AudioOutBuffer nx;uint64_t source_frames;} AAudioOutputBuffer;
typedef struct {int xrun_count;} AAudioStream;
typedef int Result;
#define AAUDIO_AUDOUT_BUFFER_FRAMES 1024
#define AAUDIO_AUDOUT_CHANNEL_COUNT 2
#define AAUDIO_ERROR_INTERNAL -896
#define R_FAILED(r) ((r)<0)
#define debugPrintf(...) ((void)0)
static unsigned order,failed,submit_fail,errors;
static uint64_t armGetSystemTick(void){return 1000000000u;}
static uint64_t armTicksToNs(uint64_t t){return t;}
static int aaudio_render_output(AAudioStream *s,int16_t *out,uint64_t *source){
 (void)s;if(failed)return 0;assert(order++==0);memset(out,0,4096);out[0]=1234;*source=1024;return 1;
}
#define blend(name,step) static void name(int16_t *out,unsigned frames,uint64_t now){ \
 assert(order++==step&&out[0]==1234&&frames==1024&&now==1000); }
blend(manager_league_audio_mix_pcm,1)
blend(custom_playlist_mix_pcm,2)
blend(mini_soccer_audio_mix_pcm,3)
static void aaudio_report_error(AAudioStream *s,int e){(void)s;assert(e==-896);++errors;}
static Result audoutAppendAudioOutBuffer(AudioOutBuffer *b){assert(order++==4&&b->data_size==4096);return submit_fail ? -1:0;}
''' + body + r'''
int main(void){
 AAudioStream stream={0};int16_t out[2048];AAudioOutputBuffer b={.nx={.buffer=out}};
 assert(aaudio_fill_output_buffer(&stream,&b)&&order==5&&b.source_frames==1024);
 order=0;failed=1;assert(!aaudio_fill_output_buffer(&stream,&b)&&order==0);
 failed=0;submit_fail=1;assert(!aaudio_fill_output_buffer(&stream,&b)&&errors==1&&stream.xrun_count==1);
 return 0;
}
''')


def test_runtime_load_once_failure_contention_freshness_and_field_volume(tmp_path):
    source=(ROOT/"source/mini_soccer_audio.c").read_text().replace('#include "mini_soccer_audio_catalog.h"','')
    compile_run(tmp_path, PREFIX + r'''
#include <stdlib.h>
#include <math.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
#define PESNX_MINI_AUDIO_HOST_TEST 1
#define MSA_BANK_PATH "Audio/test.bin"
#define MSA_BANK_BYTES (32u+4800u*4u)
static uint64_t expected_hash;
#define MSA_BANK_FNV expected_hash
static unsigned reads,notes,damage;
static void *nx_asset_read_production(const char *path,size_t max_bytes,size_t *bytes){
 assert(!strcmp(path,MSA_BANK_PATH)&&max_bytes==MSA_MAX_BYTES);++reads;
 *bytes=sizeof bank;uint8_t *p=malloc(*bytes);assert(p);memcpy(p,bank,*bytes);
 if(damage)p[*bytes-1]^=1u;
 return p;
}
static void scene_runtime_note(const char *kind,const char *text){assert(kind&&text);++notes;}
''' + source + r'''
int main(void){
 make_bank();expected_hash=mini_audio_hash(bank,sizeof bank);int16_t out[4096]={0};
 mini_soccer_audio_tick(0,0,1000);assert(!reads);
 damage=1;mini_soccer_audio_tick(1,0,1001);assert(reads==1&&!mini_audio_ready);
 for(unsigned i=0;i<100;++i)mini_soccer_audio_tick(1,0,1002+i);
 assert(reads==1);mini_soccer_audio_mix_pcm(out,1024,1100);assert(!out[1000]);
 mini_audio_attempted=0;damage=0;mini_soccer_audio_tick(1,0,2000);assert(reads==2&&mini_audio_ready);
 mini_soccer_audio_tick(1,1,2001);mini_soccer_audio_mix_pcm(out,1024,2001);
 uint64_t due=mini_audio.next_ms;assert(!mini_audio.playing);
 mini_soccer_audio_tick(1,1,due);mini_soccer_audio_mix_pcm(out,1024,due);
 assert(mini_audio.playing&&mini_audio.mixed_frames==1024&&out[1000]>0);
 unsigned before=mini_audio.position;mini_audio_lock=1;
 memset(out,0,sizeof out);mini_soccer_audio_mix_pcm(out,1024,due+20);
 assert(!out[1000]&&mini_audio.position==before);mini_audio_lock=0;
 mini_soccer_audio_mix_pcm(out,2048,due+501);assert(!mini_audio.playing&&out[4000]==0);
 mini_soccer_audio_tick(1,1,due+600);mini_soccer_audio_mix_pcm(out,1,due+600);
 assert(!mini_audio.playing&&mini_audio.next_ms>=due+4100);
 mini_soccer_audio_field_gain(0.25f);assert(mini_audio_field_q15==8192);
 mini_soccer_audio_field_gain(-1.f);assert(!mini_audio_field_q15);
 mini_soccer_audio_field_gain(NAN);assert(!mini_audio_field_q15);
 mini_soccer_audio_field_gain(2.f);assert(mini_audio_field_q15==32768);
 mini_soccer_audio_field_gain(0.f);
 due=mini_audio.next_ms;mini_soccer_audio_tick(1,1,due);memset(out,0,sizeof out);
 mini_soccer_audio_mix_pcm(out,2048,due);assert(!mini_audio.playing&&!out[4000]);
 mini_soccer_audio_tick(0,0,due+1);assert(reads==2);
 free((void *)mini_audio.bank);return 0;
}
''')


def test_nonexperimental_build_has_no_bank_or_audio_side_effects(tmp_path):
    source=(ROOT/"source/mini_soccer_audio.c").read_text()
    compile_run(tmp_path, '#define PES_MINI_SOCCER_EXPERIMENT 0\n#include <assert.h>\n' + source + r'''
int main(void){int16_t output[2]={1234,-5678};mini_soccer_audio_tick(1,1,1000);
 mini_soccer_audio_field_gain(1.f);mini_soccer_audio_mix_pcm(output,1,1000);
 assert(output[0]==1234&&output[1]==-5678);return 0;}
''')


def test_original_wav_masters_rebuild_the_exact_runtime_catalog():
    sys.path.insert(0,str(ROOT/"tools"))
    from stage_mini_soccer_calls import pack, catalog
    folder=ROOT/"art/audio/mini-soccer-v134"
    report=json.loads((folder/"provenance.json").read_text())
    clips=[]
    for clip in report["clips"]:
        path=folder/(clip["id"]+".wav")
        assert hashlib.sha256(path.read_bytes()).hexdigest()==clip["processed_sha256"]
        with wave.open(str(path),"rb") as stream:
            assert (stream.getnchannels(),stream.getsampwidth(),stream.getframerate())==(1,2,48000)
            assert stream.getnframes()==clip["processing"]["frames"]
            clips.append(stream.readframes(stream.getnframes()))
    bank=pack(clips)
    assert hashlib.sha256(bank).hexdigest()==report["bank_sha256"]
    assert len(bank)==report["bank_bytes"]<524288
    assert catalog(bank)==(ROOT/"source/mini_soccer_audio_catalog.h").read_text()
