"""Native input ABI and local COM ownership regressions.

Optional native tests execute small functions from the user's compatible
library. No game image, animation, or disassembly is copied into this tree.
"""
from pathlib import Path
import os
import struct
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def test_host_runtime_ownership_and_difficulty_guards(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    exe = tmp_path / "com-defence.exe"
    build = subprocess.run([compiler, "-std=c11", "-O1", "-Wall", "-Wextra",
        (ROOT / "tests/test_com_defence_v130.c").as_posix(), "-o", exe.as_posix()],
        capture_output=True, text=True, timeout=60)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=20)
    assert run.returncode == 0, run.stdout + run.stderr
    assert "COM defence v130: pass" in run.stdout


@pytest.fixture(scope="module")
def native():
    path = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not path.is_file():
        pytest.skip("Optional legally supplied compatible PES21 libUE4.so required")
    api = pytest.importorskip("unicorn")
    regs = pytest.importorskip("unicorn.arm64_const")
    stream = path.open("rb")
    header = stream.read(64)
    assert header[:6] == b"\x7fELF\x02\x01"
    start = struct.unpack_from("<Q", header, 32)[0]
    stride, count = struct.unpack_from("<HH", header, 54)
    stream.seek(start)
    segments = []
    for _ in range(count):
        kind, _, offset, address, _, length, _, _ = struct.unpack("<IIQQQQQQ", stream.read(stride))
        if kind == 1:
            segments.append((address, offset, length))

    def read(address, length):
        for start, offset, size in segments:
            if start <= address and address + length <= start + size:
                stream.seek(offset + address - start)
                return stream.read(length)
        raise AssertionError(f"Outside native ELF: {address:x}+{length:x}")

    def machine(functions=()):
        uc = api.Uc(api.UC_ARCH_ARM64, api.UC_MODE_ARM)
        pages = set()
        def mapping(address, length):
            for page in range(address & ~4095, (address + length + 4095) & ~4095, 4096):
                if page not in pages:
                    uc.mem_map(page, 4096)
                    pages.add(page)
        for address, length, digest in functions:
            raw = read(address, length)
            actual = 2166136261
            for byte in raw:
                actual = ((actual ^ byte) * 16777619) & 0xffffffff
            assert actual == digest, f"Unsupported native ABI at {address:x}"
            mapping(address, length)
            uc.mem_write(address, raw)
        mapping(0x1000000, 0x20000)
        uc.reg_write(regs.UC_ARM64_REG_SP, 0x101f000)
        return uc, mapping

    yield read, machine, api, regs
    stream.close()


def _run(uc, r, entry, *args, stop=0x1000800):
    for i, value in enumerate(args):
        uc.reg_write(getattr(r, f"UC_ARM64_REG_X{i}"), value)
    uc.reg_write(r.UC_ARM64_REG_LR, stop)
    uc.emu_start(entry, stop, count=12000)
    assert uc.reg_read(r.UC_ARM64_REG_PC) == stop


def _ptr(uc, address, value):
    uc.mem_write(address, struct.pack("<Q", value))


def _word(uc, address, value):
    uc.mem_write(address, struct.pack("<I", value & 0xffffffff))


