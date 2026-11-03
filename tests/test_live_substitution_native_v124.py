"""Run live reservation transactions against the owned native ARM64 routines.

The host C transaction calls the real CanReserved/SetMemberChangeReserved,
reservation lookup and cancellation through a bounded pipe to Unicorn. No
game code or player data is embedded. This is an ABI/transaction test, not
an executed Switch Pause window or gameplay simulation.
"""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess

import pytest

from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]
NATIVE_SHA = 'a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187'
SYMBOLS = {
    'CAN': '_ZN5tmpdb9SquadData11CanReservedE8MemberIdS1_',
    'RESERVE': '_ZN5tmpdb9SquadData23SetMemberChangeReservedE8MemberIdS1_',
    'INFO': '_ZNK5tmpdb9SquadData21GetChangeReservedInfoEh',
    'CANCEL': '_ZN5tmpdb9SquadData22SetChangeReserveCancelEj',
    'ELIGIBLE': '_ZN5tmpdb9SquadData15CanChangeMemberE8MemberIdS1_',
}


class ReservationProbe:
    """Map only the bounded native transaction functions, with no callbacks."""

    def __init__(self, library):
        from elftools.elf.elffile import ELFFile
        from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
        import unicorn.arm64_const as regs

        self.file = library.open('rb')
        self.elf = ELFFile(self.file)
        self.dyn = self.elf.get_section_by_name('.dynsym')
        self.uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.uc.mem_map(0x100000000, 0x400000)
        self.heap, self.stop = 0x100100000, 0x100000000
        self.uc.reg_write(regs.UC_ARM64_REG_CPACR_EL1, 3 << 20)
        strings = self.elf.get_section(self.dyn['sh_link']).data()
        wanted = set(SYMBOLS.values())
        self.symbols = {}
        mapped = set()
        for offset, info, other, section, address, size in struct.iter_unpack(
                '<IBBHQQ', self.dyn.data()):
            name = strings[offset:strings.find(b'\0', offset)].decode()
            if name in wanted:
                self.symbols[name] = address
                for page in range(address & ~4095, (address + size + 4095) & ~4095, 4096):
                    if page not in mapped:
                        self.uc.mem_map(page, 4096)
                        mapped.add(page)
                self.file.seek(next(self.elf.address_offsets(address)))
                self.uc.mem_write(address, self.file.read(size))
        assert wanted == self.symbols.keys()
        # Audited one internal call in SetMemberChangeReserved. Resolve that
        # PLT entry to the actual CanChangeMember instructions, without
        # emulating a loader or introducing a modeled eligibility result.
        reserve = self.symbols[SYMBOLS['RESERVE']]
        self.file.seek(next(self.elf.address_offsets(reserve + 24)))
        branch = struct.unpack('<I', self.file.read(4))[0]
        assert branch & 0xfc000000 == 0x94000000
        displacement = branch & 0x03ffffff
        if displacement & 0x02000000:
            displacement -= 0x04000000
        plt = reserve + 24 + displacement * 4
        self.uc.mem_map(plt & ~4095, 4096)
        target = self.symbols[SYMBOLS['ELIGIBLE']]
        self.uc.mem_write(plt, struct.pack('<I', 0x14000000 | (((target - plt) // 4) & 0x03ffffff)))
        self.squads = [self.alloc(0x1000), self.alloc(0x1000)]
        for squad in self.squads:
            players = self.alloc(40 * 0x2c0)
            self.write(squad + 0x178, struct.pack('<QQQ', players,
                       players + 40 * 0x2c0, players + 40 * 0x2c0))
            # Sparse, shuffled MemberIds ensure no test assumes MemberId is
            # vector index, starting order or the displayed bench row.
            ids = [(i * 7) % 40 for i in range(18)]
            self.write(squad + 0x334, b''.join(struct.pack('<I', x) for x in ids)
                       + b'\xff\0\0\0' * 22)
            self.write(squad + 0x3f8, b'\x03')
            self.write(squad + 0x3f9, b'\xff\xff\0\0' * 6)

    def alloc(self, length):
        value = self.heap
        self.heap += (length + 31) & ~31
        assert self.heap < 0x100400000
        return value

    def write(self, address, value):
        self.uc.mem_write(address, value)

    def call(self, address, *values):
        import unicorn.arm64_const as regs
        for i, value in enumerate(values):
            self.uc.reg_write(getattr(regs, f'UC_ARM64_REG_X{i}'), value)
        self.uc.reg_write(regs.UC_ARM64_REG_SP, 0x1000ff000)
        self.uc.reg_write(regs.UC_ARM64_REG_LR, self.stop)
        self.uc.emu_start(address, self.stop, count=10000)
        assert self.uc.reg_read(regs.UC_ARM64_REG_PC) == self.stop
        return self.uc.reg_read(regs.UC_ARM64_REG_X0)

    def request(self, command, side, first, second=0):
        if command == 'STATUS':
            players = int.from_bytes(self.uc.mem_read(self.squads[side] + 0x178, 8), 'little')
            self.write(players + first * 0x2c0 + 0x78, struct.pack('<I', second))
            return 0
        value = self.call(self.symbols[SYMBOLS[command]], self.squads[side], first, second)
        if command == 'INFO':
            import unicorn.arm64_const as regs
            value = self.uc.reg_read(regs.UC_ARM64_REG_X0)
            return int.from_bytes(self.uc.mem_read(value, 4), 'little')
        return value


def test_live_transactions_preserve_native_eligibility_and_limits(tmp_path):
    library = Path(os.environ.get('PES21_NX_LIBUE4', ROOT / 'dist/pes21_nx/libUE4.so'))
    if not library.is_file():
        pytest.skip('Owned compatible libUE4.so required (PES21_NX_LIBUE4)')
    pytest.importorskip('unicorn')
    pytest.importorskip('elftools')
    compiler = shutil.which('gcc') or shutil.which('clang')
    if not compiler:
        pytest.skip('Host C compiler required')
    with library.open('rb') as stream:
        assert hashlib.file_digest(stream, 'sha256').hexdigest() == NATIVE_SHA
    hooks = (ROOT / 'source/ue4_hooks.c').read_text(encoding='utf-8')
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define PREMATCH_GAMEPLAN_MAX_PLAYERS 40u
#define debugPrintf(...) ((void)0)
static struct {void *squad_data;} exhibition_gameplan_sides[2];
static uint64_t live_substitution_locked[2];
static uint32_t request(const char *name,void *s,uint32_t a,uint32_t b) {
 unsigned value;
 printf("%s %u %u %u\n",name,(unsigned)(uintptr_t)s-1u,a,b);fflush(stdout);
 assert(scanf("%u",&value)==1);return value;
}
static int live_squad_can_reserve(void *s,uint32_t out,uint32_t in){return request("CAN",s,out,in);}
static int live_squad_reserve(void *s,uint32_t out,uint32_t in){return request("RESERVE",s,out,in);}
static const uint8_t *live_squad_reservation_info(const void *s,uint32_t i){
 static uint32_t info;info=request("INFO",(void*)s,i,0);return (const uint8_t*)&info;
}
static void live_squad_cancel_reservation(void *s,uint32_t i){request("CANCEL",s,i,0);}
static unsigned pair(unsigned side,unsigned out,unsigned in){
 for(unsigned i=0;i<6;i++) {
  const uint8_t *p=live_squad_reservation_info(exhibition_gameplan_sides[side].squad_data,i);
  if(p[0]==in && p[1]==out)return 1;
 }return 0;
}
'''
    code += function(hooks, 'live_gameplan_lock_substitutions')
    code += function(hooks, 'live_gameplan_change_substitution')
    code += r'''
int main(void){
 exhibition_gameplan_sides[0].squad_data=(void*)1;
 exhibition_gameplan_sides[1].squad_data=(void*)2;
 // Native map: order 8 is MemberId 16, order 11 is MemberId 37;
 // order 12 is MemberId 4 and order 13 is MemberId 11.
 assert(live_gameplan_change_substitution(0,16,37));assert(pair(0,16,37));
 // Edit, undo and repeat pending changes against the actual native slots.
 assert(live_gameplan_change_substitution(0,37,4));assert(pair(0,16,4));
 assert(live_gameplan_change_substitution(0,4,16));assert(!pair(0,16,4));
 assert(live_gameplan_change_substitution(0,16,37));
 assert(live_gameplan_change_substitution(0,23,4));
 assert(live_gameplan_change_substitution(0,30,11));
 assert(!live_gameplan_change_substitution(0,0,18)); // fourth reservation
 assert(pair(0,16,37) && pair(0,23,4) && pair(0,30,11));
 assert(live_gameplan_change_substitution(0,37,18)); // replace at limit
 assert(pair(0,16,18));
 assert(!live_gameplan_change_substitution(0,18,19)); // unregistered bench
 assert(pair(0,16,18)); // rejection restored actual native pending pair
 request("STATUS",exhibition_gameplan_sides[0].squad_data,39,2);
 assert(!live_gameplan_change_substitution(0,18,39)); // registered, ineligible
 assert(pair(0,16,18));
 assert(live_gameplan_change_substitution(1,16,37)); // independent AWAY
 live_gameplan_lock_substitutions(0,1);
 assert(live_substitution_locked[0]==((1ULL<<16)|(1ULL<<23)|(1ULL<<30)));
 assert(!live_substitution_locked[1]);
 assert(!live_gameplan_change_substitution(0,18,16));
 puts("DONE");fflush(stdout);return 0;
}
'''
    cfile, executable = tmp_path / 'live.c', tmp_path / 'live.exe'
    cfile.write_text(code)
    subprocess.run([compiler, '-std=c11', str(cfile), '-o', str(executable)], check=True)
    probe = ReservationProbe(library)
    child = subprocess.Popen([str(executable)], stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        requests = 0
        while True:
            line = child.stdout.readline().strip()
            if line == 'DONE':
                break
            assert line, child.stderr.read()
            command, side, first, second = line.split()
            result = probe.request(command, int(side), int(first), int(second))
            requests += 1
            assert requests < 500
            child.stdin.write(str(result) + '\n')
            child.stdin.flush()
        assert child.wait(timeout=5) == 0, child.stderr.read()
        assert requests > 50
    finally:
        if child.poll() is None:
            child.kill()
        child.communicate(timeout=5)
        probe.file.close()
