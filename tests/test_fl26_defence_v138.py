"""Optional owned PC machine-code probes; no game bytes are stored here.

These execute a difficulty getter and one selector fragment, not a PC match.
Set FL27_EXE (or FL26_EXE) and PES21_NX_LIBUE4 to compatible local inputs.
"""
import hashlib
import os
from pathlib import Path
import struct

import pytest

from test_com_defence_v130 import native, _run, _word


@pytest.fixture(scope="module")
def fl26():
    path = Path(os.environ.get("FL27_EXE") or os.environ.get("FL26_EXE", "D:/Games/SP Football Life 2026/FL_2026.exe"))
    if not path.is_file():
        pytest.skip("Optional compatible FL27_EXE or FL26_EXE unavailable")
    api = pytest.importorskip("unicorn")
    regs = pytest.importorskip("unicorn.x86_const")
    with path.open("rb") as stream:
        digest = hashlib.sha256()
        for chunk in iter(lambda: stream.read(2 * 1024 * 1024), b""):
            digest.update(chunk)
        assert digest.hexdigest() in {
            "7c27ecb303b71331e36f9ccd8ac879f0f0d8c56c754bd4d0d2e9c8353464f847",
            "327c6df6c485f4993111f3dbb84315b49447aba5b120caf4267d7a0324983454",
        }, "Unsupported PC executable"
        stream.seek(0x3c)
        pe = struct.unpack("<I", stream.read(4))[0]
        stream.seek(pe)
        header = stream.read(24)
        assert header[:6] == b"PE\0\0\x64\x86"
        count, optional = struct.unpack_from("<H", header, 6)[0], struct.unpack_from("<H", header, 20)[0]
        stream.seek(pe + 24 + optional)
        sections = []
        for _ in range(count):
            section = stream.read(40)
            _, rva, size, offset = struct.unpack_from("<IIII", section, 8)
            sections.append((rva, offset, size))

        def read(address, length):
            for start, offset, size in sections:
                if start <= address and address + length <= start + size:
                    stream.seek(offset + address - start)
                    result = stream.read(length)
                    assert len(result) == length
                    return result
            raise AssertionError(f"Outside PC PE: {address:x}+{length:x}")

        def checked(address, length, expected):
            raw = read(address, length)
            assert hashlib.sha256(raw).hexdigest() == expected, f"Unsupported PC routine/data at {address:x}"
            return raw

        yield read, checked, api, regs


def test_actual_pc_difficulty_getter_all_238_values_and_legend_parity(fl26, native):
    read, checked, api, r = fl26
    entry, table = 0xa603c0, 0x2645a40
    checked(entry, 257, "49156c6b10b1dad7cf6b61b16389df722b90f6897c32954b4c6648044a3d04f9")
    pc_rows = checked(table, 1088, "3965224711e59696bd21ca79e230d1eab667e8b25f40158377e12566bf1fc05c")
    uc = api.Uc(api.UC_ARCH_X86, api.UC_MODE_64)
    # Getter, compiled table and its two interpolation constants, all read from PE.
    for page in (entry & ~4095, table & ~4095, 0x253e000, 0x256a000):
        uc.mem_map(page, 4096)
        uc.mem_write(page, read(page, 4096))
    obj, stack, stop = 0x10000000, 0x20000000, 0x30000000
    for page in (obj, stack, stop):
        uc.mem_map(page, 4096)
    mobile_read, machine, _, arm = native
    mobile_rows = mobile_read(0x81ce400, 1088)
    assert hashlib.sha256(mobile_rows).hexdigest() == "5b830e3440d7816e6c875476e727db9bf94503bfb19b49a579939f4d7ab13ba4"
    mobile, mapping = machine(((0x68213f0, 244, 0x769d9162),))
    mapping(0x81ce400, 1088)
    mobile.mem_write(0x81ce400, mobile_rows)
    changed, checked_count = set(), 0
    for row in range(34):
        assert pc_rows[row*32:row*32+4] == mobile_rows[row*32:row*32+4]
        for level in range(7):
            _word(uc, obj, level * 100)
            uc.mem_write(stack + 0x800, struct.pack("<Q", stop))
            uc.reg_write(r.UC_X86_REG_RCX, obj)
            uc.reg_write(r.UC_X86_REG_EDX, row)
            uc.reg_write(r.UC_X86_REG_RSP, stack + 0x800)
            uc.emu_start(entry, stop, count=1000)
            assert uc.reg_read(r.UC_X86_REG_RIP) == stop
            actual = struct.unpack("<f", struct.pack("<I", uc.reg_read(r.UC_X86_REG_XMM0) & 0xffffffff))[0]
            assert actual == struct.unpack_from("<f", pc_rows, row*32+4+4*level)[0]
            _word(mobile, 0x1001000, level * 100)
            _run(mobile, arm, 0x68213f0, 0x1001000, row)
            other = struct.unpack("<f", struct.pack("<I", mobile.reg_read(arm.UC_ARM64_REG_S0)))[0]
            assert other == struct.unpack_from("<f", mobile_rows, row*32+4+4*level)[0]
            if actual != other:
                changed.add((row, level))
            if level == 6:
                assert actual == other, f"Legend differs at row {row}"
            checked_count += 1
    assert checked_count == 238 and len(changed) == 12
    assert {row for row, _ in changed} == {0, 2, 11, 12, 13, 19}