@pytest.mark.parametrize("side,player,pad,direction", [(0, 4, 0, 1), (2, 15, 1, -1)])
def test_native_constructors_feed_real_think_manager_with_accessor_then_cursor(native, side, player, pad, direction):
    """Execute both native constructors and Manager::Exec up to the actual
    List::Update call. Addresses come from arguments, never a hand-built
    ThinkUnitInputData fixture.
    """
    _, machine, api, r = native
    uc, mapping = machine(((0x668fd9c, 64, 0x8180b6c9),
        (0x66902fc, 180, 0x38af9897), (0x6697750, 636, 0xc803d519),
        (0x68135d0, 64, 0xe7f3ea89)))
    control, cursor, accessor = 0x1001000, 0x1001100, 0x1001200
    global_registry, vector, command = 0x1002000, 0x1004000, 0x1005000
    manager, output, ai = 0x1006000, 0x100b000, 0x100e000
    unit, history = 0x100d000, 0x100d100
    uc.mem_write(cursor, bytes([side]))
    uc.mem_write(ai + 0x254, bytes([direction & 255]))
    _word(uc, cursor + 0x10, pad)
    _ptr(uc, accessor, unit)
    _word(uc, history, 1 << 9)
    _ptr(uc, 0x101f000, vector)
    # Stack arguments follow the native C++ constructor signature.
    _word(uc, 0x101f008, 0)
    _word(uc, 0x101f010, 0)
    _word(uc, 0x101f018, 27)
    _run(uc, r, 0x668fd9c, command, global_registry, 3, player,
         control, accessor, cursor, 0)
    assert struct.unpack("<QQ", uc.mem_read(command + 0x10, 16)) == (cursor, accessor)
    mapping(0x95c2b68, 8)
    _ptr(uc, 0x95c2b68, 0x1001f00)
    _ptr(uc, 0x1001f00, global_registry)
    for off in (0x18, 0x28, 0x30, 0x48, 0x50):
        _ptr(uc, output + off, 0x100c000 + off * 2)
    for address in (0x388d1a0, 0x389d450, 0x39268d0, 0x3820f60, 0x38cc850, 0x38e3780):
        mapping(address, 4)
        uc.mem_write(address, struct.pack("<I", 0xd65f03c0))
    uc.mem_write(0x389d450, struct.pack("<I", 0x14000000 | ((0x66902fc - 0x389d450) // 4)))
    observed = []
    def boundary(uc, address, size, unused):
        if address == 0x39268d0:
            assert uc.reg_read(r.UC_ARM64_REG_W1) == (side == 2)
            uc.reg_write(r.UC_ARM64_REG_X0, ai)
        elif address == 0x38cc850:
            observed.append(bytes(uc.mem_read(uc.reg_read(r.UC_ARM64_REG_X1), 0x64)))
        elif address == 0x38e3780:
            observed.append(uc.reg_read(r.UC_ARM64_REG_X0))
            uc.reg_write(r.UC_ARM64_REG_X0, history)
    uc.hook_add(api.UC_HOOK_CODE, boundary)
    # Stop at the call target after native Manager::Exec constructed its input.
    _run(uc, r, 0x6697750, manager, command, 0x100f000, output, stop=0x38cc850)
    thought = bytes(uc.mem_read(uc.reg_read(r.UC_ARM64_REG_X1), 0x64))
    assert struct.unpack_from("<QQQ", thought, 8) == (accessor, vector, cursor)
    assert struct.unpack_from("<II", thought, 0x20) == (3, player)
    assert thought[0x5d] == direction & 255
    # A real PadAccessor method must receive the accessor, whose first word
    # is an input unit; it must never receive the cursor record.
    _run(uc, r, 0x68135d0, struct.unpack_from("<Q", thought, 8)[0], 9, 0)
    assert observed[-1] == unit
    assert uc.reg_read(r.UC_ARM64_REG_W0) == 1
    assert struct.unpack("<i", uc.mem_read(cursor + 0x10, 4))[0] == pad


def test_native_defence_check_level_is_competitive_not_mobile_zero(native):
    _, machine, _, r = native
    uc, _ = machine(((0x68019d4, 8, 0x14f9e6db),))
    for kind in range(4):
        _run(uc, r, 0x68019d4, kind)
        assert uc.reg_read(r.UC_ARM64_REG_W0) == 5


def test_native_stale_personal_id_enters_cursor_commands_until_complete_cpu_transition(native):
    _, machine, api, r = native
    uc, mapping = machine(((0x668e988, 388, 0x0ff9a70d),
        (0x67feb64, 80, 0x4b2b8a2b), (0x67fe944, 16, 0xaec792a5)))
    registry, info, command, cursor_input = 0x1002000, 0x1003000, 0x1005000, 0x1005100
    cursor = info + 5 * 0xa0
    mapping(0x95c2b68, 8)
    mapping(0x9583548, 8)
    _ptr(uc, 0x95c2b68, 0x1001f00)
    _ptr(uc, 0x1001f00, registry)
    _ptr(uc, registry + 0x310, info)
    _ptr(uc, 0x9583548, 0x1001f08)
    _ptr(uc, 0x1001f08, 0x1001000)
    _ptr(uc, 0x1001000, 0x1001100)
    _ptr(uc, 0x1001100 + 0x340, 0x1000900)
    uc.mem_write(0x1000900, struct.pack("<II", 0x52800000, 0xd65f03c0))
    for address in (0x38b9c20, 0x38ccb80, 0x38345f0, 0x38a6810, 0x38df640):
        mapping(address, 8)
        uc.mem_write(address, struct.pack("<II", 0x52800000, 0xd65f03c0))
    uc.mem_write(0x38ccb80, struct.pack("<I", 0x14000000 | ((0x67fe944 - 0x38ccb80) // 4)))
    _word(uc, cursor_input + 0x28, 5)
    uc.mem_write(cursor, bytes([2]))
    uc.mem_write(cursor + 0x0d, b"\x01")
    _word(uc, cursor + 0x10, -1)
    _word(uc, cursor + 0x18, 0)
    _word(uc, cursor + 0x20, 15)
    original_cursor = bytes(uc.mem_read(cursor, 0xa0))
    dispatched = []
    def observe(uc, address, size, unused):
        if address == 0x38df640:
            dispatched.append(uc.reg_read(r.UC_ARM64_REG_X2))
    uc.hook_add(api.UC_HOOK_CODE, observe)
    _run(uc, r, 0x668e988, 0x1006000, command, cursor_input, 0)
    assert dispatched == [cursor_input]
    _run(uc, r, 0x67feb64, cursor, 1)
    transitioned = bytes(uc.mem_read(cursor, 0xa0))
    assert struct.unpack_from("<I", transitioned, 0x18)[0] == 32
    assert struct.unpack_from("<I", transitioned, 0x20)[0] == 15
    assert transitioned[0] == 2
    permitted = {3, 4, 5, 12, 13, *range(16, 20), *range(24, 28)}
    assert all(a == b for i, (a, b) in enumerate(zip(original_cursor, transitioned)) if i not in permitted)
    _run(uc, r, 0x668e988, 0x1006000, command, cursor_input, 0)
    assert dispatched == [cursor_input]


@pytest.mark.parametrize("level", range(7))
def test_native_budget_flag_overrides_every_com_level_without_changing_stored_level(native, level):
    _, machine, _, r = native
    uc, mapping = machine(((0x6829524, 60, 0xe3cc157f),
        (0x682121c, 32, 0xf5263f5f), (0x6829560, 12, 0xc6afee6c),
        (0x6829590, 16, 0xa2d0efa0)))
    mapping(0x38e6390, 4)
    uc.mem_write(0x38e6390, struct.pack("<I", 0x14000000 | ((0x682121c - 0x38e6390) // 4)))
    ai, value = 0x1003000, 0x1001000
    _run(uc, r, 0x682121c, value, level)
    raw = struct.unpack("<I", uc.mem_read(value, 4))[0]
    assert raw == level * 100
    _run(uc, r, 0x6829560, ai, raw, 1)
    _run(uc, r, 0x6829590, ai, 1)
    _run(uc, r, 0x6829524, ai)
    assert uc.reg_read(r.UC_ARM64_REG_W0) == 0
    assert struct.unpack("<I", uc.mem_read(ai + 0xa294, 4))[0] == raw
    _run(uc, r, 0x6829590, ai, 0)
    _run(uc, r, 0x6829524, ai)
    assert uc.reg_read(r.UC_ARM64_REG_W0) == raw


def test_com_guard_installer_native_fingerprints(native):
    read, _, _, _ = native
    functions = ((0x67feb64, 80, 0x4b2b8a2b), (0x67e129c, 16, 0xe64bd888),
        (0x668e988, 388, 0x0ff9a70d), (0x6829560, 12, 0xc6afee6c),
        (0x6829590, 16, 0xa2d0efa0), (0x67fe944, 16, 0xaec792a5),
        (0x6829524, 60, 0xe3cc157f), (0x392c590, 16, 0x70ab7178),
        (0x387f020, 16, 0x91218c80), (0x38493a0, 16, 0x8a792d47))
    for address, length, expected in functions:
        value = 2166136261
        for byte in read(address, length):
            value = ((value ^ byte) * 16777619) & 0xffffffff
        assert value == expected, hex(address)


def test_penalty_pad_fallback_uses_native_cursor_field(tmp_path):
    """Idle penalty callbacks can lack PlayerNo; their fallback must not read
    unrelated PadAccessor storage as a physical controller number.
    """
    import re
    import shutil
    import subprocess
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for penalty callback regression")
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    function = re.search(r"static uint32_t match_native_penalty_input_pad\(.*?\n\}",
                         hooks, re.S).group(0)
    source = tmp_path / "penalty-pad.c"
    source.write_text("#include <stdint.h>\n#include <string.h>\n#include <assert.h>\n" + function + r'''
int main(void) {
    _Alignas(8) unsigned char input[0x80]={0}, cursor[0xa0]={0}, accessor[0x20]={0};
    void *p=accessor; memcpy(input+8,&p,sizeof(p));
    p=cursor; memcpy(input+0x18,&p,sizeof(p));
    uint32_t player=UINT32_MAX; memcpy(input+0x24,&player,4);
    for (int32_t pad=0;pad<2;++pad) {
        int32_t poison=pad^1;
        memcpy(cursor+16,&pad,4); memcpy(accessor+16,&poison,4);
        assert(match_native_penalty_input_pad(input)==(uint32_t)pad);
        player=pad?4u:15u; memcpy(input+0x24,&player,4);
        assert(match_native_penalty_input_pad(input)==(uint32_t)(pad^1));
        player=UINT32_MAX; memcpy(input+0x24,&player,4);
    }
    p=0; memcpy(input+0x18,&p,sizeof(p));
    assert(match_native_penalty_input_pad(input)==0u);
    assert(match_native_penalty_input_pad(0)==0u);
    return 0;
}
''', encoding="utf-8")
    executable = tmp_path / "penalty-pad.exe"
    built = subprocess.run([compiler, "-std=c11", "-O1", str(source), "-o", str(executable)],
                           capture_output=True, text=True, timeout=30)
    assert built.returncode == 0, built.stdout + built.stderr
    run = subprocess.run([str(executable)], capture_output=True, text=True, timeout=10)
    assert run.returncode == 0, run.stdout + run.stderr
