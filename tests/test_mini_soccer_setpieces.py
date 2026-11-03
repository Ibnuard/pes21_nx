"""Compact native corner destinations; no full-match or Switch emulation.

Optional ARM64 probes use only a few pages of the user's compatible library.
No native bytes, formation tables or disassembly are stored in this test.
"""
from pathlib import Path
import ctypes
import faulthandler
import hashlib
import math
import os
import re
import shutil
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "source/mini_soccer_setpieces.inc"
NATIVE_SHA = "a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187"
LENGTH = 52.56 * math.sqrt(.5) * .75
WIDTH = 34.06 * math.sqrt(.5)


class Vector(ctypes.Structure):
    _fields_ = [("x", ctypes.c_float), ("y", ctypes.c_float), ("z", ctypes.c_float)]


def u32(buffer, offset, value):
    struct.pack_into("<I", buffer, offset, value)


def pointer(buffer, offset, target):
    struct.pack_into("<Q", buffer, offset, ctypes.addressof(target))


def snapshot(positions):
    return [(p.x, p.y, p.z) for p in positions]


@pytest.fixture(scope="module")
def adapter(tmp_path_factory):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for the corner adapter")
    folder = tmp_path_factory.mktemp("mini-corners")
    source = SOURCE.read_text(encoding="utf-8")
    code = '#include "mini_soccer.h"\nstatic int active;\n'
    code += 'int mini_soccer_active(void){return active;}\nvoid set_active(int v){active=v;}\n'
    code += source.split("static int mini_setpiece_guard", 1)[0].replace("static ", "")
    code += r'''
void *memcpy(void *dst, const void *src, size_t n) {
  unsigned char *d=dst; const unsigned char *s=src;
  for(size_t i=0;i<n;i++) d[i]=s[i];
  return dst;
}
void *memset(void *dst, int value, size_t n) {
  unsigned char *d=dst;
  for(size_t i=0;i<n;i++) d[i]=(unsigned char)value;
  return dst;
}
void *test_registry, *test_ai[2];
unsigned corner_calls, adjust_calls, goalkick_calls;
void *registry(void) {return test_registry;}
void *team_ai(const void *r, uint32_t side) {return side<2 ? test_ai[side] : 0;}
void corner(void *self, const void *input, void *formation, MiniSoccerVector *p) {
  ++corner_calls;
  for(unsigned i=0;i<11;++i) p[i]=(MiniSoccerVector){42.0f,1.0f,-3.0f};
}
void adjust(void *self, uint32_t kind, const void *constants) {
  ++adjust_calls;
  if(kind<=1) {
    void *f=mini_setpiece_pointer(self,0xba8);
    MiniSoccerVector *p=(MiniSoccerVector *)((uint8_t *)f+0x3ba4+kind*0x84);
    for(unsigned i=0;i<11;++i) p[i]=(MiniSoccerVector){42.0f,1.0f,-3.0f};
  }
}
void goalkick(void *self, const void *input, void *formation, MiniSoccerVector *p) {
  ++goalkick_calls;
  for(unsigned i=0;i<11;++i) p[i]=(MiniSoccerVector){42.0f,1.0f,-3.0f};
}
unsigned restart_calls, restart_phase_calls;
uintptr_t restart_args[4];
MiniSoccerVector restart_result;
MiniSoccerVector restart(uint32_t kind, const float *field,
    const MiniSoccerVector *point, uint32_t player) {
  ++restart_calls;
  restart_args[0]=kind; restart_args[1]=(uintptr_t)field;
  restart_args[2]=(uintptr_t)point; restart_args[3]=player;
  return restart_result;
}
MiniSoccerVector restart_phase(uint32_t kind, const float *field,
    uint32_t phase, uint32_t side) {
  ++restart_phase_calls;
  restart_args[0]=kind; restart_args[1]=(uintptr_t)field;
  restart_args[2]=phase; restart_args[3]=side;
  return restart_result;
}
void goal_ball(uint32_t kind, const float *field,
    const MiniSoccerVector *point, MiniSoccerVector *out) {
  *out=mini_setpiece_goal_ball(kind, field, *point);
}
void restart_test(uint32_t kind, const float *field,
    const MiniSoccerVector *point, uint32_t player, MiniSoccerVector *out) {
  *out=mini_setpiece_restart(kind, field, point, player);
}
void restart_phase_test(uint32_t kind, const float *field,
    uint32_t phase, uint32_t side, MiniSoccerVector *out) {
  *out=mini_setpiece_restart_phase(kind, field, phase, side);
}
void context(void *r, void *a, void *b) {
  test_registry=r; test_ai[0]=a; test_ai[1]=b;
  mini_setpiece_registry=registry; mini_setpiece_team_ai=team_ai;
  mini_setpiece_corner_original=corner; mini_setpiece_adjust_original=adjust;
  mini_setpiece_goalkick_original=goalkick;
  mini_setpiece_restart_original=restart; mini_setpiece_restart_phase_original=restart_phase;
  restart_calls=restart_phase_calls=0;
  corner_calls=adjust_calls=goalkick_calls=0;
}
'''
    cfile = folder / "adapter.c"
    dll = folder / ("adapter.dll" if os.name == "nt" else "adapter.so")
    cfile.write_text(code, encoding="utf-8")
    flags = ["-nostdlib", "-Wl,--entry,0"] if os.name == "nt" else []
    subprocess.run([compiler, "-shared", "-std=c11", "-O2", "-Wall", "-Wextra", "-fno-builtin",
                    *flags, "-I", str(ROOT / "source"), str(cfile), "-o", str(dll)],
                   check=True, capture_output=True, text=True)
    directory = os.add_dll_directory(str(Path(compiler).parent)) if os.name == "nt" else None
    was_enabled = faulthandler.is_enabled()
    if os.name == "nt" and was_enabled:
        faulthandler.disable()
    lib = ctypes.CDLL(str(dll))
    lib._directory = directory
    lib.set_active.argtypes = [ctypes.c_int]
    lib.context.argtypes = [ctypes.c_void_p] * 3
    lib.mini_setpiece_targets.argtypes = [ctypes.c_void_p] * 4 + [ctypes.c_uint32] * 2 + [ctypes.c_void_p]
    lib.mini_setpiece_targets.restype = ctypes.c_int
    lib.mini_setpiece_offence_count.argtypes = [ctypes.c_void_p]
    lib.mini_setpiece_corner.argtypes = [ctypes.c_void_p] * 4
    lib.mini_setpiece_adjust.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p]
    lib.mini_setpiece_goalkick.argtypes = [ctypes.c_void_p] * 4
    lib.mini_setpiece_goalkick_targets.argtypes = [ctypes.c_void_p] * 3 + [ctypes.c_uint32] * 2 + [ctypes.c_void_p]
    lib.mini_setpiece_goalkick_targets.restype = ctypes.c_int
    lib.goal_ball.argtypes = [ctypes.c_uint32] + [ctypes.c_void_p] * 3
    lib.restart_test.argtypes = [ctypes.c_uint32, ctypes.c_void_p, ctypes.c_void_p,
                                 ctypes.c_uint32, ctypes.c_void_p]
    lib.restart_phase_test.argtypes = [ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32,
                                       ctypes.c_uint32, ctypes.c_void_p]
    try:
        yield lib
    finally:
        if os.name == "nt" and was_enabled:
            faulthandler.enable()


