"""Bench registration changes use the actual shared native transaction.

The imported native calls are modeled with the eighteen-member/full-roster
fixture. Raw tap/drag dispatch has separate cases in test_gameplan_editor.
"""
from pathlib import Path
import hashlib
import os
import shutil
import struct
import subprocess

import pytest
from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]
CASES = ['reserve-first', 'registered-first', 'two-registered', 'office',
         'live', 'rejected', 'two-reserves', 'away', 'starter-refused', 'native-reject']


@pytest.mark.parametrize('case', CASES)
def test_bench_reorder_publishes_identity_without_touching_starting_eleven(tmp_path, case):
    compiler = shutil.which('gcc') or shutil.which('clang')
    if not compiler:
        pytest.skip('Host C compiler required')
    hooks = (ROOT / 'source/ue4_hooks.c').read_text(encoding='utf-8')
    source = (ROOT / 'tests/prematch_lineup_stubs.inc').read_text()
    source += '\n'.join(function(hooks, name) for name in (
        'exhibition_matchplan_common_side', 'exhibition_prematch_commit_refused',
        'exhibition_sync_prematch_lineup', 'exhibition_save_matchplan_sides',
        'master_league_office_lineup_valid', 'prematch_gameplan_replace_player'))
    cases = (ROOT / 'tests/prematch_lineup_cases.inc').read_text()
    source += function(cases, 'init') + function(cases, 'assert_consistent')
    source += r'''
#define PREMATCH_GAMEPLAN_NO_SELECTION UINT32_MAX
enum {PES_PREMATCH_GAMEPLAN_AREA_FIELD=0,PES_PREMATCH_GAMEPLAN_AREA_BENCH=1};
typedef struct {unsigned char player_id[16];} PrematchGameplanPlayer;
typedef struct {void *squad_data;uint32_t selected_area,selected_index,bench_focus;
 PrematchGameplanPlayer players[15];} PrematchGameplanSide;
static PrematchGameplanSide exhibition_gameplan_sides[2];
static unsigned rebases,refreshes,fail_rebase;
static int exhibition_rebase_prepared_matchplan(void){rebases++;return !fail_rebase;}
static PrematchGameplanPlayer *prematch_gameplan_nth_player(PrematchGameplanSide *s,uint32_t starting,uint32_t index){
 assert(!starting);return index<15?&s->players[index]:NULL;
}
static void prematch_gameplan_save_and_refresh(uint32_t side){
 refreshes++;assert(side<2);if(!office_editor)assert(exhibition_save_matchplan_sides(1u<<side));
}
static void refuse_native(void *s,const void *a,const void *b){(void)a;(void)b;((TestSquad*)s)->order[17]=2;}
'''
    source += function(hooks, 'prematch_gameplan_swap_bench')
    source += r'''
int main(void){
 init();unsigned side=CASE==7?1:0;
 PrematchGameplanSide *view=&exhibition_gameplan_sides[side];view->squad_data=&squads[side];
 for(unsigned i=0;i<15;i++)memcpy(view->players[i].player_id,squads[side].key[i+11],16);
 view->selected_area=PES_PREMATCH_GAMEPLAN_AREA_BENCH;view->selected_index=10;view->bench_focus=0;
 TestSquad before[2];memcpy(before,squads,sizeof(before));
 unsigned first=10,second=0;
 if(CASE==1){first=0;second=10;}
 if(CASE==2){first=0;second=6;}
 if(CASE==3){office_editor=1;exhibition_plan_ready=0;memset(match_bytes,0,sizeof(match_bytes));}
 if(CASE==4)live_gameplan_window=(void*)1;
 if(CASE==5)fail_rebase=1;
 if(CASE==6){first=10;second=14;}
 if(CASE==8)memcpy(view->players[0].player_id,squads[side].key[4],16);
 if(CASE==9)match_replace_squad_player=refuse_native;
 prematch_gameplan_swap_bench(side,first,second);
 if(CASE==4 || CASE==5 || CASE==6 || CASE==8 || CASE==9){
  assert(!memcmp(before,squads,sizeof(before))&&!refreshes);
  assert(view->selected_area==PES_PREMATCH_GAMEPLAN_AREA_BENCH&&view->selected_index==10);
  assert(rebases==(CASE==5 || CASE==9));assert(copies==destroys);return 0;
 }
 for(unsigned i=0;i<11;i++)assert(squads[side].member_uid[i]==before[side].member_uid[i]&&squads[side].order[i]==before[side].order[i]);
 assert(!memcmp(&before[1-side],&squads[1-side],sizeof(TestSquad)));
 if(CASE==2){
  assert(get_order(&squads[side],squads[side].key[11])==17);
  assert(get_order(&squads[side],squads[side].key[17])==11);
 }else{
  assert(get_order(&squads[side],squads[side].key[21])==11);
  assert(get_member(&squads[side],squads[side].key[21])<18);
  assert(get_order(&squads[side],squads[side].key[11])==255);
 }
 assert(view->selected_area==PREMATCH_GAMEPLAN_NO_SELECTION&&view->selected_index==PREMATCH_GAMEPLAN_NO_SELECTION);
 assert(view->bench_focus==(CASE==2?6u:0u)&&refreshes==1&&rebases==(CASE!=3));
 if(CASE!=3){assert_consistent(side);assert_consistent(1-side);}
 return 0;
}
'''
    source = source.replace('CASE', str(CASES.index(case)))
    cfile, executable = tmp_path / 'bench.c', tmp_path / 'bench.exe'
    cfile.write_text(source)
    compiled = subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
                               '-Wno-unused-function', '-Wno-unused-variable',
                               str(cfile), '-o', str(executable)], capture_output=True, text=True)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    result = subprocess.run([str(executable)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr


def test_owned_native_registered_bench_order_exchange_preserves_starters():
    """Execute the real native bench-order branch, without modeling its writes."""
    library = Path(os.environ.get('PES21_NX_LIBUE4', ROOT / 'dist/pes21_nx/libUE4.so'))
    if not library.is_file():
        pytest.skip('Optional owned PES21 libUE4.so fixture required')
    ucapi = pytest.importorskip('unicorn')
    regs = pytest.importorskip('unicorn.arm64_const')
    elfapi = pytest.importorskip('elftools.elf.elffile')
    with library.open('rb') as stream:
        assert hashlib.file_digest(stream, 'sha256').hexdigest() == 'a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187'
        elf = elfapi.ELFFile(stream)
        dyn = elf.get_section_by_name('.dynsym')
        strings = elf.get_section(dyn['sh_link']).data()
        wanted = '_ZN5tmpdb9SquadData19ReplacedSquadMemberERKNS_5Coach11TacticsKindENS_14SwapMemberInfoES5_RNS_16RoleSelectOptionE'
        for offset, info, other, section, address, length in struct.iter_unpack('<IBBHQQ', dyn.data()):
            if strings[offset:strings.find(b'\0', offset)].decode() == wanted:
                break
        else:
            raise AssertionError('Supported native replacement export is unavailable')
        stream.seek(next(elf.address_offsets(address)))
        raw = stream.read(length)
    import faulthandler
    was_enabled = faulthandler.is_enabled()
    if os.name == 'nt' and was_enabled:
        faulthandler.disable() # Windows Unicorn JIT raises handled SEH probes.
    try:
        vm = ucapi.Uc(ucapi.UC_ARCH_ARM64, ucapi.UC_MODE_ARM)
        vm.mem_map(address & ~4095, ((address + length + 4095) & ~4095) - (address & ~4095))
        vm.mem_write(address, raw)
        vm.mem_map(0x100000000, 0x20000)
        squad, tactic, first, second, option = [0x100001000 + i * 0x1000 for i in range(5)]
        before = bytearray(0x1000)
        struct.pack_into('<40I', before, 0x334, *range(40))
        vm.mem_write(squad, bytes(before))
        vm.mem_write(first, struct.pack('<6I', 11, 11, 101, 102, 103, 104))
        vm.mem_write(second, struct.pack('<6I', 17, 17, 201, 202, 203, 204))
        for index, value in enumerate([squad, tactic, first, second, option]):
            vm.reg_write(getattr(regs, f'UC_ARM64_REG_X{index}'), value)
        vm.reg_write(regs.UC_ARM64_REG_CPACR_EL1, 3 << 20)
        vm.reg_write(regs.UC_ARM64_REG_SP, 0x10001f000)
        vm.reg_write(regs.UC_ARM64_REG_LR, 0x100000000)
        vm.emu_start(address, 0x100000000, count=10000)
        assert vm.reg_read(regs.UC_ARM64_REG_PC) == 0x100000000
        assert vm.reg_read(regs.UC_ARM64_REG_W0) == 1
        expected = before[:]
        struct.pack_into('<I', expected, 0x334 + 11 * 4, 17)
        struct.pack_into('<I', expected, 0x334 + 17 * 4, 11)
        assert bytes(vm.mem_read(squad, 0x1000)) == expected
    finally:
        if os.name == 'nt' and was_enabled:
            faulthandler.enable()
