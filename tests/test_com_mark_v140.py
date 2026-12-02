"""Native marking cache, publication, movement-consumer and goal ABI checks.

The optional owned Mobile ELF is read through the existing checked fixture.
Native target/action setters, the complete final mark update, native registry
copy and ActionMark's actual cache consumer execute here. World observations,
GetMarkPosSingle geometry, log/parameter initialization and memcpy are bounded
test doubles; these probes do not simulate movement or establish match balance.
"""
import struct

import pytest

from test_com_defence_v130 import native, _ptr, _run, _word
from test_com_defence_v131 import _direct_calls, _jump, _stubs


TEAM_SIZE = 0xc144
MARK_TARGET = 0x558
MARK_CACHE = 0x584
ACTION_POINT = 0x26c
ACTION_KIND = 0xa2a0


def _uint(uc, address):
    return struct.unpack("<I", uc.mem_read(address, 4))[0]


def _point(uc, address):
    return struct.unpack("<3f", uc.mem_read(address, 12))


def _put_point(uc, address, point):
    uc.mem_write(address, struct.pack("<3f", *point))


def _hfa(uc, r):
    return tuple(struct.unpack("<f", struct.pack("<I", uc.reg_read(
        getattr(r, f"UC_ARM64_REG_S{i}"))))[0] for i in range(3))


def _put_hfa(uc, r, point):
    for i, value in enumerate(point):
        uc.reg_write(getattr(r, f"UC_ARM64_REG_S{i}"),
                     struct.unpack("<I", struct.pack("<f", value))[0])


def _world(native, side):
    read, machine, api, r = native
    functions = (
        (0x638fb50, 1460, 0x985ad4a3),  # DefenceMark::UpdateMarkPos
        (0x6829484, 12, 0xd906dc46),    # TeamAIInfo::SetMarkTarget
        (0x6829224, 84, 0xd4ab6fd9),    # TeamAIInfo::SetPlayerAction
        (0x6829310, 48, 0x8ea78b71),    # TeamAIInfo::SetPlayerActionPoint
        (0x67e58a0, 36, 0x29ba246c),    # GlobalRegistry::GetTeamAIInfo
        (0x674964c, 276, 0xbfd2e212),   # ActionMark::GetMovePoint
        (0x6419e6c, 1432, 0x8e0fb08c),  # GetMarkPosition
        (0x6839b9c, 64, 0x26ac9803),    # GetGoalPos: three-float HFA
        (0x7ae81bc, 44, 0xb934f47f),    # CommitAndWriteUnlock
        (0x61eb044, 16, 0xff8b6bf7),    # TeamAI Copy::ObjCopy
        (0x61eb054, 1352, 0xfccd1547),  # TeamAI assignment
        (0x6808ea8, 136, 0x550683b4),   # MemberChangeReserveList assignment
        (0x61eb59c, 752, 0xe73af4fd),   # TeamParameter assignment
    )
    uc, mapping = machine(functions)
    calls = {0x37ecbf0, 0x38a28b0}  # External tail calls, not BL instructions.
    for address, length, _ in functions:
        calls.update(_direct_calls(read, address, length))
    _stubs(uc, mapping, calls)
    redirects = {
        0x39268d0: 0x67e58a0,
        0x38b77a0: 0x6829310,
        0x386b330: 0x6419e6c,
        0x38a28b0: 0x61eb054,
        0x3908fb0: 0x6808ea8,
        0x37f9780: 0x61eb59c,
    }
    for address, target in redirects.items():
        _jump(uc, address, target)
    # Native assignment's constants remain local and are never embedded.
    mapping(0x81aa000, 4096)
    uc.mem_write(0x81aa000, read(0x81aa000, 4096))

    names = ("glob", "registry", "write", "read", "other", "field",
             "match", "input", "mark", "ability", "player_info", "action",
             "copy", "block", "team_input")
    world = dict(zip(names, range(0x2000000, 0x20f0000, 0x10000)))
    for address in world.values():
        mapping(address, 0x10000)
    mapping(0x95c2b68, 8)
    _ptr(uc, 0x95c2b68, 0x1000f00)
    _ptr(uc, 0x1000f00, world["glob"])
    _ptr(uc, world["glob"] + 0x2a80 + side * 0x50, world["read"])
    _ptr(uc, world["glob"] + 0x2a80 + (1 - side) * 0x50, world["other"])
    _ptr(uc, world["glob"] + 0x4a10, world["field"])
    _ptr(uc, world["glob"] + 0x4f0, world["match"])
    _ptr(uc, world["team_input"], world["registry"])
    _ptr(uc, world["input"] + 0x38, world["registry"])
    _word(uc, world["team_input"] + 0x10, side)
    uc.mem_write(world["ability"] + 0x15, b"\x63")
    _ptr(uc, world["copy"] + 0x20, world["block"])
    _word(uc, world["block"], 1)
    _ptr(uc, world["block"] + 8, world["read"])
    _ptr(uc, world["block"] + 0x18, world["write"])
    _ptr(uc, world["block"] + 0x38, 0x61eb044)
    for order in range(11):
        _word(uc, world["write"] + MARK_TARGET + 4 * order, 255)
        _word(uc, world["read"] + MARK_TARGET + 4 * order, 255)
    world.update(points={}, requests=[], setters=[], targets=[], consumers=[])

    def boundary(mu, address, size, unused):
        if address == 0x6419e6c:
            world["consumers"].append(address)
        if address not in calls or address in redirects:
            return
        result = 0
        if address == 0x38d18e0:
            world["targets"].append(mu.reg_read(r.UC_ARM64_REG_W1))
            result = world["player_info"]
        elif address == 0x37f2610:
            result = world["ability"]
        elif address == 0x38d9b50:
            result = 600
        elif address == 0x3918770:
            result = 6
        elif address == 0x37fb7d0:
            mu.reg_write(r.UC_ARM64_REG_S0, 0)
        elif address == 0x383cde0:
            result = 1  # Target remains in sight in this cache-routing probe.
        elif address == 0x384a540:
            assert mu.reg_read(r.UC_ARM64_REG_X1) == world["team_input"]
            team = mu.reg_read(r.UC_ARM64_REG_X2)
            player = mu.reg_read(r.UC_ARM64_REG_W3)
            target = _uint(mu, team + MARK_TARGET + 4 * (player % 11))
            world["requests"].append((team, player, target))
            _put_hfa(mu, r, world["points"][target])
        elif address == 0x380ef50:
            result = world["player_info"]
        elif address in (0x38ac170, 0x37ecbf0):
            world["setters"].append((address, mu.reg_read(r.UC_ARM64_REG_X0),
                                     mu.reg_read(r.UC_ARM64_REG_W1)))
        elif address == 0x387b1b0:
            dest, source, length = (mu.reg_read(getattr(r, f"UC_ARM64_REG_X{i}"))
                                    for i in range(3))
            assert length <= TEAM_SIZE
            mu.mem_write(dest, bytes(mu.mem_read(source, length)))
            result = dest
        elif address == 0x38df3f0:
            raise AssertionError("Unexpected secondary cover merge in unmerged fixture")
        mu.reg_write(r.UC_ARM64_REG_X0, result)

    uc.hook_add(api.UC_HOOK_CODE, boundary)
    return uc, r, world


