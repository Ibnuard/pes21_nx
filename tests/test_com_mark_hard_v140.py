"""Owned PC/Mobile MARK_HARD consumer and approach-cap comparisons.

Complete native GetMarkPosition bodies execute, including the PC merge and
concept helpers. World observations, cover-rate production and concept values
are bounded doubles. The approach probe executes two native windows and the
complete real difficulty getter, not the whole approach calculation. No game
bytes are stored here; these tests establish native behavior, not match balance.
"""
import math
import struct

import pytest

from test_com_defence_v130 import native, _ptr, _run, _word
from test_fl26_defence_v138 import fl26


INPUT, TEAM, MOVE, TARGET, REGISTRY, ANALYZE, GLOBAL, GLOBAL_REF, OUTPUT, STACK, STOP = (
    0x10000000 + i * 0x100000 for i in range(11))

MOBILE_FUNCTIONS = (
    (0x6419e6c, 1432, 0x8e0fb08c),  # Complete GetMarkPosition, HFA3 return.
    (0x638aca8, 3888, 0x6eae7aab),  # CalcApproachRate; two windows exercised.
    (0x68213f0, 244, 0x769d9162),   # Complete ComLevel::GetDataValue.
)
PC_FUNCTIONS = (
    (0x62bf40, 240, "e10f379274a90ff8b9ff23e24b9d2113a54748e4ad918aefb2617dc474db9e41"),
    (0x62b6c0, 951, "81c1e4640ab3150b7de744addd95b18597fef25f692f78109a65b6c20b784375"),
    (0x62b4c0, 501, "ed350fbc233f7bfce81a7a43aef130a109b830d0b198c428cb52bde9a0cc1d52"),
    (0x6216a0, 3553, "5c7e7e4c31a5c430f303393353fc74dd0f9a7a1b98f43ce72c1f203257bbf9e2"),
    (0xa603c0, 257, "49156c6b10b1dad7cf6b61b16389df722b90f6897c32954b4c6648044a3d04f9"),
)
MOBILE_BOUNDARIES = {
    0x39268d0: "team", 0x38d9b50: "level", 0x3918770: "cpu",
    0x38df3f0: "rate", 0x3821820: "concept", 0x3855570: "move",
    0x38f71e0: "instruction",
}
PC_BOUNDARIES = {
    0xa48a30: "team", 0xa40bd0: "level", 0xa60340: "cpu",
    0x62be30: "rate", 0xa62180: "concept", 0xa48a10: "move",
    0xa63950: "instruction", 0x15a1780: "sqrt",
}


def _bits(value):
    return struct.unpack("<I", struct.pack("<f", value))[0]


def _float(uc, register):
    return struct.unpack("<f", struct.pack("<I", uc.reg_read(register) & 0xffffffff))[0]


def _put_float(uc, address, value):
    uc.mem_write(address, struct.pack("<f", value))


def _put_point(uc, address, value):
    uc.mem_write(address, struct.pack("<3f", *value))


