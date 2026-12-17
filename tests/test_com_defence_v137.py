"""Production pressure/cover policies and bounded native ABI/consumer checks.

Owned-library and named-record fixtures remain optional and ignored. These
probes establish native contracts, not a rendered or fully played match.
"""
import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess

import pytest

from test_com_defence_v130 import native, _run, _ptr, _word
from test_com_defence_v131 import _stubs, _direct_calls

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "source/com_defence.inc"


@pytest.mark.parametrize("trace", [False, True])
def test_production_pressure_cover_and_regression_scenarios(tmp_path, trace):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for defensive AI adapter")
    exe = tmp_path / "com-v137.exe"
    build = subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra",
        *(["-DPERF_TRACE=1"] if trace else []),
        (ROOT / "tests/test_com_defence_v137.c").as_posix(), "-o", exe.as_posix()],
        capture_output=True, text=True, timeout=60)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=20)
    assert run.returncode == 0, run.stdout + run.stderr
    assert "COM defence v137: pass" in run.stdout


def test_native_pressure_action_setter_reaches_real_player_defence(native):
    """The native writer updates both action records; PlayerDefence::Update
    then selects that real Press action for an outfield CPU actor.
    """
    read, machine, api, r = native
    uc, mapping = machine(((0x6829224, 84, 0xd4ab6fd9),
        (0x7cf8fe0, 364, 0x4f57d3c2)))
    team, glob, inp, player_ai = 0x2000000, 0x1001000, 0x1002000, 0x1003000
    mapping(team, 0xc000); mapping(0x95c2b68, 8)
    _ptr(uc, 0x95c2b68, 0x1000f00); _ptr(uc, 0x1000f00, glob)
    _word(uc, inp + 4, 15); _word(uc, team + 0x4c00 + 4*4, 2)
    calls = _direct_calls(read, 0x6829224, 84) | _direct_calls(read, 0x7cf8fe0, 364) | {0x37ecbf0}
    _stubs(uc, mapping, calls)
    recorded = []
    def environment(uc, address, size, unused):
        if address == 0x39268d0:
            assert uc.reg_read(r.UC_ARM64_REG_W1) == 1
            uc.reg_write(r.UC_ARM64_REG_X0, team)
        elif address in (0x38ac170, 0x37ecbf0):
            recorded.append((address, uc.reg_read(r.UC_ARM64_REG_W1)))
    uc.hook_add(api.UC_HOOK_CODE, environment)
    for kind in (51, 52):
        recorded.clear()
        _run(uc, r, 0x6829224, team, 4, kind)
        assert recorded == [(0x38ac170, kind), (0x37ecbf0, kind)]
        _run(uc, r, 0x7cf8fe0, player_ai, inp)
        assert struct.unpack("<I", uc.mem_read(player_ai + 8, 4))[0] == kind


@pytest.mark.parametrize("candidate", [1., 2., 3., 6., 10.])
def test_native_cover_geometry_consumes_fl26_minimum(native, candidate):
    _, machine, _, r = native
    uc, mapping = machine(((0x63771cc, 64, 0xcf6f3943),))
    # Only this native arithmetic window is executed. Its field address and
    # instructions are also covered by the full Cover::Update fingerprint.
    obj, auxiliary, stack = 0x1001000, 0x1002000, 0x1010000
    mapping(0x7e2a000, 4096)
    uc.reg_write(r.UC_ARM64_REG_X24, obj); uc.reg_write(r.UC_ARM64_REG_X25, auxiliary)
    uc.reg_write(r.UC_ARM64_REG_SP, stack)
    uc.mem_write(stack + 0x60, struct.pack("<4f", candidate, 0, 0, 0))
    for reg in (r.UC_ARM64_REG_S10, r.UC_ARM64_REG_S11, r.UC_ARM64_REG_S12, r.UC_ARM64_REG_S15):
        uc.reg_write(reg, 0)
    outputs = []
    for minimum in (5., 2.):
        uc.mem_write(obj + 0x88, struct.pack("<f", minimum))
        uc.emu_start(0x63771cc, 0x637720c, count=100)
        outputs.append(struct.unpack("<f", struct.pack("<I", uc.reg_read(r.UC_ARM64_REG_S1)))[0])
    assert outputs == [max(candidate, 5.), max(candidate, 2.)]


def test_local_fl26_cover_named_record_values():
    folder = ROOT / "local-debug/com-defence-v131"
    for label, expected in (("mobile", 5.), ("pc", 2.)):
        path = folder / f"{label}-defenceCover.o.bin"
        if not path.is_file():
            pytest.skip("Optional legally supplied Mobile/FL26 defensive cover records unavailable")
        raw = path.read_bytes()
        digest = {"mobile": "3e574d2ad1a4f9a19b5dd707424a25d69f0ae5c1e15349e29d56fec5990b4bfa",
                  "pc": "7819df35e9581648d8d26a7d1db59590b07c566f6c86d73dc795ab1ed51bbd12"}
        assert len(raw) == 144 and hashlib.sha256(raw).hexdigest() == digest[label]
        assert struct.unpack_from("<f", raw, 128)[0] == expected


