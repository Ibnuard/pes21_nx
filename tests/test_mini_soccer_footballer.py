"""Real fixed-player policy plus optional owned ARM64 cursor/camera probes.

The host adapter exercises production ownership and lifecycle logic. ARM64
checks execute bounded native readers with explicit settings boundaries; they
do not establish a rendered Switch camera or an entire played match.
"""
import ctypes
import faulthandler
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "source/mini_soccer_footballer.inc"
SHA = "a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187"


@pytest.fixture(scope="module")
def adapter(tmp_path_factory):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for footballer ownership adapter")
    folder = tmp_path_factory.mktemp("mini-footballer")
    core = (ROOT / "source/mini_soccer_players.inc").read_text(encoding="utf-8")
    code = '#include "mini_soccer.h"\n#include <string.h>\n'
    code += 'static int mini_story_knockout_active(void){return 0;}\n'
    code += core.split("static void mini_soccer_players_install", 1)[0]
    code += r'''
typedef struct { uintptr_t load_base,load_virtbase; size_t load_size; } so_module;
static uint32_t hook_count;
static void hook_arm64(uintptr_t source,uintptr_t target) {
  (void)source; (void)target; hook_count++;
}
static void scene_runtime_note(const char *category,const char *text) {
  (void)category; (void)text;
}
static const char *guard_names[] = {
'''
    guards = re.findall(r'\{"([^"]+)", (\d+)u, 0x([0-9a-f]+)u\}', SOURCE.read_text())
    code += "\n".join('"' + name + '",' for name, _, _ in guards)
    code += r'''
};
static uintptr_t so_try_find_addr_rx(so_module *module,const char *name) {
  for(unsigned i=0;i<sizeof(guard_names)/sizeof(guard_names[0]);i++) {
    const char *a=guard_names[i],*b=name;
    while(*a && *a==*b) { a++; b++; }
    if(*a==*b) return module->load_virtbase+0x1000u+i*0x4000u;
  }
  return 0;
}
#include "mini_soccer_footballer.inc"
int install(void *backing,size_t size) {
  so_module m={(uintptr_t)backing,0x10000000u,size}; hook_count=0;
  return mini_soccer_footballer_install(&m);
}
uint32_t hooks(void) { return hook_count; }
'''
    code += r'''
static unsigned char global[0x2b80], info[0x1600], orders[0x100], match[0x3000];
static unsigned char plan[0x500], team_ai[0xb000];
void *memcpy(void *dst, const void *src, size_t n) {
  unsigned char *d=dst; const unsigned char *s=src;
  for(size_t i=0;i<n;i++) d[i]=s[i]; return dst;
}
void *memset(void *dst, int value, size_t n) {
  unsigned char *d=dst; for(size_t i=0;i<n;i++) d[i]=(unsigned char)value; return dst;
}
static void *registry(void) { return global; }
static const void *get_orders(const void *g, uint32_t side) {
  (void)g; return side==0u ? orders : NULL;
}
static uint32_t player_from_member(const void *o, uint32_t m) {
  if(m<40u) for(uint32_t i=0;i<11u;i++)
    if(mini_footballer_read(o,4u+i*4u)==m) return i;
  return 255u;
}
static uint32_t common_member(const void *p,uint32_t slot) {
  return slot<40u ? ((const uint8_t *)p)[0x1b4u+slot] : 255u;
}
static uint32_t get_order(const void *p,uint32_t member) {
  for(uint32_t i=0;i<40u;i++) if(mini_footballer_read(p,4u+i*4u)==member) return i;
  return 255u;
}
static void set_member(void *p,uint32_t order,uint32_t member) {
  if(order<40u) mini_footballer_write(p,4u+order*4u,member);
}
void setup(uint32_t seed, uint32_t permuted, uint32_t ready) {
  mini_soccer_set_capability(MINI_SOCCER_REQUIRED_CAPS,1); mini_soccer_begin();
  mini_soccer_players_prepare_match();
  memset(global,0,sizeof(global)); memset(info,0,sizeof(info));
  memset(orders,0,sizeof(orders)); memset(match,0,sizeof(match));
  void *p=info; memcpy(global+0x310,&p,sizeof(p));
  mini_soccer_native_registry=registry;
  mini_soccer_native_match_info=match;
  mini_footballer_get_orders=get_orders;
  mini_footballer_get_player=player_from_member;
  mini_footballer_installed=1;
  mini_soccer_common_member=common_member;
  mini_soccer_native_order=get_order;
  mini_soccer_order_member=set_member;
  MiniSoccerNativeTeam *t=&mini_soccer_native_teams[0]; t->ready=ready;
  for(uint32_t slot=0;slot<11u;slot++) {
    const uint32_t actor=permuted ? (slot*7u+5u)%11u : slot;
    t->plan_slot[actor]=slot; t->member_id[actor]=slot+3u;
    mini_footballer_write(orders,4u+actor*4u,slot+3u);
    if(mini_soccer_plan_slot_enabled(slot)) {
      t->admitted |= 1u<<actor; match[0x1708u+actor]=1;
    }
  }
  for(uint32_t i=0;i<24u;i++) {
    unsigned char *c=info+i*0xa0u; c[0]=1u; c[1]=i; c[0xd]=1u;
    mini_footballer_write(c,0x10,UINT32_MAX);
    mini_footballer_write(c,0x20,255u); mini_footballer_write(c,0x24,255u);
    mini_footballer_write(info,0x1508+i*4u,4u);
  }
  info[0]=0u; info[0xd]=0u;
  mini_footballer_write(info,0x10,0u);
  mini_footballer_write(info,0x20,10u); mini_footballer_write(info,0x24,10u);
  mini_soccer_footballer_begin(seed);
  /* Most policy cases start at an already committed synthetic plan boundary.
   * The loader/Pre ordering case below deliberately leaves this gate closed. */
  if(ready) mini_footballer_waiting_plan=0u;
}
void ready(void) { mini_soccer_footballer_cursor_info_ready(info); }
void set_ready(uint32_t ready) { mini_soccer_native_teams[0].ready=ready; }
void finalize(void) {
  memset(plan,0,sizeof(plan)); memset(team_ai,0,sizeof(team_ai));
  for(uint32_t slot=0;slot<40u;slot++) plan[0x14u+0x1b4u+slot]=slot<11u ? slot+3u : slot;
  mini_soccer_plan_ready_notify=mini_footballer_plan_ready;
  mini_soccer_plan_to_team_pre(orders,team_ai,plan,0u);
}
void change(uint32_t slot,uint32_t player) { mini_footballer_set_player(info+slot*0xa0u,player); }
uint32_t kind(uint32_t slot) { return mini_footballer_change_type(info,slot); }
uint32_t actor(void) { return mini_footballer_read(info,0x20u); }
uint32_t member(void) { return mini_footballer_member; }
void *cursor_info(void) { return info; }
void *match_info(void) { return match; }
uint32_t plan_slot(uint32_t actor) { return mini_soccer_native_teams[0].plan_slot[actor]; }
void remove_selected(void) {
  const uint32_t a=actor(); if(a<11u) mini_footballer_write(orders,4u+a*4u,39u);
}
void exclude(uint32_t actor) { if(actor<11u) match[0x1708u+actor]=0u; }
void finish(void) { mini_soccer_footballer_end(); }
void prepare(uint32_t seed) { mini_soccer_footballer_prepare_match(seed); }
void camera(void *p) { mini_soccer_footballer_camera_settings(p); }
void set_mode(uint32_t active) { if(!active) mini_soccer_end(); }
void set_installed(uint32_t installed) { mini_footballer_installed=installed; }
int begin(uint32_t seed) { return mini_soccer_footballer_begin(seed); }
'''
    cfile = folder / "footballer.c"
    dll = folder / ("footballer.dll" if os.name == "nt" else "footballer.so")
    cfile.write_text(code, encoding="utf-8")
    flags = ["-nostdlib", "-Wl,--entry,0"] if os.name == "nt" else []
    subprocess.run([compiler, "-std=c11", "-shared", "-O2", "-fno-builtin",
                    "-DPES_MINI_SOCCER_EXPERIMENT=1", *flags, "-I", str(ROOT / "source"),
                    str(cfile), str(ROOT / "source/mini_soccer.c"), "-o", str(dll)],
                   check=True, capture_output=True, text=True)
    directory = os.add_dll_directory(str(Path(compiler).parent)) if os.name == "nt" else None
    enabled = faulthandler.is_enabled()
    if os.name == "nt" and enabled:
        faulthandler.disable()
    lib = ctypes.CDLL(str(dll))
    lib._dll_directory = directory
    lib.cursor_info.restype = ctypes.c_void_p
    lib.match_info.restype = ctypes.c_void_p
    lib.camera.argtypes = [ctypes.c_void_p]
    lib.install.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
    try:
        yield lib
    finally:
        if os.name == "nt" and enabled:
            faulthandler.enable()