class MarkWorld:
    def __init__(self, fixture, mobile):
        self.mobile = mobile
        self.read, factory, self.api, self.r = fixture
        self.hard, self.level, self.side = False, 600, 1
        self.actor, self.target, self.queries = 12, 3, []
        if mobile:
            self.uc, self.mapping = factory(MOBILE_FUNCTIONS)
        else:
            self.uc = self.api.Uc(self.api.UC_ARCH_X86, self.api.UC_MODE_64)
            mapped_pages = set()

            def mapping(address, length):
                for page in range(address & ~4095, (address + length + 4095) & ~4095, 4096):
                    if page not in mapped_pages:
                        self.uc.mem_map(page, 4096)
                        mapped_pages.add(page)

            self.mapping = mapping
            for address, length, digest in PC_FUNCTIONS:
                self.mapping(address, length)
                self.uc.mem_write(address, factory(address, length, digest))
        for address in (INPUT, TEAM, MOVE, TARGET, REGISTRY, ANALYZE,
                        GLOBAL, GLOBAL_REF, OUTPUT, STACK, STOP):
            self.mapping(address, 0x40000 if address in (TEAM, ANALYZE, STACK) else 0x3000)
        self.boundaries = MOBILE_BOUNDARIES if mobile else PC_BOUNDARIES
        for address in self.boundaries:
            self.mapping(address, 4)
            self.uc.mem_write(address, b"\xc0\x03\x5f\xd6" if mobile else b"\xc3")
        # Read-only constants remain in the owned input. No arbitrary unmapped
        # access is repaired, so an unexpected dependency fails the probe.
        pages = ((0x7e27000, 0x7e71000, 0x81ce000) if mobile else
                 (0x253e000, 0x256a000, 0x2588000, 0x2592000,
                  0x259b000, 0x259d000, 0x2645000))
        for page in pages:
            self.mapping(page, 4096)
            self.uc.mem_write(page, self.read(page, 4096))
        global_address = 0x95c2b68 if mobile else 0x36f3dc8
        self.mapping(global_address, 8)
        _ptr(self.uc, global_address, GLOBAL_REF if mobile else GLOBAL)
        _ptr(self.uc, GLOBAL_REF, GLOBAL)
        if mobile:
            # Test-owned PLT branch into the complete checked difficulty getter.
            self.mapping(0x37fb7d0, 4)
            displacement = (0x68213f0 - 0x37fb7d0) // 4
            _word(self.uc, 0x37fb7d0, 0x14000000 | (displacement & 0x3ffffff))
        _ptr(self.uc, INPUT + 0x38, REGISTRY)
        _ptr(self.uc, REGISTRY + (0x40 if mobile else 0x18), ANALYZE)
        _word(self.uc, TEAM + 0x278 + 0x40, 50)
        self.uc.hook_add(self.api.UC_HOOK_CODE, self.boundary)

    def reg(self, name):
        return getattr(self.r, ("UC_ARM64_REG_" if self.mobile else "UC_X86_REG_") + name)

    def boundary(self, uc, address, size, unused):
        name = self.boundaries.get(address)
        if not name:
            return
        registers = ("X0", "X1", "X2", "X3") if self.mobile else ("RCX", "RDX", "R8", "R9")
        args = [uc.reg_read(self.reg(register)) for register in registers]
        result = self.reg("X0" if self.mobile else "RAX")
        if name == "team":
            uc.reg_write(result, TEAM)
        elif name == "move":
            assert args[1] in (self.actor, self.target)
            uc.reg_write(result, MOVE if args[1] == self.actor else TARGET)
        elif name == "level":
            if self.mobile:
                uc.reg_write(result, self.level)
            else:
                _word(uc, args[1], self.level)
                uc.reg_write(result, args[1])
        elif name == "cpu":
            uc.reg_write(result, 6)
        elif name == "rate":
            _put_float(uc, args[2], .75)
            _put_float(uc, args[3], .5)
        elif name == "concept":
            uc.reg_write(result, 0)
        elif name == "sqrt":
            register = self.reg("XMM0")
            uc.reg_write(register, _bits(math.sqrt(_float(uc, register))))
        elif name == "instruction":
            if self.mobile:
                caller = uc.reg_read(self.reg("X30"))
            else:
                caller = struct.unpack("<Q", uc.mem_read(uc.reg_read(self.reg("RSP")), 8))[0]
            self.queries.append((caller, tuple(args)))
            if args[2] == 14:
                assert args == [REGISTRY, self.side, 14, self.target]
            uc.reg_write(result, int(self.hard and args[2] == 14))

    def point(self, hard, direction, gap, close_flag, side):
        self.hard, self.side, self.queries = hard, side, []
        self.level = 600
        self.actor, self.target = (1, 14) if side == 0 else (12, 3)
        uc = self.uc
        _word(uc, INPUT + 4, self.actor)
        _word(uc, TEAM + 0x558 + 4, self.target)
        uc.mem_write(TEAM + 0x254, bytes([direction & 255]))
        uc.mem_write(TEAM + 0xb8c5, bytes([close_flag]))
        _put_point(uc, MOVE + 0x55c, (0, 0, 0))
        _put_point(uc, TARGET + 0x55c, (gap * direction, 0, 0))
        _put_point(uc, TEAM + 0x26c + 0x40, (10 * direction, 2, 3))
        _put_point(uc, TEAM + 0x27c + 0x40, (20 * direction, 0, 9))
        if self.mobile:
            uc.reg_write(self.reg("X0"), INPUT)
            uc.reg_write(self.reg("SP"), STACK + 0x30000)
            uc.reg_write(self.reg("X30"), STOP)
            uc.emu_start(0x6419e6c, STOP, count=2000)
            assert uc.reg_read(self.reg("PC")) == STOP
            return tuple(_float(uc, self.reg(f"S{i}")) for i in range(3))
        uc.reg_write(self.reg("RCX"), OUTPUT)
        uc.reg_write(self.reg("RDX"), INPUT)
        _ptr(uc, STACK + 0x30008, STOP)
        uc.reg_write(self.reg("RSP"), STACK + 0x30008)
        uc.emu_start(0x62bf40, STOP, count=2000)
        assert uc.reg_read(self.reg("RIP")) == STOP
        return struct.unpack("<3f", uc.mem_read(OUTPUT, 12))

    def approach_windows(self, hard, initial, level):
        self.hard, self.level, self.queries = hard, level, []
        uc = self.uc
        if self.mobile:
            stack, match = STACK + 0x20000, GLOBAL + 0x500
            _ptr(uc, stack + 0x10, match)
            _word(uc, match + 0x116c, 1)
            _ptr(uc, INPUT, REGISTRY)
            _word(uc, INPUT + 0x10, self.side)
            _word(uc, OUTPUT + 0x100, self.target)
            values = (("X20", INPUT), ("X22", OUTPUT + 0x100), ("W23", 11),
                      ("W0", 11), ("SP", stack), ("S9", _bits(initial)),
                      ("S11", _bits(100)))
            for name, value in values:
                uc.reg_write(self.reg(name), value)
            # Includes the actual target load and exact call site.
            uc.emu_start(0x638b6d4, 0x638b72c, count=100)
            assert uc.reg_read(self.reg("PC")) == 0x638b72c
            raised = _float(uc, self.reg("S0"))
            assert self.queries == [(0x638b714, (REGISTRY, self.side, 14, self.target))]
            for name, value in (("X29", GLOBAL_REF), ("W28", self.side),
                                ("X27", 0x7e27000), ("S9", _bits(raised))):
                uc.reg_write(self.reg(name), value)
            uc.emu_start(0x638bb70, 0x638bba8, count=300)
            assert uc.reg_read(self.reg("PC")) == 0x638bba8
            return raised, _float(uc, self.reg("S0"))
        for name, value in (("RCX", REGISTRY), ("RDX", self.side), ("R8", 14),
                            ("R9", self.target), ("RSP", STACK + 0x20008),
                            ("XMM6", _bits(initial)), ("XMM13", _bits(100))):
            uc.reg_write(self.reg(name), value)
        uc.emu_start(0x62211d, 0x622130, count=100)
        assert uc.reg_read(self.reg("RIP")) == 0x622130
        raised = _float(uc, self.reg("XMM6"))
        assert self.queries == [(0x622122, (REGISTRY, self.side, 14, self.target))]
        uc.reg_write(self.reg("RBP"), STACK + 0x21000)
        uc.reg_write(self.reg("R12"), self.side)
        uc.emu_start(0x6223f8, 0x62243b, count=300)
        assert uc.reg_read(self.reg("RIP")) == 0x62243b
        return raised, _float(uc, self.reg("XMM6"))