def _consume(uc, r, world, player):
    _word(uc, world["input"] + 4, player)
    before = len(world["consumers"])
    _run(uc, r, 0x674964c, world["action"], world["input"], 0)
    # Exercise the ordinary GetMarkPosition branch, not its special-action
    # shortcut. Secondary cover kind is zero, so this contract excludes the
    # native cover blend that can apply when secondary kind is 50.
    assert len(world["consumers"]) == before + 1
    return _hfa(uc, r)


@pytest.mark.parametrize("side", [0, 1])
@pytest.mark.parametrize("order", range(1, 11))
def test_native_mark_refresh_and_publication_reach_actual_move_consumer(native, side, order):
    uc, r, world = _world(native, side)
    write, published = world["write"], world["read"]
    player = side * 11 + order
    opposing_start = (1 - side) * 11
    previous_target = opposing_start + 3
    previous_point = (-70.0 - order, 1.25, 60.0 + order)
    _word(uc, published + MARK_TARGET + 4 * order, previous_target)
    _put_point(uc, published + ACTION_POINT + 64 * order, previous_point)
    _put_point(uc, published + MARK_CACHE + 12 * order, (800.0, 801.0, 802.0))

    for frame, target in enumerate((opposing_start + 4, opposing_start + 9), 1):
        expected = (target * 2.5 + frame, frame * 0.25, -target * 1.5 - frame)
        world["points"][target] = expected
        world["requests"].clear()
        world["setters"].clear()
        before_read = bytes(uc.mem_read(published, TEAM_SIZE))
        old_action_point = _point(uc, write + ACTION_POINT + 64 * order)
        old_mark_cache = _point(uc, write + MARK_CACHE + 12 * order)
        _run(uc, r, 0x6829484, write, order, target)
        _run(uc, r, 0x6829224, write, order, 54)
        assert _uint(uc, write + MARK_TARGET + 4 * order) == target
        assert _uint(uc, write + ACTION_KIND + 4 * order) == 54
        assert world["setters"] == [
            (0x38ac170, write + 0xa2cc + 0x34 * order, 54),
            (0x37ecbf0, write + 0x28c + 64 * order, 54),
        ]
        # Assigning a new mark/action does not itself refresh either waypoint.
        assert _point(uc, write + ACTION_POINT + 64 * order) == old_action_point
        assert _point(uc, write + MARK_CACHE + 12 * order) == old_mark_cache
        _run(uc, r, 0x638fb50, world["mark"], world["team_input"], write, 3, 0)
        assert world["requests"] == [(write, player, target)]
        assert _point(uc, write + MARK_CACHE + 12 * order) == expected
        assert _point(uc, write + ACTION_POINT + 64 * order) == expected
        assert bytes(uc.mem_read(published, TEAM_SIZE)) == before_read

        # Before native commit the consumer still sees the old published
        # target/action point, even when its mark cache deliberately differs.
        assert _consume(uc, r, world, player) == previous_point
        assert world["targets"][-1] == previous_target
        write_before_commit = bytes(uc.mem_read(write, TEAM_SIZE))
        _run(uc, r, 0x7ae81bc, world["copy"])
        assert bytes(uc.mem_read(write, TEAM_SIZE)) == write_before_commit
        assert _uint(uc, published + MARK_TARGET + 4 * order) == target
        assert _uint(uc, published + ACTION_KIND + 4 * order) == 54
        assert _point(uc, published + MARK_CACHE + 12 * order) == expected
        assert _point(uc, published + ACTION_POINT + 64 * order) == expected

        # A later write-buffer change must not leak through the global read
        # accessor. The second iteration also rejects a stale first-frame point.
        _put_point(uc, write + MARK_CACHE + 12 * order, (901.0, 902.0, 903.0))
        _put_point(uc, write + ACTION_POINT + 64 * order, (911.0, 912.0, 913.0))
        assert _consume(uc, r, world, player) == expected
        assert world["targets"][-1] == target
        previous_point, previous_target = expected, target


