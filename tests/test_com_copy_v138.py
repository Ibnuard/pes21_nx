"""Bounded native registry-copy and CPU matchup/display contract checks.

The optional legally supplied ELF is read locally by the existing fixture.
Tests execute fingerprinted native bodies; no game bytes are embedded here.
World queries and memcpy are test doubles, so these are not match simulations.
"""
import struct

import pytest

from test_com_defence_v130 import native, _ptr, _run, _word


def _jump(uc, mapping, address, target):
    mapping(address, 4)
    instruction = 0x14000000 | (((target - address) // 4) & 0x3ffffff)
    uc.mem_write(address, struct.pack("<I", instruction))


def _uint(uc, address):
    return struct.unpack("<I", uc.mem_read(address, 4))[0]


def _pointer(uc, address):
    return struct.unpack("<Q", uc.mem_read(address, 8))[0]


def test_native_team_registry_copy_has_distinct_buffers_and_commits_to_read(native):
    read, machine, api, r = native
    uc, mapping = machine((
        (0x7ae8158, 32, 0xde8f26e1),       # Manager::ReadLock
        (0x7ae817c, 60, 0x3d07053e),       # Manager::WriteLock
        (0x7ae81bc, 44, 0xb934f47f),       # CommitAndWriteUnlock
        (0x61eb044, 16, 0xff8b6bf7),       # TeamAI Copy::ObjCopy
        (0x61eb054, 1352, 0xfccd1547),     # TeamAI assignment
        (0x6808ea8, 136, 0x550683b4),      # MemberChangeReserveList assignment
        (0x61eb59c, 752, 0xe73af4fd),      # TeamParameter assignment
        (0x67e2a8c, 4776, 0xc9da05a4),     # GlobalRegistry::OpenRead
    ))
    _jump(uc, mapping, 0x38a28b0, 0x61eb054)
    _jump(uc, mapping, 0x3908fb0, 0x6808ea8)
    _jump(uc, mapping, 0x37f9780, 0x61eb59c)
    _jump(uc, mapping, 0x3805310, 0x7ae8158)
    mapping(0x387b1b0, 4)
    uc.mem_write(0x387b1b0, struct.pack("<I", 0xd65f03c0))
    mapping(0x81aa000, 4096)
    uc.mem_write(0x81aa000, read(0x81aa000, 4096))
    registry, base, block, output = 0x2000000, 0x2010000, 0x2020000, 0x2030000
    read_payload, write_payload = 0x2040000, 0x2050000
    for address in (registry, base, block, output, read_payload, write_payload):
        mapping(address, 0x10000)
    _ptr(uc, base + 0x20, block)
    _word(uc, block, 1)
    _ptr(uc, block + 8, read_payload)
    _ptr(uc, block + 0x18, write_payload)
    _ptr(uc, block + 0x38, 0x61eb044)

    def memcpy(uc, address, size, unused):
        if address != 0x387b1b0:
            return
        dest = uc.reg_read(r.UC_ARM64_REG_X0)
        source = uc.reg_read(r.UC_ARM64_REG_X1)
        length = uc.reg_read(r.UC_ARM64_REG_X2)
        assert length <= 0xc144
        uc.mem_write(dest, bytes(uc.mem_read(source, length)))
    uc.hook_add(api.UC_HOOK_CODE, memcpy)

    def lock(entry, obj=base):
        _ptr(uc, output, 0xffffffffffffffff)
        _run(uc, r, entry, obj, output)
        return _pointer(uc, output)

    assert lock(0x7ae8158) == read_payload
    assert lock(0x7ae817c) == write_payload
    assert read_payload != write_payload
    assert uc.mem_read(block + 0x28, 1) == b"\1"
    # Actual AI values used by the adapter, including independent read roles
    # and write-side action/difficulty state, must survive native assignment.
    fields = {0x78: 255, 0x7c: 17, 0x254: 1, 0x4c18: 1,
              0x570: 4, 0xa2b8: 58, 0xa294: 600}
    for offset, value in fields.items():
        _word(uc, write_payload + offset, value)
    before = bytes(uc.mem_read(write_payload, 0xc144))
    assert _uint(uc, read_payload + 0xa294) == 0
    _run(uc, r, 0x7ae81bc, base)
    assert bytes(uc.mem_read(write_payload, 0xc144)) == before
    for offset, value in fields.items():
        assert _uint(uc, read_payload + offset) == value
    assert lock(0x7ae8158) == read_payload
    assert lock(0x7ae817c) == write_payload

    # Execute the real OpenRead call windows for HOME and AWAY. The complete
    # containing function is fingerprinted; unrelated registry registration is
    # outside this bounded execution. Both sides cache the read payload.
    for side, entry, stop in ((0, 0x67e3984, 0x67e39ac),
                              (1, 0x67e3a84, 0x67e3aac)):
        block_side = block + side * 0x100
        read_side = read_payload + side * 0x20000
        write_side = write_payload + side * 0x20000
        _word(uc, block_side, 1)
        _ptr(uc, block_side + 8, read_side)
        _ptr(uc, block_side + 0x18, write_side)
        _ptr(uc, registry + 0x2a70 + side * 0x50, block_side)
        uc.reg_write(r.UC_ARM64_REG_X19, registry)
        uc.reg_write(r.UC_ARM64_REG_X23, output)
        _run(uc, r, entry, stop=stop)
        assert _pointer(uc, registry + 0x2a80 + side * 0x50) == read_side
        assert read_side != write_side

    _word(uc, block, 0)
    assert lock(0x7ae817c) == read_payload
    assert lock(0x7ae8158, 0) == 0
    assert lock(0x7ae817c, 0) == 0
    _ptr(uc, base + 0x20, 0)
    assert lock(0x7ae8158) == 0
    assert lock(0x7ae817c) == 0


def _selection_world(native, entry, length, fingerprint):
    read, machine, api, r = native
    capstone = pytest.importorskip("capstone")
    uc, mapping = machine(((entry, length, fingerprint),
                           (0x6801924, 8, 0x967c341a)))
    calls = set()
    for instruction in capstone.Cs(capstone.CS_ARCH_ARM64,
                                  capstone.CS_MODE_ARM).disasm(read(entry, length), entry):
        if instruction.mnemonic not in ("bl", "b") or not instruction.op_str.startswith("#"):
            continue
        target = int(instruction.op_str[1:], 0)
        if not entry <= target < entry + length:
            calls.add(target)
    for address in calls:
        mapping(address, 4)
        uc.mem_write(address, struct.pack("<I", 0xd65f03c0))
    if 0x3902a10 in calls:
        _jump(uc, mapping, 0x3902a10, 0x6801924)
    global_registry, registry, match, ball, record, away, home, anime, analyze, inp, screen, order = (
        range(0x2000000, 0x20c0000, 0x10000))
    for address in (global_registry, registry, match, ball, record, away, home, anime, inp, screen, order):
        mapping(address, 0x10000)
    mapping(analyze, 0x30000)
    mapping(0x95c2b68, 8)
    _ptr(uc, 0x95c2b68, 0x1000f00)
    _ptr(uc, 0x1000f00, global_registry)
    _ptr(uc, global_registry + 0x90, ball)
    _ptr(uc, global_registry + 0x4f0, match)
    _ptr(uc, registry + 0x40, analyze)
    _ptr(uc, registry + 0x1d0, record)
    _ptr(uc, inp, registry)
    _word(uc, inp + 0x10, 1)
    _word(uc, match + 0x116c, 1)
    _word(uc, away + 0x78, 255)
    _word(uc, home + 0x78, 255)
    for player in range(22):
        uc.mem_write(match + 0x1708 + player, b"\1")
    for slot in range(11):
        _word(uc, away + 0x558 + 4 * slot, 255)
    visited = set()

    def query(uc, address, size, unused):
        if address not in calls:
            return
        visited.add(address)
        result = 0
        if address == 0x39268d0:
            result = away if uc.reg_read(r.UC_ARM64_REG_W1) == 1 else home
        elif address == 0x38d3ac0:
            result = 4
        elif address == 0x3822b50:
            result = record
        elif address == 0x391fde0:
            result = 4
        elif address == 0x3902a10:
            return  # Real constant-true IsProgram body, through a native jump.
        elif address == 0x380ef50:
            result = anime
        elif address == 0x3901430:
            slot = uc.reg_read(r.UC_ARM64_REG_W1)
            _word(uc, away + 0xa2a0 + 4 * slot, uc.reg_read(r.UC_ARM64_REG_W2))
        elif address == 0x389aac0:
            _word(uc, away + 0xa2a0 + 4 * uc.reg_read(r.UC_ARM64_REG_W1), 0)
        elif address == 0x38fc600:
            result = order
        elif address == 0x3923e00:
            result = uc.reg_read(r.UC_ARM64_REG_W1)
        elif address == 0x3911430:
            result = 11 + uc.reg_read(r.UC_ARM64_REG_W1)
        elif address == 0x38d18e0:
            result = anime
        elif address == 0x389ad80:
            result = 1
        uc.reg_write(r.UC_ARM64_REG_X0, result)
    uc.hook_add(api.UC_HOOK_CODE, query)
    return uc, r, dict(away=away, inp=inp, screen=screen, record=record,
                       analyze=analyze), visited


@pytest.mark.parametrize("targets,expected", [([(0, 4), (8, 4)], 11),
                                              ([(0, 4), (8, 2)], 11),
                                              ([(0, 2), (8, 4)], 19)])
def test_native_carrier_matchup_uses_first_assigned_marker(native, targets, expected):
    uc, r, world, visited = _selection_world(native, 0x63705c4, 1484, 0xab3b815d)
    for slot, target in targets:
        _word(uc, world["away"] + 0x558 + 4 * slot, target)
    _word(uc, world["away"] + 0x7c, 255)
    _run(uc, r, 0x63705c4, 0x1001000, world["inp"], world["away"])
    assert _uint(uc, world["away"] + 0x7c) == expected
    assert _uint(uc, world["away"] + 0xa2a0 + 4 * (expected - 11)) == 58
    assert 0x3855570 not in visited  # This ordinary branch never queries geometry.


@pytest.mark.parametrize("follow,actions,expected", [
    (255, [(0, 58), (8, 52)], 11),
    (255, [(8, 58)], 19),
    (16, [(8, 58)], 16),
])
def test_native_cpu_display_prefers_follow_then_matchup_not_press(native, follow, actions, expected):
    uc, r, world, _ = _selection_world(native, 0x7ca8cc0, 872, 0x8f7b9e54)
    _word(uc, world["away"] + 0x78, follow)
    for slot, action in actions:
        _word(uc, world["away"] + 0xa2a0 + 4 * slot, action)
    _run(uc, r, 0x7ca8cc0, world["screen"], world["record"], world["analyze"], 1, 1)
    assert _uint(uc, world["screen"] + 0x22e8 + 32) == expected