@pytest.fixture(scope="module")
def mark_worlds(native, fl26):
    return MarkWorld(native, True), MarkWorld(fl26, False)


@pytest.mark.parametrize("side", [0, 1])
@pytest.mark.parametrize("direction", [-1, 1])
@pytest.mark.parametrize("close_flag", [0, 1])
@pytest.mark.parametrize("gap", [0, 4, 5, 6, 7, 10.5, 15, 18])
def test_actual_mark_consumer_hardmark_and_native_recovery(mark_worlds, side, direction, close_flag, gap):
    results = []
    for hard in (False, True):
        points = [world.point(hard, direction, gap, close_flag, side) for world in mark_worlds]
        assert points[0] == pytest.approx(points[1], abs=1e-5)
        assert points[0][1] == 2  # HFA Y survives the native X/Z blending.
        for world in mark_worlds:
            hard_queries = [(caller, args) for caller, args in world.queries if args[2] == 14]
            assert len(hard_queries) == 1
            caller = 0x641a1b4 if world.mobile else 0x62b7fd
            assert hard_queries[0] == (caller, (REGISTRY, side, 14, world.target))
            other_queries = [(caller, args) for caller, args in world.queries if args[2] != 14]
            caller = 0x641a1cc if world.mobile else 0x62b815
            assert other_queries == ([] if hard else [(caller, (REGISTRY, side, 13, 255))])
        results.append(points[0])
    ordinary, hard = results
    recovery = max(0, min(1, (gap - 6) / 9))
    assert hard == pytest.approx(((10 + 10 * recovery) * direction, 2, 3 + 6 * recovery), abs=1e-5)
    close_scale = max(0, min(1, (gap - 5) / 5)) if close_flag else 1
    x_weight, z_weight = (.5 * close_scale, .75 * close_scale)
    x_weight += (1 - x_weight) * recovery
    z_weight += (1 - z_weight) * recovery
    assert ordinary == pytest.approx(((10 + 10 * x_weight) * direction, 2, 3 + 6 * z_weight), abs=1e-5)
    if gap < 15 and not close_flag:
        assert ordinary != pytest.approx(hard, abs=1e-5)
    if gap >= 15:
        assert ordinary == hard == (20 * direction, 2, 9)


