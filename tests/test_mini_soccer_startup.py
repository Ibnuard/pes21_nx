"""Compose real installers in startup order, using optional owned native bytes.

Native bodies are hashed, never executed on the host. Explicit C boundaries
exercise the resulting environment chain; this is not a played Switch match.
"""
from pathlib import Path
import hashlib
import os
import re
import subprocess

import pytest
from test_mini_soccer_frontend import compiler

ROOT = Path(__file__).resolve().parents[1]


def test_weather_then_mini_admission_and_unknown_hook_rejection(tmp_path):
    library = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not library.is_file():
        pytest.skip("Optional legally supplied compatible PES21 libUE4.so required")
    elfapi = pytest.importorskip("elftools.elf.elffile")
    with library.open("rb") as stream:
        assert hashlib.file_digest(stream, "sha256").hexdigest() == (
            "a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187")
        stream.seek(0)
        elf = elfapi.ELFFile(stream)
        symbols = elf.get_section_by_name(".dynsym")
        bodies = []
        guards = re.findall(r'\{"([^"]+)",\s*(\d+)u,\s*(0x[0-9a-f]+)u\}',
                           (ROOT / "source/mini_soccer_players.inc").read_text())
        assert len(guards) == 25
        for name, size, _ in guards:
            symbol, = symbols.get_symbol_by_name(name)
            stream.seek(next(elf.address_offsets(symbol["st_value"])))
            bodies.append((name, stream.read(int(size))))
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "mini_soccer.h"
#define PESNX_SCENE_RUNTIME_LOG_H
typedef struct {uintptr_t load_base,load_virtbase;size_t load_size;} so_module;
static so_module module;
static unsigned hooks, resets;
static uint32_t rain_choice, season;
static void scene_runtime_note(const char *a,const char *b) {(void)a;(void)b;}
static int mini_story_knockout_active(void) {return 0;}
static uint32_t pes_controller_stadium_weather(void) {return rain_choice;}
static uint32_t pes_controller_stadium_season(void) {return season;}
static uint32_t pes_controller_stadium_turf_length(void) {return 2;}
static uint32_t pes_controller_stadium_pitch_condition(void) {return 0;}
static uint32_t pes_controller_stadium_is_day(void) {return 1;}
static void original(void *p,const void *match) {
  assert(match==(void*)0x1234);resets++;
  memset(p,0xa5,0x90);
  ((uint8_t*)p)[0x17]=7;
  ((uint8_t*)p)[0x6e]=((uint8_t*)p)[0x6f]=1;
}
static void set_turf(void *p,uint32_t x) {((uint8_t*)p)[0x20]=(uint8_t)x;}
static void set_pitch(void *p,uint32_t x) {((uint8_t*)p)[0x21]=(uint8_t)x;}
static void set_change(void *p,uint32_t x) {((uint8_t*)p)[0x22]=(uint8_t)x;}
static void set_rain(void *p,int x) {((uint8_t*)p)[0x23]=(uint8_t)x;}
static void set_wet(void *p,int x) {((uint8_t*)p)[0x24]=(uint8_t)x;}
static uint32_t get_turf(const void *p) {return ((const uint8_t*)p)[0x20];}
static uint32_t get_pitch(const void *p) {return ((const uint8_t*)p)[0x21];}
static uint32_t get_rain(const void *p) {return ((const uint8_t*)p)[0x23];}
static void ball(void *p) {(void)p;}
static uintptr_t so_try_find_addr_rx(so_module*,const char*);
/* Same sixteen-byte writer as the production loader. */
static void hook_arm64(uintptr_t address,uintptr_t destination) {
  uint32_t words[]={0x58000051u,0xd61f0220u};
  uint64_t target=destination;
  memcpy((void*)address,words,8);memcpy((void*)(address+8),&target,8);hooks++;
}
#include "native_weather.inc"
#include "mini_soccer_players.inc"
'''
    for index, (_, body) in enumerate(bodies):
        code += f"static const unsigned char body{index}[]={{" + ",".join(map(str, body)) + "};\n"
    code += "static const struct {const char *name; const unsigned char *bytes; size_t size;} fixtures[]={\n"
    for index, (name, _) in enumerate(bodies):
        code += f'{{"{name}",body{index},sizeof(body{index})}},\n'
    code += r'''};