@pytest.mark.parametrize("kind", [0, 50, 54, 55, 58, 61])
def test_native_final_mark_update_only_refreshes_permitted_action_points(native, kind):
    uc, r, world = _world(native, 1)
    team, order, target = world["write"], 5, 7
    old_point, computed = (99.0, 98.0, 97.0), (21.0, 0.5, -13.0)
    world["points"][target] = computed
    _put_point(uc, team + ACTION_POINT + 64 * order, old_point)
    _run(uc, r, 0x6829484, team, order, target)
    _run(uc, r, 0x6829224, team, order, kind)
    before_read = bytes(uc.mem_read(world["read"], TEAM_SIZE))
    _run(uc, r, 0x638fb50, world["mark"], world["team_input"], team, 3, 0)
    assert world["requests"] == [(team, 16, target)]
    assert _point(uc, team + MARK_CACHE + 12 * order) == computed
    assert _point(uc, team + ACTION_POINT + 64 * order) == (
        computed if kind in (0, 50, 54) else old_point)
    assert _uint(uc, team + ACTION_KIND + 4 * order) == kind
    assert bytes(uc.mem_read(world["read"], TEAM_SIZE)) == before_read


@pytest.mark.parametrize("side", [0, 1])
@pytest.mark.parametrize("direction", [-1, 1])
@pytest.mark.parametrize("half_length", [52.5, 22.0])
def test_native_goal_getter_returns_xyz_hfa_for_side_direction_and_court(native, side, direction, half_length):
    uc, r, world = _world(native, side)
    uc.mem_write(world["read"] + 0x254, bytes([direction & 255]))
    uc.mem_write(world["other"] + 0x254, bytes([-direction & 255]))
    uc.mem_write(world["field"], struct.pack("<f", half_length))
    _put_hfa(uc, r, (101.0, 102.0, 103.0))
    sret = world["action"]
    uc.mem_write(sret, bytes(range(16)))
    uc.reg_write(r.UC_ARM64_REG_X8, sret)
    _run(uc, r, 0x6839b9c, world["registry"], side)
    assert _hfa(uc, r) == (-half_length * direction, 0.0, 0.0)
    assert bytes(uc.mem_read(sret, 16)) == bytes(range(16))