@pytest.fixture
def state(adapter):
    match = ctypes.create_string_buffer(0x1800)
    ai = [ctypes.create_string_buffer(0xb900) for _ in range(2)]
    formation = ctypes.create_string_buffer(0x7e00)
    field = (ctypes.c_float * 18)()
    field[0], field[1] = LENGTH, WIDTH
    field[4], field[5] = (52.56 - 5.5) * math.sqrt(.5) * .75, 9.16 * math.sqrt(.5)
    field[6], field[7] = (52.56 - 16.5) * math.sqrt(.5) * .75, 20.16 * math.sqrt(.5)
    field[8] = 41.56 * math.sqrt(.5) * .75
    positions = (Vector * 11)(*(Vector(42, 1, -3) for _ in range(11)))
    registry = ctypes.create_string_buffer(0x4a20)
    team = ctypes.create_string_buffer(0x6c80)
    owner = ctypes.create_string_buffer(0xbb0)
    input_data = ctypes.create_string_buffer(0x140)
    writer = ctypes.create_string_buffer(0xb900)
    for side in range(2):
        ai[side][0x254] = bytes([1 if side == 0 else 255])
        for order, role in ((0, 5), (2, 1), (4, 1), (6, 5), (7, 0), (9, 12)):
            match[0x1708 + side * 11 + order] = b"\x01"
            u32(ai[side], 0x4c00 + order * 4, role)
    for index, order in enumerate([2, 4, 6, 9] + [11] * 7):
        u32(formation, 0x7c94 + index * 4, order)
    u32(match, 0x116c, 3)
    u32(match, 0x1514, 4)
    u32(match, 0x1518, 0)
    u32(match, 0x16fc, 0)
    struct.pack_into("<f", match, 0x1524, WIDTH)
    pointer(registry, 0x4f0, match)
    pointer(registry, 0x4a10, field)
    pointer(team, 0x6c78, writer)
    pointer(owner, 0xba8, formation)
    u32(owner, 0x228, 0)
    pointer(input_data, 0, field)
    pointer(input_data, 0x10, ai[0])
    pointer(input_data, 0x18, ai[0])
    pointer(input_data, 0x28, match)
    input_data[0x10c] = b"\x01"
    adapter.context(registry, ai[0], ai[1])
    adapter.set_active(1)
    return dict(match=match, ai=ai, formation=formation, field=field, positions=positions,
                registry=registry, team=team, owner=owner, input=input_data, writer=writer)


