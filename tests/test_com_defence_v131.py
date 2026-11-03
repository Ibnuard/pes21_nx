"""Scoped COM admission and experimental FL26 defensive distance policy.

Optional ARM64 checks execute bounded functions from the supplied native ELF.
Synthetic fixtures stub environment queries, never the admission/geometry
decisions under test. Raw game data stays outside the public repository.
"""
from pathlib import Path
import hashlib
import math
import re
import shutil
import struct
import subprocess

import pytest

from test_com_defence_v130 import native, _run, _ptr, _word

ROOT = Path(__file__).resolve().parents[1]


def test_host_scoped_admission_distance_and_lifecycle(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    exe = tmp_path / "com-defence-v131.exe"
    built = subprocess.run([compiler, "-std=c11", "-O1", "-Wall", "-Wextra",
        (ROOT / "tests/test_com_defence_v131.c").as_posix(), "-o", exe.as_posix()],
        capture_output=True, text=True, timeout=60)
    assert built.returncode == 0, built.stdout + built.stderr
    ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=20)
    assert ran.returncode == 0, ran.stdout + ran.stderr
    assert "COM defence v131: pass" in ran.stdout


def test_local_fl26_distance_ratio_fixture():
    """Optional named records extracted by the local parameter audit. Digests
    pin both 48-byte records; archives and extracted bytes are never committed.
    """
    folder = ROOT / "local-debug/com-defence-v131"
    expected = {
        "mobile": "f63ff692cfa6976ad0e503db3ef607d45959a6f3b0839d659a7c6b875bc45752",
        "pc": "14e6dab99cd673506c7bcffd2ade44491111c4535d35f8bee2e4235da5ce7022",
    }
    values = {}
    for name, digest in expected.items():
        path = folder / f"{name}-matchup.o.bin"
        if not path.is_file():
            pytest.skip("Optional local v131 matchup named-record fixtures unavailable")
        raw = path.read_bytes()
        assert len(raw) == 48 and hashlib.sha256(raw).hexdigest() == digest
        values[name] = struct.unpack_from("<2f", raw, 36)
    assert tuple(a / b for a, b in zip(values["pc"], values["mobile"])) == (.5, .5)


def _stubs(uc, mapping, addresses):
    for address in addresses:
        mapping(address, 4)
        uc.mem_write(address, struct.pack("<I", 0xd65f03c0))


def _direct_calls(read, address, size):
    calls = set()
    for i, (instruction,) in enumerate(struct.iter_unpack("<I", read(address, size))):
        if instruction >> 26 != 0b100101:
            continue
        delta = instruction & 0x3ffffff
        if delta & 0x2000000:
            delta -= 0x4000000
        calls.add(address + i * 4 + delta * 4)
    return calls