def test_real_installer_rejects_changed_native_functions_and_plt(native, tmp_path):
    read, _, _, _ = native
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for real installer rejection test")
    text = SOURCE.read_text()
    guards = re.findall(r'\{"([^"]+)", (\d+)u, 0x([0-9a-f]+)u\}', text)
    plts = [(int(a, 16), int(n), int(h, 16)) for a, n, h in
        re.findall(r'com_defence_guard\(module, 0x([0-9a-f]+)u, (\d+)u, 0x([0-9a-f]+)u\)', text)]
    assert len(guards) == 41 and len(plts) == 14
    # Resolve actual exported addresses with a small ELF symbol reader.
    lib = ROOT / "dist/pes21_nx/libUE4.so"
    from elftools.elf.elffile import ELFFile
    with lib.open("rb") as f:
        symbols = ELFFile(f).get_section_by_name(".dynsym")
        real = {name: symbols.get_symbol_by_name(name)[0]["st_value"] for name, _, _ in guards}
    names = ",\n".join('"' + name + '"' for name, _, _ in guards)
    code = r'''
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
typedef struct { uintptr_t load_base, load_virtbase; size_t load_size; } so_module;
static unsigned hooks;
static void hook_arm64(uintptr_t a, uintptr_t b) { (void)a; (void)b; hooks++; }
static int pes_controller_native_pad_lab_active(void) { return 0; }
static int pes_controller_native_pad_lab_two_player(void) { return 0; }
static void scene_runtime_note(const char *a, const char *b) { (void)a; (void)b; }
#define COM_DEFENCE_LOCAL_ARMED() 0
#define COM_DEFENCE_CONFIGURED_LEVEL() 6u
static const char *names[] = {NAMES};
static uintptr_t so_try_find_addr_rx(so_module *m, const char *name) {
  for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++)
    if(!strcmp(names[i],name)) return m->load_virtbase+0x1000+i*0x4000;
  return 0;
}
#include "com_defence.inc"
unsigned run_install(void *p, size_t size) {
  hooks=0; com_defence_installed=0;
  so_module m={(uintptr_t)p,0x10000000u,size}; install_com_defence(&m); return hooks;
}
int main(int argc, char **argv) {
  assert(argc==2); FILE *f=fopen(argv[1],"rb"); assert(f);
  uint32_t size,count; assert(fread(&size,4,1,f)==1 && fread(&count,4,1,f)==1);
  unsigned char *p=calloc(1,size); uint32_t offsets[64]; assert(p && count<=64);
  for(uint32_t i=0;i<count;i++) {
    uint32_t n; assert(fread(&offsets[i],4,1,f)==1 && fread(&n,4,1,f)==1);
    assert(offsets[i]<=size && n<=size-offsets[i]);
    assert(fread(p+offsets[i],1,n,f)==n);
  }
  fclose(f); assert(run_install(p,size)==14);
  for(uint32_t i=0;i<count;i++) {
    p[offsets[i]]^=1; assert(run_install(p,size)==0); p[offsets[i]]^=1;
  }
  assert(run_install(p,0x2000)==0); free(p);
  puts("Native installer: all function and PLT mutations rejected"); return 0;
}
'''.replace("NAMES", names)
    source, exe = tmp_path / "installer.c", tmp_path / "installer.exe"
    source.write_text(code)
    built = subprocess.run([compiler, "-std=c11", "-O2", "-I", (ROOT / "source").as_posix(),
        source.as_posix(), "-o", exe.as_posix()], capture_output=True, text=True, timeout=60)
    assert built.returncode == 0, built.stdout + built.stderr
    size = max(a+n for a, n, _ in plts) + 1
    chunks = []
    for i, (name, length, expected) in enumerate(guards):
        raw = read(real[name], int(length)); value = 2166136261
        for byte in raw: value = ((value ^ byte) * 16777619) & 0xffffffff
        assert value == int(expected, 16), name
        offset = 0x1000 + i*0x4000
        chunks.append((offset, raw))
    for address, length, expected in plts:
        raw = read(address, length); value = 2166136261
        for byte in raw: value = ((value ^ byte) * 16777619) & 0xffffffff
        assert value == expected, hex(address)
        chunks.append((address, raw))
    fixture = tmp_path / "owned-native-functions.bin"
    fixture.write_bytes(struct.pack("<II", size, len(chunks)) +
        b"".join(struct.pack("<II", offset, len(raw)) + raw for offset, raw in chunks))
    ran = subprocess.run([str(exe), str(fixture)], capture_output=True, text=True, timeout=20)
    assert ran.returncode == 0, ran.stdout + ran.stderr
    assert "all function and PLT mutations rejected" in ran.stdout