def apply(adapter, s, side=0, taker=0):
    return adapter.mini_setpiece_targets(s["match"], s["ai"][side if side < 2 else 0], s["formation"],
                                        s["field"], side, taker, s["positions"])


def test_attacking_corner_preserves_keeper_taker_and_excluded_slots(adapter, state):
    s = state
    before = snapshot(s["positions"])
    assert apply(adapter, s) == 1
    after = snapshot(s["positions"])
    for order in (0, 1, 3, 5, 7, 8, 10):
        assert after[order] == before[order]
    # Native heading picks2 and4 remain the two receivers, staggered in depth.
    assert after[2][0] == pytest.approx(LENGTH * .77)
    assert after[4][0] == pytest.approx(LENGTH * .66)
    assert after[6][0] < 0
    assert after[9][0] == pytest.approx(LENGTH * .48)
    assert min(math.dist(after[a], after[b]) for a in (2, 4, 6, 9)
               for b in (2, 4, 6, 9) if a < b) > 7


def test_defending_corner_has_box_cover_edge_and_outlet(adapter, state):
    s = state
    assert apply(adapter, s, side=1) == 1
    after = snapshot(s["positions"])
    assert after[7] == (42, 1, -3)
    xs = [after[i][0] for i in (0, 2, 4, 6, 9)]
    assert max(xs) - min(xs) > 20
    assert len({round(x, 2) for x in xs}) == 5
    for i in (0, 2, 4, 6, 9):
        assert -LENGTH < after[i][0] < LENGTH
        assert -WIDTH < after[i][2] < WIDTH
    # Own local+Z is mirrored at the opposing goal; no own defender is skipped
    # if an obsolete local taker from a preceding restart is supplied.
    s["positions"] = (Vector * 11)(*(Vector(42, 1, -3) for _ in range(11)))
    assert apply(adapter, s, side=1, taker=11) == 1
    assert snapshot(s["positions"])[0] != (42, 1, -3)


