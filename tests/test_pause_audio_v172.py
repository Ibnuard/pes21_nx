"""Run the production audio edit path against an in-memory native save owner."""
from pathlib import Path
import struct

from pause_audio_test_support import AUDIO_SUPPORT
from test_custom_playlist_native_v120 import run_c
from test_com_defence_v130 import native, _run

ROOT = Path(__file__).resolve().parents[1]


def test_native_menu_save_and_load_map_commentary_and_match_sfx_independently(native):
    read, machine, api, registers = native
    functions = []
    for address, size in ((0x688e574, 172), (0x688e620, 152)):
        digest = 2166136261
        for value in read(address, size):
            digest = ((digest ^ value) * 16777619) & 0xffffffff
        functions.append((address, size, digest))
    vm, mapping = machine(functions)
    mapping(0x81d5a62, 8)
    vm.mem_write(0x81d5a62, read(0x81d5a62, 8))
    boundaries = {0x389fc30: 'save', 0x38c6dd0: 'apply', 0x385ec60: 'get'}
    for address in boundaries:
        mapping(address, 4)
        vm.mem_write(address, struct.pack('<I', 0xd65f03c0))
    calls = []

    def observe(uc, address, size, _):
        if address not in boundaries:
            return
        operation = boundaries[address]
        kind = uc.reg_read(registers.UC_ARM64_REG_W0)
        value = struct.unpack('<f', struct.pack('<I', uc.reg_read(registers.UC_ARM64_REG_S0)))[0]
        calls.append((operation, kind))
        if operation == 'get':
            uc.reg_write(registers.UC_ARM64_REG_S0, struct.unpack('<I', struct.pack('<f', .25))[0])
        else:
            assert value == .25
        uc.reg_write(registers.UC_ARM64_REG_PC, uc.reg_read(registers.UC_ARM64_REG_LR))

    vm.hook_add(api.UC_HOOK_CODE, observe)
    for kind, applied in enumerate((0, 1, 3, 2)):
        calls.clear()
        vm.reg_write(registers.UC_ARM64_REG_S0, struct.unpack('<I', struct.pack('<f', .25))[0])
        _run(vm, registers, 0x688e620, kind)
        assert calls == [('save', kind), ('apply', applied)]
        calls.clear()
        _run(vm, registers, 0x688e574, kind, 0x1001000)
        assert calls == [('get', kind), ('apply', applied)]
        assert struct.unpack('<f', vm.mem_read(0x1001000, 4))[0] == .25


def test_volume_edits_save_the_correct_native_field_and_apply_only_its_option(tmp_path):
    run_c(tmp_path, r'''
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define PES_PAUSE_INPUT_LEFT 5u
#define PES_PAUSE_INPUT_RIGHT 6u
#define PES_PAUSE_INPUT_DECIDE 3u
static unsigned volume_calls, volume_kind, chant_calls;
static uint32_t pause_settings_chant = 1u;
static float volume_value;
static int32_t set_volume(uint32_t kind, float volume) {
  ++volume_calls; volume_kind=kind; volume_value=volume; return 0;
}
static int mini_soccer_presentation_sync(uint32_t enabled) {
  assert(enabled==pause_settings_chant); ++chant_calls; return 1;
}
''' + AUDIO_SUPPORT + r'''
int main(void) {
  const unsigned saved_types[] = {3,2,0,1};
  const unsigned option_types[] = {2,3,0,1};
  const char *labels[] = {"COMMENTARY VOLUME","MATCH SFX VOLUME","MENU SFX VOLUME","MUSIC VOLUME"};
  for (unsigned row=0;row<4;++row) {
    pause_audio_test_reset();
    volume_calls=chant_calls=0;
    assert(!strcmp(pause_audio_options[row].label,labels[row]));
    assert(!strcmp(pause_audio_value(row),"100%"));
    pause_audio_adjust(row,PES_PAUSE_INPUT_LEFT);
    assert(saved_calls==1 && saved_kind==saved_types[row]);
    assert(volume_calls==1 && volume_kind==option_types[row]);
    assert(fabsf(volume_value-.9f)<.00001f);
    for (unsigned saved=0;saved<4;++saved)
      assert(fabsf(saved_audio[saved]-(saved==saved_types[row]?.9f:1.f))<.00001f);
    assert(chant_calls==(row==PAUSE_AUDIO_MATCH_SFX));
    assert(playlist_volume_calls==(row==PAUSE_AUDIO_MUSIC));
    if(row==PAUSE_AUDIO_MUSIC) assert(fabsf(playlist_volume_value-.9f)<.00001f);
    /* A fresh display snapshot is reconstructed from the saved native value. */
    memset(pause_audio_percent,0,sizeof(pause_audio_percent));
    pause_audio_refresh();
    assert(!strcmp(pause_audio_value(row),"90%"));
    pause_audio_adjust(row,PES_PAUSE_INPUT_RIGHT);
    assert(!strcmp(pause_audio_value(row),"100%"));
    const unsigned old_calls=saved_calls;
    pause_audio_adjust(row,PES_PAUSE_INPUT_RIGHT);
    assert(saved_calls==old_calls);
    pause_audio_adjust(row,PES_PAUSE_INPUT_DECIDE);
    assert(!strcmp(pause_audio_value(row),"0%"));
    const unsigned at_zero=saved_calls;
    pause_audio_adjust(row,PES_PAUSE_INPUT_LEFT);
    assert(saved_calls==at_zero);
  }
  pause_audio_test_reset();
  save_failed=1; volume_calls=chant_calls=0;
  pause_audio_adjust(PAUSE_AUDIO_COMMENTARY,PES_PAUSE_INPUT_LEFT);
  assert(saved_calls==1 && !volume_calls && !chant_calls);
  assert(!strcmp(pause_audio_value(PAUSE_AUDIO_COMMENTARY),"100%"));
  save_failed=0;
  saved_audio[0]=NAN; saved_audio[1]=2.f; saved_audio[2]=-.5f; saved_audio[3]=.375f;
  pause_audio_refresh();
  assert(!strcmp(pause_audio_value(PAUSE_AUDIO_COMMENTARY),"38%"));
  assert(!strcmp(pause_audio_value(PAUSE_AUDIO_MATCH_SFX),"0%"));
  assert(!strcmp(pause_audio_value(PAUSE_AUDIO_MENU_SFX),"100%"));
  assert(!strcmp(pause_audio_value(PAUSE_AUDIO_MUSIC),"100%"));
  assert(pause_audio_match_gain()==0.f);
  assert(!strcmp(pause_audio_value(PAUSE_AUDIO_COUNT),""));
  const unsigned final_calls=saved_calls;
  pause_audio_adjust(PAUSE_AUDIO_COUNT,PES_PAUSE_INPUT_LEFT);
  assert(saved_calls==final_calls);
  pause_audio_get_saved=NULL;
  assert(!strcmp(pause_audio_value(PAUSE_AUDIO_COMMENTARY),"N/A"));
}
''')
