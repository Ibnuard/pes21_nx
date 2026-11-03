"""Swept physical fence contacts, native ownership and unchanged rule data."""
from pathlib import Path
import mmap
import os
import re
import shutil
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def compile_run(tmp_path, code):
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("Host C compiler required")
    source, exe = tmp_path / "fence.c", tmp_path / "fence.exe"
    source.write_text(code)
    result = subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
        "-I", str(ROOT / "source"), str(source), "-o", str(exe), "-lm"],
        capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
    subprocess.run([str(exe)], check=True, timeout=15)


def test_swept_contact_gate_overflight_corner_and_energy(tmp_path):
    compile_run(tmp_path, r'''
#include <assert.h>
#include "mini_soccer_fence.h"
static float energy(MiniSoccerVector v) {return v.x*v.x+v.y*v.y+v.z*v.z;}
int main(void) {
 const float l=MINI_SOCCER_HALF_LENGTH_M+MINI_SOCCER_FENCE_APRON_M;
 const float w=MINI_SOCCER_HALF_WIDTH_M+MINI_SOCCER_FENCE_APRON_M;
 for(unsigned axis=0;axis<2;axis++) for(int side=-1;side<=1;side+=2) {
  MiniSoccerVector a={5,.2f,5}, b=a, v={0,2,0};
  if(axis){b.z=side*100.f;v.z=side*45.f;}
  else {b.x=side*100.f;v.x=side*45.f;}
  float before=energy(v);
  assert(mini_soccer_fence_bounce(a,&b,&v)==(axis?2u:1u));
  float normal=axis?b.z:b.x;
  assert(normal*side > (axis?MINI_SOCCER_HALF_WIDTH_M:MINI_SOCCER_HALF_LENGTH_M));
  assert(fabsf(normal-side*((axis?w:l)-MINI_SOCCER_BALL_RADIUS_M-.002f))<.001f);
  assert((axis?v.z:v.x)*side<0 && energy(v)<before);
  a=b; b.x+=v.x*.016f;b.z+=v.z*.016f;
  assert(!mini_soccer_fence_bounce(a,&b,&v)); /* Already moving away. */
 }
 MiniSoccerVector a={0,.2f,0}, b={0,.2f,w+2}, v={0,0,30};
 assert(!mini_soccer_fence_bounce(a,&b,&v)); /* Real access gap. */
 a.x=b.x=2;assert(mini_soccer_fence_bounce(a,&b,&v)==2); /* Gate edge/post. */
 a=(MiniSoccerVector){0,4,0};b=(MiniSoccerVector){l+10,4,0};v=(MiniSoccerVector){50,0,0};
 assert(!mini_soccer_fence_bounce(a,&b,&v)); /* Above fence. */
 a=(MiniSoccerVector){l+3,.3f,4};b=(MiniSoccerVector){l-2,.3f,4};v=(MiniSoccerVector){-20,0,0};
 assert(mini_soccer_fence_bounce(a,&b,&v)==1 && v.x>0 && b.x>l); /* Two sided. */
 a=(MiniSoccerVector){l-1,.5f,w-1};b=(MiniSoccerVector){l+1,.5f,w+1};v=(MiniSoccerVector){40,1,40};
 assert(mini_soccer_fence_bounce(a,&b,&v)==3 && v.x<0 && v.z<0);
 a=(MiniSoccerVector){0,.2f,0};b=(MiniSoccerVector){10,.2f,10};v=(MiniSoccerVector){20,0,20};
 MiniSoccerVector saved=b, speed=v;
 assert(!mini_soccer_fence_bounce(a,&b,&v) && !memcmp(&saved,&b,sizeof b) && !memcmp(&speed,&v,sizeof v));
 b.x=NAN;assert(!mini_soccer_fence_bounce(a,&b,&v));
 b=(MiniSoccerVector){l+2,.3f,w+10};a=(MiniSoccerVector){l-2,.3f,w+10};v=(MiniSoccerVector){20,0,0};
 assert(!mini_soccer_fence_bounce(a,&b,&v)); /* Finite wall, no infinite extension. */
}
''')