@pytest.mark.parametrize("permuted", [0, 1])
def test_random_player_is_admitted_outfielder_and_cannot_switch(adapter, permuted):
    draws = set()
    for seed in range(64):
        adapter.setup(seed, permuted, 1)
        adapter.ready()
        actor = adapter.actor()
        draws.add(actor)
        assert actor < 11
        assert adapter.plan_slot(actor) in (2, 4, 6, 7, 8, 10)
        info = ctypes.string_at(adapter.cursor_info(), 0x1600)
        assert info[0x6c] == 3
        assert struct.unpack_from("<I", info, 0x24)[0] == actor
        assert adapter.kind(0) == 3
        for requested in [0, 1, 8, 10, 11, 255]:
            adapter.change(0, requested)
            assert adapter.actor() == actor
        assert adapter.member() in (5, 7, 9, 10, 11, 13)
    assert len(draws) == 6


def test_binding_waits_for_real_plan_and_preserves_other_cursor_records(adapter):
    adapter.setup(21, 1, 0)
    before = ctypes.string_at(adapter.cursor_info(), 0x1600)
    adapter.ready()
    assert ctypes.string_at(adapter.cursor_info(), 0x1600) == before
    adapter.finalize()
    assert adapter.kind(0) == 3
    after = ctypes.string_at(adapter.cursor_info(), 0x1600)
    assert after[0xa0:0xf00] == before[0xa0:0xf00]
    adapter.change(1, 12)
    assert struct.unpack_from("<I", ctypes.string_at(adapter.cursor_info(), 0x1600), 0xc0)[0] == 12