@pytest.mark.parametrize("side,direction,ball_sign", [(0, 1, 1), (0, -1, 1), (1, -1, -1), (1, 1, -1)])
def test_halftime_and_both_corners_use_current_direction(adapter, state, side, direction, ball_sign):
    s = state
    u32(s["match"], 0x1518, side)
    u32(s["match"], 0x16fc, side * 11)
    s["ai"][side][0x254] = bytes([direction & 255])
    struct.pack_into("<f", s["match"], 0x1524, ball_sign * WIDTH)
    assert apply(adapter, s, side, side * 11) == 1
    assert s["positions"][2].z * direction * ball_sign > 0


@pytest.mark.parametrize("status,restart,active", [(1, 4, 1), (0, 4, 1), (3, 3, 1), (3, 5, 1), (3, 4, 0)])
def test_non_corner_in_play_and_ordinary_modes_unchanged(adapter, state, status, restart, active):
    s = state
    u32(s["match"], 0x116c, status)
    u32(s["match"], 0x1514, restart)
    adapter.set_active(active)
    before = bytes(s["positions"])
    assert apply(adapter, s) == 0
    assert bytes(s["positions"]) == before


def test_red_cards_reduce_runners_and_never_restore_excluded_players(adapter, state):
    s = state
    s["match"][0x1708 + 2] = b"\0"
    s["match"][0x1708 + 4] = b"\0"
    before = bytes(s["match"])
    adapter.mini_setpiece_offence_count(s["team"])
    assert s["writer"][0x6d0] == b"\1"
    assert apply(adapter, s) == 1
    assert s["positions"][2].x == 42 and s["positions"][4].x == 42
    assert sum(s["positions"][i].x > LENGTH * .6 for i in (6, 9)) == 1
    assert any(s["positions"][i].x < 0 for i in (6, 9))
    assert bytes(s["match"]) == before
    u32(s["match"], 0x16fc, 255)  # Native count update can precede taker choice.
    adapter.mini_setpiece_offence_count(s["team"])
    assert s["writer"][0x6d0] == b"\1"


def test_invalid_state_and_inactive_runner_indices_leave_valid_storage_safe(adapter, state):
    s = state
    for index in range(11):
        u32(s["formation"], 0x7c94 + index * 4, [0xffffffff, 7, 0, 10][index % 4])
    assert apply(adapter, s) == 1  # Fallback selects admitted outfield roles.
    assert s["positions"][7].x == 42 and s["positions"][0].x == 42
    before = bytes(s["positions"])
    for side, taker in ((2, 0), (0, 255), (0, 21)):
        assert apply(adapter, s, side, taker) == 0
        assert bytes(s["positions"]) == before
    s["field"][0] = float("nan")
    assert apply(adapter, s) == 0
    assert bytes(s["positions"]) == before


def test_initial_destination_and_running_corner_wrappers_share_layout(adapter, state):
    s = state
    adapter.mini_setpiece_corner(s["owner"], s["input"], s["formation"], s["positions"])
    expected = snapshot(s["positions"])
    assert ctypes.c_uint.in_dll(adapter, "corner_calls").value == 1
    for kind in (0, 1):
        adapter.mini_setpiece_adjust(s["owner"], kind, None)
        output = (Vector * 11).from_buffer(s["formation"], 0x3ba4 + kind * 0x84)
        assert snapshot(output) == expected
    assert ctypes.c_uint.in_dll(adapter, "adjust_calls").value == 2
    adapter.set_active(0)
    adapter.mini_setpiece_corner(s["owner"], s["input"], s["formation"], s["positions"])
    assert snapshot(s["positions"]) == [(42, 1, -3)] * 11
    adapter.mini_setpiece_adjust(s["owner"], 1, None)
    output = (Vector * 11).from_buffer(s["formation"], 0x3c28)
    assert snapshot(output) == [(42, 1, -3)] * 11