def test_native_callback_order_modes_held_ball_and_no_rule_mutation(tmp_path):
    compile_run(tmp_path, r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define PESNX_MINI_FENCE_HOST_TEST 1
static int active=1, ready=1;
static int mini_soccer_active(void){return active;}
static int mini_soccer_pitch_runtime_status(void){return ready;}
#include "mini_soccer_fence.inc"
static uint8_t registry[0x500], match[0x2000], ball[0x800], original_match[0x2000];
static unsigned originals, writes;
static void *get_registry(void){return registry;}
static void original(void *b){assert(b==ball);originals++;}
static void set_ball(void *b,const MiniSoccerVector *p,const MiniSoccerVector *v,const MiniSoccerVector *spin){
 assert(originals==writes+1);assert(b==ball);writes++;
 assert(p->x>MINI_SOCCER_HALF_LENGTH_M && v->x<0);
 MiniSoccerVector original_spin;memcpy(&original_spin,ball+0x7c,sizeof original_spin);
 assert(!memcmp(spin,&original_spin,sizeof *spin));
 memcpy(ball+0x64,p,sizeof *p);memcpy(ball+0x70,v,sizeof *v);
}
static void reset(void){
 memset(ball,0,sizeof ball);memset(match,0x43,sizeof match);
 void *p=match;memcpy(registry+0x4f0,&p,sizeof p);
 match[0x1194]=20;originals=writes=0;active=ready=1;
 MiniSoccerVector old={25,.2f,4},pos={40,.2f,4},vel={40,0,0},spin={1,2,3};
 memcpy(ball+4,&old,sizeof old);memcpy(ball+0x64,&pos,sizeof pos);
 memcpy(ball+0x70,&vel,sizeof vel);memcpy(ball+0x7c,&spin,sizeof spin);
 memcpy(original_match,match,sizeof match);
}
int main(void){
 mini_fence_original=original;mini_fence_registry=get_registry;mini_fence_set_ball=set_ball;
 for(unsigned state=0;state<25;state++){
  reset();match[0x1194]=state;memcpy(original_match,match,sizeof match);
  uint8_t before[sizeof ball];memcpy(before,ball,sizeof ball);
  mini_fence_after_collision(ball);
  assert(originals==1 && writes==(state>=20&&state<=22));
  assert(!memcmp(original_match,match,sizeof match));
  if(!writes)assert(!memcmp(before,ball,sizeof ball));
 }
 for(unsigned disabled=0;disabled<3;disabled++){
  reset();if(disabled==0)active=0;else if(disabled==1)ready=0;else ball[0x293]=1;
  mini_fence_after_collision(ball);assert(originals==1&&!writes);
 }
 reset();mini_fence_after_collision(ball);assert(writes==1);
}
''')


def test_native_fingerprints_and_callthrough_contract():
    path = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not path.is_file():
        pytest.skip("Optional compatible, legally supplied PES21 libUE4.so required")
    elfapi = pytest.importorskip("elftools.elf.elffile")
    text = (ROOT / "source/mini_soccer_fence.inc").read_text()
    guards = re.findall(r'\{"([^"]+)",\s*(\d+)u,\s*(0x[\da-f]+)u\}', text)
    with path.open("rb") as stream:
        elf = elfapi.ELFFile(stream)
        sym = elf.get_section_by_name(".dynsym")
        strings = elf.get_section(sym["sh_link"])
        wanted = {name.encode() for name, _, _ in guards}
        found = {}
        with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as image:
            for offset in range(sym["sh_offset"], sym["sh_offset"] + sym["sh_size"], sym["sh_entsize"]):
                start = strings["sh_offset"] + struct.unpack_from("<I", image, offset)[0]
                name = image[start:image.find(b"\0", start)]
                if name in wanted:
                    found[name.decode()] = struct.unpack_from("<QQ", image, offset+8)
            assert len(found) == len(guards) == 7
            checks = [(found[n][0], int(s), int(h, 16)) for n,s,h in guards]
            checks += [(0x386EBC0, 16, 0xCC3DB52D)]
            for address, size, expected in checks:
                start = next(elf.address_offsets(address))
                h = 2166136261
                for value in image[start:start+size]:
                    h = ((h ^ value) * 16777619) & 0xffffffff
                assert h == expected, hex(address)


# Reuse the bounded, demand-paged fixture; no new full native image is mapped.
from test_mini_soccer_pitch import native


def test_native_setter_marks_prediction_dirty_preserves_rules_and_preexec(native):
    vm, regs, run, floats, base = native
    original = bytearray([0x45] * 0x800)
    struct.pack_into("<I", original, 0x294, 0x48)
    vm.mem_write(base, bytes(original))
    pos, vel, spin = base+0x900, base+0x920, base+0x940
    vm.mem_write(pos, struct.pack("<3f", 32.26, 0.01, 4))
    vm.mem_write(vel, struct.pack("<3f", -27.2, 1, 3))
    vm.mem_write(spin, struct.pack("<3f", 4, 5, 6))
    run(0x6641EC4, base, pos, vel, spin)
    actual = bytes(vm.mem_read(base, len(original)))
    expected = bytearray(original)
    struct.pack_into("<3f", expected, 0x64, 32.26, 0.1086859330534935, 4)
    struct.pack_into("<3f", expected, 0x70, -27.2, 1, 3)
    struct.pack_into("<3f", expected, 0x7c, 4, 5, 6)
    struct.pack_into("<II", expected, 0x294, 0x49, 3)
    assert actual == expected
    # PreExec records precisely the position read by the sweep next frame.
    run(0x6646314, base)
    assert bytes(vm.mem_read(base+4, 24)) == actual[0x64:0x7c]