def test_real_plan_ready_callback_binds_after_loader_and_new_fixture_rerolls(adapter):
    adapter.setup(7, 1, 0)
    adapter.set_ready(1)  # Stale but ready mapping retained from pre-match Hub.
    adapter.ready()  # Native tmpdb loader finishes before final formation.
    assert adapter.member() == 255
    adapter.finalize()  # Production admission bridge invokes registered callback.
    assert adapter.member() < 40
    assert adapter.kind(0) == 3
    assert adapter.plan_slot(adapter.actor()) in (2, 4, 6, 7, 8, 10)
    original = adapter.member()
    adapter.prepare(8)
    adapter.ready()
    assert adapter.member() == 255
    adapter.finalize()
    assert adapter.member() < 40
    assert adapter.member() != original
    adapter.finish()
    assert adapter.kind(0) == 0  # Restore original profile across reused registry.


def test_selection_stays_with_member_when_substituted_and_resets_on_new_fixture(adapter):
    adapter.setup(55, 1, 1)
    adapter.ready()
    selected_member = adapter.member()
    adapter.remove_selected()
    adapter.ready()
    assert adapter.actor() == 255
    assert adapter.member() == selected_member
    adapter.change(0, 2)
    assert adapter.actor() == 255
    adapter.setup(56, 1, 1)
    adapter.ready()
    assert adapter.actor() < 11


def test_red_card_or_injury_is_not_randomly_chosen(adapter):
    for seed in range(12):
        adapter.setup(seed, 0, 1)
        for actor in (2, 4, 6, 7, 8):
            adapter.exclude(actor)
        adapter.ready()
        assert adapter.actor() == 10