def _jump(uc, source, target):
    uc.mem_write(source, struct.pack("<I", 0x14000000 | (((target - source) // 4) & 0x3ffffff)))


def test_aapcs64_wrapper_preserves_sret_arguments_and_original_caller(native, tmp_path):
    clang = shutil.which("clang")
    if not clang:
        pytest.skip("Optional AArch64 Clang compiler unavailable")
    source = (ROOT / "source/com_defence.inc").read_text(encoding="utf-8")
    value_type = re.search(r"typedef struct \{ uint32_t words\[8\]; \} com_defence_delay_result;", source).group()
    wrapper = re.search(r"static __attribute__\(\(noinline\)\) com_defence_delay_result com_defence_delay_point\(.*?\n\}", source, re.S).group()
    wrapper = wrapper.replace("static __attribute__((noinline))", "__attribute__((noinline,used))")
    cfile, elf = tmp_path / "sret.c", tmp_path / "sret.o"
    cfile.write_text("typedef unsigned int uint32_t;\ntypedef unsigned long uintptr_t;\n" + value_type + "\n"
        "extern com_defence_delay_result (*com_defence_delay_original)(const void *, uint32_t, uint32_t, uint32_t, float);\n"
        "extern float com_defence_delay_distance(uintptr_t, uint32_t, uint32_t, float);\n" + wrapper + "\n")
    command = [clang, "--target=aarch64-none-elf", "-O2", "-c",
        cfile.as_posix(), "-o", elf.as_posix()]
    built = subprocess.run(command, capture_output=True, text=True, timeout=30)
    assert built.returncode == 0, built.stdout + built.stderr
    _, machine, api, r = native
    uc, mapping = machine()
    payload = elf.read_bytes()
    table, = struct.unpack_from("<Q", payload, 40)
    stride, count = struct.unpack_from("<HH", payload, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", payload, table + i * stride) for i in range(count)]
    code_index = next(i for i, section in enumerate(sections) if section[1] == 1 and section[2] & 4)
    code = sections[code_index]
    instructions = bytearray(payload[code[4]:code[4] + code[5]])
    entry = 0x4000000
    externals = {"com_defence_delay_original": 0x1001000, "com_defence_delay_distance": 0x1002000}
    # Relocate only this tiny project-authored object. No native library image
    # is mapped, and a system AArch64 linker is not required by this check.
    relocations = []
    for section in sections:
        if section[1] != 4 or section[7] != code_index:
            continue
        symbols = sections[section[6]]
        strings = sections[symbols[6]]
        names = payload[strings[4]:strings[4] + strings[5]]
        for offset in range(section[4], section[4] + section[5], 24):
            position, info, addend = struct.unpack_from("<QQq", payload, offset)
            symbol_name, = struct.unpack_from("<I", payload, symbols[4] + (info >> 32) * 24)
            name = names[symbol_name:names.index(0, symbol_name)].decode()
            target = externals[name] + addend
            kind = info & 0xffffffff
            word, = struct.unpack_from("<I", instructions, position)
            if kind == 275:  # ADR_PREL_PG_HI21
                delta = (target >> 12) - ((entry + position) >> 12)
                word = (word & ~((3 << 29) | (0x7ffff << 5))) | ((delta & 3) << 29) | (((delta >> 2) & 0x7ffff) << 5)
            elif kind == 286:  # LDST64_ABS_LO12_NC
                word = (word & ~(0xfff << 10)) | (((target & 0xfff) >> 3) << 10)
            elif kind == 283:  # CALL26
                word = (word & ~0x3ffffff) | (((target - entry - position) // 4) & 0x3ffffff)
            else:
                raise AssertionError(f"Unexpected wrapper relocation {kind}")
            struct.pack_into("<I", instructions, position, word)
            relocations.append(kind)
    assert sorted(relocations) == [275, 283, 286]
    mapping(entry, len(instructions)); uc.mem_write(entry, bytes(instructions))
    _ptr(uc, 0x1001000, 0x1003000)
    _stubs(uc, mapping, (0x1002000, 0x1003000))
    output = 0x1005000
    expected = bytes(range(32))
    calls = []
    def boundary(uc, address, size, unused):
        if address == 0x1002000:
            assert tuple(uc.reg_read(getattr(r, f"UC_ARM64_REG_X{i}")) for i in range(3)) == (0x1000800, 15, 3)
            assert uc.reg_read(r.UC_ARM64_REG_S0) == 0x40800000
            uc.reg_write(r.UC_ARM64_REG_S0, 0x40000000)
            calls.append("policy")
        elif address == 0x1003000:
            assert tuple(uc.reg_read(getattr(r, f"UC_ARM64_REG_X{i}")) for i in range(4)) == (0x1004000, 15, 4, 3)
            assert uc.reg_read(r.UC_ARM64_REG_X8) == output
            assert uc.reg_read(r.UC_ARM64_REG_S0) == 0x40000000
            uc.mem_write(output, expected)
            calls.append("native")
    uc.hook_add(api.UC_HOOK_CODE, boundary)
    uc.reg_write(r.UC_ARM64_REG_X8, output)
    uc.reg_write(r.UC_ARM64_REG_S0, 0x40800000)
    _run(uc, r, entry, 0x1004000, 15, 4, 3)
    assert calls == ["policy", "native"]
    assert bytes(uc.mem_read(output, 32)) == expected


def test_native_main_forms_manual_input_before_cpu_transition_and_ai_input_after(native):
    read, machine, api, r = native
    uc, mapping = machine(((0x66ba034, 4084, 0xb74bf1d2),
        (0x62049bc, 496, 0x46f740d3), (0x68088a8, 44, 0x4dd69df4),
        (0x67feb64, 80, 0x4b2b8a2b)))
    glob, cursor, match = 0x1001000, 0x1002000, 0x1003000
    anime, registry, command_info, command = 0x1006000, 0x1007000, 0x1008000, 0x1009000
    player, ai = 0x2000000, 0x3000000
    mapping(player, 0x20000); mapping(ai, 0xc000)
    mapping(0x95c2b68, 8)
    _ptr(uc, 0x95c2b68, 0x1000f00); _ptr(uc, 0x1000f00, glob)
    _ptr(uc, glob + 0x310, cursor); _ptr(uc, glob + 0x4f0, match)
    _ptr(uc, player + 0x7e8, registry); _ptr(uc, registry + 0x1d0, command_info)
    _ptr(uc, registry + 0xe0, command_info)
    _word(uc, player + 0x18, 15); _word(uc, cursor + 0x20, 15)
    _word(uc, cursor + 0x18, 0); _word(uc, cursor + 0x10, 0)
    _word(uc, match + 0x116c, 1)
    calls = _direct_calls(read, 0x66ba034, 4084)
    _stubs(uc, mapping, calls)
    _jump(uc, 0x38ef9b0, 0x62049bc)
    _jump(uc, 0x38da800, 0x68088a8)
    def query(uc, address, size, unused):
        if address not in calls or address in (0x38ef9b0, 0x38da800):
            return
        values = {0x39268d0: ai, 0x380ef50: anime, 0x39015e0: command,
                  0x3925c20: 21}
        uc.reg_write(r.UC_ARM64_REG_X0, values.get(address, 0))
    uc.hook_add(api.UC_HOOK_CODE, query)
    uc.reg_write(r.UC_ARM64_REG_SP, 0x101f000)
    _run(uc, r, 0x66ba034, player, 0x100b000, stop=0x66ba784)
    assert struct.unpack("<Q", uc.mem_read(player + 0xab90, 8))[0] == command
    uc.reg_write(r.UC_ARM64_REG_SP, 0x101f000)
    _run(uc, r, 0x67feb64, cursor, 1)
    assert struct.unpack("<I", uc.mem_read(cursor + 0x20, 4))[0] == 15
    uc.reg_write(r.UC_ARM64_REG_SP, 0x101f000)
    _run(uc, r, 0x66ba034, player, 0x100b000, stop=0x66ba784)
    assert struct.unpack("<Q", uc.mem_read(player + 0xab90, 8))[0] == 0


@pytest.mark.parametrize("cpu,pad_present", [(0, False), (1, False), (0, True), (1, True)])
def test_native_player_action_admission_distinguishes_ai_from_manual_commands(native, cpu, pad_present):
    _, machine, api, r = native
    uc, mapping = machine(((0x66bf954, 2996, 0x568f4a1c),
        (0x62049bc, 496, 0x46f740d3)))
    glob, cursor, match = 0x1001000, 0x1002000, 0x1003000
    ai, player = 0x2000000, 0x3000000
    input_data, out, pad, pinfo, anime, param = [0x1007000 + i * 0x1000 for i in range(6)]
    mapping(ai, 0xc000); mapping(player, 0xd000)
    mapping(0x95c2b68, 8)
    _ptr(uc, 0x95c2b68, 0x1000f00); _ptr(uc, 0x1000f00, glob)
    _ptr(uc, glob + 0x310, cursor); _ptr(uc, glob + 0x4f0, match)
    _word(uc, player + 0x18, 15); _word(uc, input_data + 4, 15)
    _word(uc, cursor + 0x20, 15); uc.mem_write(cursor + 0xd, bytes([cpu]))
    uc.mem_write(ai + 0x4c10, b"\x02"); _word(uc, match + 0x116c, 1)
    _ptr(uc, input_data + 0x28, pad if pad_present else 0)
    uc.mem_write(pad, b"\x01")
    targets = (0x39268d0, 0x380ef50, 0x3855570, 0x38ef9b0,
               0x38d18e0, 0x38dbc80, 0x38d11f0, 0x392edc0)
    _stubs(uc, mapping, targets)
    uc.mem_write(0x38ef9b0, struct.pack("<I", 0x14000000 | ((0x62049bc - 0x38ef9b0) // 4)))
    observed = []
    def query(uc, address, size, unused):
        values = {0x39268d0: ai, 0x380ef50: anime, 0x3855570: pinfo,
                  0x38d18e0: param, 0x392edc0: 0}
        if address in values:
            uc.reg_write(r.UC_ARM64_REG_X0, values[address])
        if address in (0x38dbc80, 0x38d11f0):
            observed.append(address)
            uc.emu_stop()
    uc.hook_add(api.UC_HOOK_CODE, query)
    args = (player, 0x100f000, input_data, out, pad if pad_present else 0, pinfo)
    for i, value in enumerate(args):
        uc.reg_write(getattr(r, f"UC_ARM64_REG_X{i}"), value)
    uc.reg_write(r.UC_ARM64_REG_LR, 0x1000800)
    uc.emu_start(0x66bf954, 0x1000800, count=3000)
    # A non-null pad command bypasses CPU PlayerAI even with CPU ownership.
    assert observed == [0x38d11f0 if pad_present else 0x38dbc80]


def test_v131_installer_and_two_callsite_fingerprints(native):
    read, _, _, _ = native
    entries = ((0x67e58a0, 36, 0x29ba246c), (0x62049bc, 496, 0x46f740d3),
        (0x66ba034, 4084, 0xb74bf1d2), (0x66bf954, 2996, 0x568f4a1c),
        (0x6415cf0, 1828, 0xe20dec49), (0x6711448, 4256, 0x8d1d9614),
        (0x385adb0, 16, 0x90717325), (0x3858eb0, 16, 0x6c431883),
        (0x386f5c0, 16, 0xfb5f9833))
    for address, size, expected in entries:
        value = 2166136261
        for byte in read(address, size):
            value = ((value ^ byte) * 16777619) & 0xffffffff
        assert value == expected, hex(address)
    for address in (0x6711c20, 0x6711dd0):
        instruction, = struct.unpack("<I", read(address, 4))
        assert instruction >> 26 == 0b100101  # actual BL, not an inferred caller
        delta = instruction & 0x3ffffff
        if delta & 0x2000000:
            delta -= 0x4000000
        assert address + delta * 4 == 0x386f5c0


@pytest.mark.parametrize("direction", [1, -1])
@pytest.mark.parametrize("cut", [2, 3])
def test_native_delay_distance_moves_defensive_target_closer_in_both_halves(native, direction, cut):
    read, machine, api, r = native
    uc, mapping = machine(((0x6415cf0, 1828, 0xe20dec49),
        (0x684644c, 100, 0x84cd5ecf), (0x682d940, 32, 0x220a2719),
        (0x68295c0, 100, 0xb2597fd9)))
    glob, registry, cursor = 0x1001000, 0x1002000, 0x1003000
    ball, field, target, output = 0x1005000, 0x1006000, 0x1007000, 0x1008000
    tactics, ai = 0x2000000, 0x3000000
    mapping(tactics, 0x30000); mapping(ai, 0xc000)
    for page in (0x7e27000, 0x7e2a000, 0x7e30000, 0x7e46000,
                 0x7e53000, 0x7e68000, 0x81a9000, 0x81ad000):
        mapping(page, 4096); uc.mem_write(page, read(page, 4096))
    mapping(0x95c2b68, 8)
    _ptr(uc, 0x95c2b68, 0x1000f00); _ptr(uc, 0x1000f00, glob)
    _ptr(uc, glob + 0x90, ball); _ptr(uc, glob + 0x310, cursor)
    _ptr(uc, glob + 0x4a10, field); _ptr(uc, registry + 0x40, tactics)
    uc.mem_write(field, struct.pack("<ff", 52.56, 34.06))
    uc.mem_write(ai + 0x254, bytes([direction & 255]))
    for offset in (0xa548, 0xa54c, 0xa550, 0xa554):
        _word(uc, ai + offset, 255)
    # No unrelated lateral interception clamp in this collinear fixture.
    uc.mem_write(target + 0x564, struct.pack("<f", 50))
    calls = _direct_calls(read, 0x6415cf0, 1828) | {0x38e8ec0}
    _stubs(uc, mapping, calls)
    _jump(uc, 0x39329f0, 0x684644c)
    _jump(uc, 0x38d1b20, 0x682d940)
    _jump(uc, 0x38328e0, 0x68295c0)
    def fget(reg):
        return struct.unpack("<f", struct.pack("<I", uc.reg_read(reg)))[0]
    def fput(reg, value):
        uc.reg_write(reg, struct.unpack("<I", struct.pack("<f", value))[0])
    def query(uc, address, size, unused):
        if address == 0x39268d0:
            uc.reg_write(r.UC_ARM64_REG_X0, ai)
        elif address in (0x38d3ac0, 0x38ef9b0):
            uc.reg_write(r.UC_ARM64_REG_W0, 255)
        elif address == 0x37e8660:  # queried ball carrier press point
            fput(r.UC_ARM64_REG_S0, 10 * direction)
            fput(r.UC_ARM64_REG_S1, 0); fput(r.UC_ARM64_REG_S2, 0)
        elif address == 0x389bf30:
            fput(r.UC_ARM64_REG_S0, math.atan2(fget(r.UC_ARM64_REG_S0), fget(r.UC_ARM64_REG_S1)))
        elif address == 0x38e8ec0:
            fput(r.UC_ARM64_REG_S0, math.sin(math.radians(fget(r.UC_ARM64_REG_S0))) * fget(r.UC_ARM64_REG_S1))
        elif address == 0x3855570:
            uc.reg_write(r.UC_ARM64_REG_X0, target)
        elif address == 0x38cea90:
            fput(r.UC_ARM64_REG_S0, 1)
    uc.hook_add(api.UC_HOOK_CODE, query)
    positions = []
    for distance in (4.0, 2.0):
        uc.reg_write(r.UC_ARM64_REG_X8, output)
        fput(r.UC_ARM64_REG_S0, distance)
        _run(uc, r, 0x6415cf0, registry, 15, 4, cut)
        positions.append(struct.unpack("<fff", uc.mem_read(output, 12)))
        # Result keeps its ball-carrier anchor and native directional metadata.
        assert struct.unpack("<fff", uc.mem_read(output + 12, 12)) == (10 * direction, 0, 0)
    assert positions[0][0] == pytest.approx(6 * direction, abs=1e-5)
    assert positions[1][0] == pytest.approx(8 * direction, abs=1e-5)
    assert positions[0][1:] == pytest.approx((0, 0), abs=1e-5)
    assert positions[1][1:] == pytest.approx((0, 0), abs=1e-5)