@pytest.fixture(scope="module")
def native():
    library = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not library.is_file():
        pytest.skip("Optional legally supplied compatible PES21 libUE4.so required")
    ucapi = pytest.importorskip("unicorn")
    regs = pytest.importorskip("unicorn.arm64_const")
    stream = library.open("rb")
    assert hashlib.file_digest(stream, "sha256").hexdigest() == NATIVE_SHA
    stream.seek(0)
    header = stream.read(64)
    phoff = struct.unpack_from("<Q", header, 32)[0]
    size, count = struct.unpack_from("<HH", header, 54)
    stream.seek(phoff)
    segments = []
    for _ in range(count):
        kind, flags, offset, address, _, filesz, memsz, align = struct.unpack("<IIQQQQQQ", stream.read(size))
        if kind == 1:
            segments.append((address, offset, filesz))

    def read(address, length):
        for start, offset, filesz in segments:
            if start <= address and address + length <= start + filesz:
                stream.seek(offset + address - start)
                return stream.read(length)
        raise AssertionError(f"Address outside supplied file: {address:x}")

    def machine():
        uc = ucapi.Uc(ucapi.UC_ARCH_ARM64, ucapi.UC_MODE_ARM)
        # Only the required code/constants, GOT, and synthetic registry pages.
        for address, size in [(0x62a2000, 0x1000), (0x63e8000, 0x3000), (0x67e5000, 0x1000),
                              (0x3926000, 0x1000), (0x392c000, 0x1000), (0x81ac000, 0x1000),
                              (0x95c2000, 0x1000), (0x9c39000, 0x1000), (0x1000000, 0x80000)]:
            uc.mem_map(address, size)
        for address, length in [(0x62a230c, 76), (0x67e58a0, 36), (0x63e87ac, 584), (0x63e89f4, 5656),
                                (0x81ace24, 16)]:
            uc.mem_write(address, read(address, length))
        for plt, target in ((0x39268d0, 0x67e58a0), (0x392c010, 0x63e87ac)):
            uc.mem_write(plt, struct.pack("<I", 0x14000000 | (((target - plt) // 4) & 0x3ffffff)))
        uc.mem_write(0x95c2b68, struct.pack("<Q", 0x9c39260))
        uc.mem_write(0x9c39260, struct.pack("<Q", 0x1040000))
        uc.reg_write(regs.UC_ARM64_REG_SP, 0x107f000)
        uc.reg_write(regs.UC_ARM64_REG_LR, 0x1000800)
        return uc

    try:
        yield read, machine, regs
    finally:
        stream.close()


def test_supported_native_abi_fingerprints(native):
    read, _, _ = native
    functions = [(0x62a230c, 76, 0x027e1b2a), (0x63e89f4, 5656, 0x19b9aeac),
                 (0x62b2c2c, 740, 0xa900aa78), (0x67e129c, 16, 0xe64bd888),
                 (0x67e58a0, 36, 0x29ba246c), (0x62b46c0, 1640, 0x3a27d427),
                 (0x63ea00c, 19244, 0x544cd94a), (0x389d5e0, 16, 0xf4cb3a53),
                 (0x38f78d0, 16, 0xa1865d73)]
    for address, length, expected in functions:
        digest = 2166136261
        for byte in read(address, length):
            digest = ((digest ^ byte) * 16777619) & 0xffffffff
        assert digest == expected, hex(address)


def test_real_arm64_count_rule_ordinary_equivalence_and_mini_cap(native, adapter, state):
    _, machine, regs = native
    s = state
    for side in (0, 1):
        for config in (0, 1, 2, 255):
            uc = machine()
            uc.mem_write(0x1040000 + 0x2a80 + side * 0x50, struct.pack("<Q", 0x1050000))
            uc.mem_write(0x1050000 + 0xb8a4, bytes([config]))
            uc.mem_write(0x1010000 + 8, struct.pack("<I", side))
            uc.mem_write(0x1010000 + 0x6c78, struct.pack("<Q", 0x1060000))
            uc.reg_write(regs.UC_ARM64_REG_X0, 0x1010000)
            uc.emu_start(0x62a230c, 0x1000800, count=500)
            assert uc.reg_read(regs.UC_ARM64_REG_PC) == 0x1000800
            expected = uc.mem_read(0x1060000 + 0x6d0, 1)[0]
            u32(s["team"], 8, side)
            s["ai"][side][0xb8a4] = bytes([config])
            adapter.set_active(0)
            adapter.mini_setpiece_offence_count(s["team"])
            assert s["writer"][0x6d0] == bytes([expected])
            adapter.set_active(1)
            adapter.mini_setpiece_offence_count(s["team"])
            assert s["writer"][0x6d0] == b"\x02"


def test_real_arm64_corner_line_reproduction_then_compact_destinations(native, adapter, state):
    read, machine, regs = native
    s = state
    uc = machine()
    team, inp, formation, positions, field, match, ai = (
        0x1001000, 0x1010000, 0x1020000, 0x1030000, 0x1031000, 0x1032000, 0x1050000)
    uc.mem_write(inp, bytes(s["input"]))
    uc.mem_write(formation, bytes(s["formation"]))
    uc.mem_write(positions, bytes(s["positions"]))
    uc.mem_write(field, bytes(s["field"]))
    uc.mem_write(match, bytes(s["match"]))
    uc.mem_write(ai, bytes(s["ai"][0]))
    for offset, address in ((0, field), (0x10, ai), (0x18, ai), (0x28, match)):
        uc.mem_write(inp + offset, struct.pack("<Q", address))
    # Identify the native Line dispatch from its bounded jump table, rather
    # than assuming the enum value from the visible strategy labels.
    table = read(0x81ace24, 8)
    tactic = next(i for i, branch in enumerate(table) if 0x63e881c + branch * 4 == 0x63e8860)
    uc.mem_write(ai + 0xb8a8, struct.pack("<I", tactic))
    uc.mem_write(team + 0x228, struct.pack("<I", 0))
    for register, value in zip((regs.UC_ARM64_REG_X0, regs.UC_ARM64_REG_X1,
                               regs.UC_ARM64_REG_X2, regs.UC_ARM64_REG_X3),
                              (team, inp, formation, positions)):
        uc.reg_write(register, value)
    uc.emu_start(0x63e89f4, 0x1000800, count=3000)
    assert uc.reg_read(regs.UC_ARM64_REG_PC) == 0x1000800
    output = bytes(uc.mem_read(positions, ctypes.sizeof(s["positions"])))
    ctypes.memmove(s["positions"], output, len(output))
    native_x = [s["positions"][i].x for i in (2, 4, 6, 9)]
    assert max(native_x) - min(native_x) < .001
    assert native_x[0] == pytest.approx(s["field"][8])
    assert apply(adapter, s) == 1
    corrected_x = [s["positions"][i].x for i in (2, 4, 6, 9)]
    assert max(corrected_x) - min(corrected_x) > 20
    assert sum(x > LENGTH * .6 for x in corrected_x) == 2


def test_installation_is_atomic_guarded_and_calls_original_bodies():
    source = SOURCE.read_text(encoding="utf-8")
    install = source.split("static void mini_soccer_setpieces_install", 1)[1]
    assert "MINI_SOCCER_CAP_SETPIECES, 0" in install
    assert "MINI_SOCCER_CAP_SETPIECES, 1" in install
    assert install.index("goto unavailable") < install.index("hook_arm64")
    assert "0x389d5e0u" in install and "0x38f78d0u" in install
    assert "mini_setpiece_corner_original(self, input, formation, positions);" in source
    assert "mini_setpiece_adjust_original(self, kind, constants);" in source