@pytest.mark.parametrize("level,mobile_cap,pc_cap", [
    (0, 30, 30), (100, 50, 50), (200, 75, 85), (300, 85, 90),
    (400, 95, 95), (500, 100, 100), (600, 100, 100),
])
@pytest.mark.parametrize("initial", [0, 20, 50, 100, 120])
@pytest.mark.parametrize("hard", [False, True])
def test_native_mark_hard_approach_branch_keeps_real_difficulty_cap(
        mark_worlds, level, mobile_cap, pc_cap, initial, hard):
    expected_raised = max(initial, 100) if hard else initial
    for world, cap in zip(mark_worlds, (mobile_cap, pc_cap)):
        raised, capped = world.approach_windows(hard, initial, level)
        assert raised == expected_raised
        assert capped == min(expected_raised, cap, 100)


def test_native_instruction_label_is_mark_hard(native):
    read, machine, _, registers = native
    uc, mapping = machine(((0x66b0db0, 16, 0x87393b97),))
    mapping(0x93a8770, 17 * 8)
    uc.mem_write(0x93a8770, read(0x93a8770, 17 * 8))
    _run(uc, registers, 0x66b0db0, 14)
    address = uc.reg_read(registers.UC_ARM64_REG_X0)
    assert read(address, 10) == b"MARK_HARD\0"


@pytest.mark.parametrize("side", [0, 1])
@pytest.mark.parametrize("slot", range(4))
def test_native_instruction_query_matches_exact_target_in_each_slot(native, side, slot):
    _, machine, _, registers = native
    uc, mapping = machine(((0x6837770, 388, 0x1d5b63ec),))
    registry, analyze = 0x2000000, 0x2100000
    mapping(registry, 0x1000)
    mapping(analyze, 0x30000)
    _ptr(uc, registry + 0x40, analyze)
    offset = side * 16 + slot * 4
    target = 14 if side == 0 else 3
    _word(uc, analyze + 0x25cf8 + offset, 14)
    _word(uc, analyze + 0x25d38 + offset, target)
    for query_side, query_target, expected in (
            (side, target, 1), (side, target + 1, 0),
            (side, 255, 0), (1 - side, target, 0)):
        _run(uc, registers, 0x6837770, registry, query_side, 14, query_target)
        assert uc.reg_read(registers.UC_ARM64_REG_W0) == expected