@pytest.mark.parametrize("targets,active,old_actions,selected,requests", [
    ({1: 3, 6: 3}, {1, 6}, {}, 12, [(1, 58)]),
    ({1: 3, 6: 3}, {6}, {}, 17, [(6, 58)]),
    ({1: 4, 6: 3}, {1, 6}, {}, 17, [(6, 58)]),
    ({}, set(range(11)), {1: 58, 6: 58}, 255, [(1, 0), (6, 0)]),
])
def test_actual_pc_default_selector_uses_first_active_marker(fl26, targets, active, old_actions, selected, requests):
    """Execute the ordinary branch; caller gates and Analyze generation are excluded.

    No PlayerMove/geometry memory is mapped. Only native setter/clear boundaries
    are stubbed; their action requests and the selected native player are observed.
    """
    _, checked, api, r = fl26
    code = checked(0x536210, 1141, "518c20cd74b52d12c54d7b6ae76355fddb71b4de3c68b41f1386d85ca499a24f")
    uc = api.Uc(api.UC_ARCH_X86, api.UC_MODE_64)
    uc.mem_map(0x536000, 4096)
    uc.mem_write(0x536210, code)
    setter, clear = 0xa42940, 0xa40820
    for address in (setter, clear):
        uc.mem_map(address & ~4095, 4096)
        uc.mem_write(address, b"\xc3")  # Test-owned return stub, not game code.
    team, inp, match, stack = 0x10000000, 0x10020000, 0x10030000, 0x20000000
    uc.mem_map(team, 0x40000)
    uc.mem_map(stack, 0x10000)
    for reg, value in ((r.UC_X86_REG_RBX, 0), (r.UC_X86_REG_RBP, team),
        (r.UC_X86_REG_R15, inp), (r.UC_X86_REG_R13, 3),
        (r.UC_X86_REG_RDI, match), (r.UC_X86_REG_RSP, stack + 0x8000)):
        uc.reg_write(reg, value)
    _word(uc, inp + 0x10, 1)
    _word(uc, team + 0x7c, 255)
    for order in range(11):
        _word(uc, team + 0x558 + 4*order, targets.get(order, 255))
        _word(uc, team + 0xa2a0 + 4*order, old_actions.get(order, 51))
        uc.mem_write(match + 0x1748 + 11 + order, bytes([order in active]))
    observed = []

    def boundary(mu, address, size, unused):
        if address in (setter, clear):
            assert mu.reg_read(r.UC_X86_REG_RCX) == team
            order = mu.reg_read(r.UC_X86_REG_EDX)
            action = mu.reg_read(r.UC_X86_REG_R8D) if address == setter else 0
            assert 0 <= order < 11
            _word(mu, team + 0xa2a0 + 4*order, action)
            observed.append((order, action))

    def bounded_read(mu, access, address, size, value, unused):
        assert any(start <= address and address + size <= end for start, end in (
            (team + 0x558, team + 0x558 + 44), (team + 0xa2a0, team + 0xa2a0 + 44),
            (inp + 0x10, inp + 0x14), (match + 0x1748, match + 0x1748 + 22),
            (stack, stack + 0x10000)))

    uc.hook_add(api.UC_HOOK_CODE, boundary)
    uc.hook_add(api.UC_HOOK_MEM_READ, bounded_read)
    uc.emu_start(0x5365d6, 0x536653, count=2000)
    assert uc.reg_read(r.UC_X86_REG_RIP) == 0x536653
    assert struct.unpack("<I", uc.mem_read(team + 0x7c, 4))[0] == selected
    assert observed == requests