def test_exit_restores_native_support_and_normal_switching(adapter):
    adapter.setup(2, 0, 1)
    adapter.ready()
    assert adapter.kind(0) == 3
    adapter.finish()
    assert adapter.kind(0) == 0
    adapter.change(0, 7)
    assert adapter.actor() == 7
    assert ctypes.string_at(adapter.cursor_info(), 0x1600)[0x6c] == 0


def test_player_camera_seeds_all_native_copies_and_rejects_nonfootballer(adapter):
    baseline = bytes(range(32))
    adapter.setup(0, 0, 1)
    camera = ctypes.create_string_buffer(baseline, len(baseline))
    adapter.camera(camera)
    expected = bytearray(baseline)
    for offset in (0, 6, 11):
        expected[offset:offset + 2] = bytes([4, 1])
    assert camera.raw == expected
    adapter.finish()
    adapter.camera(camera)
    assert camera.raw == expected
    adapter.camera(None)
    adapter.set_installed(0)
    assert adapter.begin(0) == 0


@pytest.fixture(scope="module")
def native_functions():
    elfapi = pytest.importorskip("elftools.elf.elffile")
    library = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not library.is_file():
        pytest.skip("Owned compatible libUE4.so fixture unavailable")
    with library.open("rb") as stream:
        assert hashlib.file_digest(stream, "sha256").hexdigest() == SHA
        elf = elfapi.ELFFile(stream)
        dyn = elf.get_section_by_name(".dynsym")
        strings = elf.get_section(dyn["sh_link"]).data()
        names = {}
        for off, info, other, section, address, length in struct.iter_unpack("<IBBHQQ", dyn.data()):
            name = strings[off:strings.find(b"\0", off)].decode()
            if address and length:
                names[name] = (address, length)
        def read(address, length):
            stream.seek(next(elf.address_offsets(address)))
            return stream.read(length)
        guards = re.findall(r'\{"([^"]+)", (\d+)u, 0x([0-9a-f]+)u\}', SOURCE.read_text())
        functions = {}
        for name, length, wanted in guards:
            address, actual = names[name]
            assert actual == int(length)
            raw = read(address, actual)
            hash_value = 2166136261
            for byte in raw:
                hash_value = ((hash_value ^ byte) * 16777619) & 0xffffffff
            assert hash_value == int(wanted, 16), name
            functions[name] = address, raw
        # Both native jump tables are relevant, not just their code readers.
        assert struct.unpack("<I", read(0x85d7980, 4))[0] == 4
        assert struct.unpack("<I", read(0x81cef60, 4))[0] == 8
        for fragment in ["CursorInfo11GetCursorNoE8PlayerNo", "CursorInfo17IsUserControlTeam"]:
            name = next(name for name in names if fragment in name)
            address, length = names[name]
            functions[name] = address, read(address, length)
        yield functions


def test_all_native_installer_guards_and_camera_tables(native_functions):
    assert len(native_functions) == 14


def test_native_installer_rejects_each_unknown_body_table_and_short_module(adapter, native_functions):
    # The executable functions use compact mock aliases. Native read-only
    # table offsets retain their real addresses and are validated separately.
    size = 0x85d7984
    backing = ctypes.create_string_buffer(size)
    guards = re.findall(r'\{"([^"]+)", (\d+)u, 0x([0-9a-f]+)u\}', SOURCE.read_text())
    for index, (name, _, _) in enumerate(guards):
        ctypes.memmove(ctypes.addressof(backing) + 0x1000 + index * 0x4000,
                       native_functions[name][1], len(native_functions[name][1]))
    struct.pack_into("<I", backing, 0x85d7980, 4)
    struct.pack_into("<I", backing, 0x81cef60, 8)
    assert adapter.install(backing, size) == 1
    assert adapter.hooks() == 2
    for offset in [0x1000 + i * 0x4000 for i in range(len(guards))] + [0x85d7980, 0x81cef60]:
        original = backing[offset][0]
        backing[offset] = bytes([original ^ 1])
        assert adapter.install(backing, size) == 0
        assert adapter.hooks() == 0
        backing[offset] = bytes([original])
    assert adapter.install(backing, size - 1) == 0
    assert adapter.hooks() == 0