static uintptr_t so_try_find_addr_rx(so_module *m,const char *name) {
  for(unsigned i=0;i<25;i++) if(!strcmp(fixtures[i].name,name))
    return m->load_virtbase+0x2000u+i*0x2000u;
#define BIND(text,fn) if(strstr(name,text))return (uintptr_t)&fn
  BIND("SetStadiumTurfLength",set_turf);
  BIND("SetStadiumPitchCondition",set_pitch);
  BIND("SetChangeWeatherType",set_change);
  BIND("SetIsNowRainy",set_rain); BIND("SetIsWetRainy",set_wet);
  BIND("GetStadiumTurfLength",get_turf);BIND("GetStadiumPitchCondition",get_pitch);
  BIND("IsNowRainy",get_rain);BIND("UpdateBallPitchState",ball);
#undef BIND
  return 0;
}
static void prepare(void) {
  static const uint32_t env[]={0x9002e410,0xf9467211,0x91338210,0xd61f0220};
  static const uint32_t surface[]={0xd002e250,0xf942ce11,0x91166210,0xd61f0220};
  memset((void*)module.load_base,0,module.load_size);
  for(unsigned i=0;i<25;i++)
    memcpy((void*)(module.load_base+0x2000u+i*0x2000u),fixtures[i].bytes,fixtures[i].size);
  memcpy((void*)(module.load_base+0x387b510u),env,16);
  memcpy((void*)(module.load_base+0x38e8680u),surface,16);
  mini_soccer_tmpdb_environment_original=NULL;
  weather_env_copy_original=NULL;
  mini_soccer_set_capability(MINI_SOCCER_REQUIRED_CAPS,1);
  mini_soccer_end();hooks=0;
}
int main(void) {
  module.load_size=0x38e8700u;
  module.load_base=module.load_virtbase=(uintptr_t)calloc(1,module.load_size);
  assert(module.load_base);
  /* Actual startup order: weather patches the shared slot before Mini guards. */
  prepare();install_native_weather(&module);assert(hooks==2);
  assert(weather_environment_hook_owned((void*)(module.load_base+0x387b510u),
      module.load_base+0x2000u+22u*0x2000u));
  mini_soccer_players_install(&module);
  assert(hooks==14 && mini_soccer_available());
  assert(mini_soccer_tmpdb_environment_original==weather_apply_native);
  uint64_t destination;
  memcpy(&destination,(void*)(module.load_base+0x387b518u),8);
  assert(destination==(uintptr_t)&mini_soccer_match_env_from_tmpdb);
  /* Explicit host boundaries replace only non-executable ARM64 callees. */
  weather_env_copy_original=original;
  weather_env_common=mini_soccer_match_env_from_common;
  unsigned char env[0x90];
  for(unsigned pass=0;pass<4;pass++) {
    const int active=pass==1 || pass==2;
    if(active)assert(mini_soccer_begin());else mini_soccer_end();
    rain_choice=pass%2?NX_WEATHER_RAIN:NX_WEATHER_FINE;season=pass%2;
    mini_soccer_match_env_from_tmpdb(env,(void*)0x1234);
    assert(resets==pass+1);
    assert(env[0x17]==(active?4:7));
    assert(env[0x6e]==!active && env[0x6f]==!active);
    assert(env[0x10]==season && env[0x12]==pass%2);
    assert(env[0x20]==2 && env[0x21]==(pass%2?2:0));
    assert(env[0x23]==pass%2 && env[0x24]==pass%2);
    assert(env[0x25]==0xa5); /* Unrelated environment remains intact. */
  }
  /* Missing weather hook is allowed only when the fixture PLT is pristine. */
  prepare();((uint8_t*)module.load_base)[0x38e8680u]^=1;
  install_native_weather(&module);assert(!hooks);
  mini_soccer_players_install(&module);assert(hooks==12 && mini_soccer_available());
  assert((uintptr_t)mini_soccer_tmpdb_environment_original==module.load_base+0x2e000u);
  /* Exact instructions, destination AND original binding must match ownership. */
  for(unsigned corruption=0;corruption<5;corruption++) {
    prepare();install_native_weather(&module);assert(hooks==2);
    if(corruption==0)((uint8_t*)module.load_base)[0x387b510u]^=1;
    if(corruption==1)((uint8_t*)module.load_base)[0x387b518u]^=1;
    if(corruption==2)weather_env_copy_original=original;
    if(corruption==3)((uint8_t*)module.load_base)[0x2e000u]^=1;
    if(corruption==4)((uint8_t*)module.load_base)[0x2000u]^=1;
    mini_soccer_players_install(&module);
    assert(hooks==2 && !mini_soccer_available() && !mini_soccer_begin());
  }
  free((void*)module.load_base);return 0;
}
'''
    source, binary = tmp_path / "startup.c", tmp_path / "startup.exe"
    source.write_text(code, encoding="utf-8")
    built = subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-Wno-unused-function", "-DPES_MINI_SOCCER_EXPERIMENT=1",
                            "-I", str(ROOT / "source"), str(source),
                            str(ROOT / "source/mini_soccer.c"), "-o", str(binary)],
                           capture_output=True, text=True)
    assert built.returncode == 0, built.stdout + built.stderr
    subprocess.run([str(binary)], check=True)