def test_native_get_cursor_owns_only_selected_actor_and_player_camera_target(adapter, native_functions):
    unicorn = pytest.importorskip("unicorn")
    regs = pytest.importorskip("unicorn.arm64_const")
    vm = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)
    pages = set()
    def write(address, raw):
        for page in range(address & ~4095, (address + len(raw) + 4095) & ~4095, 4096):
            if page not in pages:
                vm.mem_map(page, 4096)
                pages.add(page)
        vm.mem_write(address, raw)
    for address, raw in native_functions.values():
        write(address, raw)
    for address in [0x392ac70, 0x38b5da0, 0x38ec770]:
        write(address, b"\xc0\x03\x5f\xd6")
    write(0x100000000, b"\0" * 0x40000)
    def boundary(vm, address, size, user):
        x0 = vm.reg_read(regs.UC_ARM64_REG_X0)
        if address == 0x392ac70:
            vm.reg_write(regs.UC_ARM64_REG_X0, vm.mem_read(x0, 1)[0])
        elif address == 0x38b5da0:
            vm.reg_write(regs.UC_ARM64_REG_X0, 0x10003a000)
        elif address == 0x38ec770:
            vm.reg_write(regs.UC_ARM64_REG_X0, 0)  # ordinary local fixture mode
        vm.reg_write(regs.UC_ARM64_REG_PC, vm.reg_read(regs.UC_ARM64_REG_LR))
    for address in [0x392ac70, 0x38b5da0, 0x38ec770]:
        vm.hook_add(unicorn.UC_HOOK_CODE, boundary, begin=address, end=address)
    def call(fragment, *args):
        address, _ = next(value for name, value in native_functions.items() if fragment in name)
        for register, value in zip([regs.UC_ARM64_REG_X0, regs.UC_ARM64_REG_X1,
                                    regs.UC_ARM64_REG_X2], args):
            vm.reg_write(register, value)
        vm.reg_write(regs.UC_ARM64_REG_SP, 0x10003f000)
        vm.reg_write(regs.UC_ARM64_REG_LR, 0x100000000)
        vm.emu_start(address, 0x100000000, count=10000)
        assert vm.reg_read(regs.UC_ARM64_REG_PC) == 0x100000000
        return vm.reg_read(regs.UC_ARM64_REG_X0) & 0xffffffff
    adapter.setup(18, 1, 1)
    adapter.ready()
    write(0x100001000, ctypes.string_at(adapter.cursor_info(), 0x1600))
    write(0x100004000, ctypes.string_at(adapter.match_info(), 0x3000))
    selected = adapter.actor()
    for actor in range(22):
        slot = call("CursorInfo11GetCursorNoE8PlayerNo", 0x100001000, actor)
        assert slot == (0 if actor == selected else 24)
    assert call("CameraControl15GetCameraTarget", 0, 0x100004000, 0x100001000) == selected
    # Native AI sees a FIXED owner, never a team-wide auto/manual owner.
    assert call("CursorInfo17IsUserControlTeam", 0x100001000, 0, 2) == 0
    assert call("CursorInfo17IsUserControlTeam", 0x100001000, 0, 3) == 1
    write(0x100009008, struct.pack("<I", 8))
    assert call("VerticalCamera12GetFixTarget", 0x100009000) == 1
    # Original tiny routines and the installed C bodies agree outside mode.
    adapter.finish()
    adapter.ready()
    for requested in [7, 7, 255, 0, 10]:
        before = ctypes.string_at(adapter.cursor_info(), 0x1600)
        write(0x100001000, before)
        call("CursorData11SetPlayerNo", 0x100001000, requested)
        adapter.change(0, requested)
        assert ctypes.string_at(adapter.cursor_info(), 0x1600) == bytes(vm.mem_read(0x100001000, 0x1600))
    for slot in range(24):
        write(0x100001000, ctypes.string_at(adapter.cursor_info(), 0x1600))
        assert adapter.kind(slot) == call("CursorInfo19GetCursorChangeType", 0x100001000, slot)
