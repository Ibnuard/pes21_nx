"""Bounded native primary nomination tests; optional owned compatible ELF.

Execute the full native matchup selector and actual pure animation predicates.
The test double supplies world observations and native action-record writes.
This checks selector admission, not a played match or final movement quality.
"""
import struct

import pytest

from test_com_defence_v130 import native, _ptr, _run, _word
from test_com_copy_v138 import _jump, _uint


def _world(native, *, carrier=4, situation=1, animation=0, elapsed=5,
           duration=10, trap_ready=False, kick_released=False,
           program=True, ball_transition=False, keeper_near=False):
    read, machine, api, r = native
    uc, mapping = machine((
        (0x63705c4, 1484, 0xab3b815d),  # Complete primary selector
        (0x6801924, 8, 0x967c341a),    # IsProgram (constant true in this ELF)
        (0x67f7348, 32, 0xb7ae19c9),   # IsDribbleAnimeKind, kinds4..6
        (0x67f7368, 12, 0x5a3ecc01),   # IsTrapAnimeKind, kind7
        (0x67f74e8, 32, 0xa58627b9),   # IsKickOffence, kinds8..10
        (0x67e58e8, 36, 0xd97382f4),   # Global GetAnimeInfo
        (0x67e58a0, 36, 0x29ba246c),   # Global GetTeamAIInfo
        (0x6837490, 100, 0x97f959a4),  # GetKeepPlayerNo(0): Analyze observation
    ))
    capstone = pytest.importorskip("capstone")
    calls = set()
    for ins in capstone.Cs(capstone.CS_ARCH_ARM64,
                           capstone.CS_MODE_ARM).disasm(read(0x63705c4, 1484), 0x63705c4):
        if ins.mnemonic not in ("bl", "b") or not ins.op_str.startswith("#"):
            continue
        address = int(ins.op_str[1:], 0)
        if not 0x63705c4 <= address < 0x63705c4 + 1484:
            calls.add(address)
    for address in calls:
        mapping(address, 4)
        uc.mem_write(address, struct.pack("<I", 0xd65f03c0))
    redirects = {0x3902a10: 0x6801924, 0x37febd0: 0x67f7348,
                 0x38cc570: 0x67f7368, 0x3928340: 0x67f74e8,
                 0x380ef50: 0x67e58e8, 0x39268d0: 0x67e58a0,
                 0x38d3ac0: 0x6837490}
    for address, target in redirects.items():
        _jump(uc, mapping, address, target)
    glob, registry, match, ball, record, away, home, animes, analyze, inp, away_read = (
        range(0x2000000, 0x20b0000, 0x10000))
    for address in (glob, registry, match, ball, record, away, home, animes, inp, away_read):
        mapping(address, 0x10000)
    mapping(analyze, 0x30000)
    mapping(0x95c2b68, 8)
    _ptr(uc, 0x95c2b68, 0x1000f00)
    _ptr(uc, 0x1000f00, glob)
    _ptr(uc, glob + 0x4f0, match)
    _ptr(uc, glob + 0x90, ball)
    _ptr(uc, glob + 0x2a80, home)
    _ptr(uc, glob + 0x2ad0, away_read)
    _ptr(uc, registry + 0x40, analyze)
    _ptr(uc, registry + 0x1d0, record)
    _ptr(uc, inp, registry)
    _word(uc, inp + 0x10, 1)
    _word(uc, analyze + 0x2601c, carrier)
    _word(uc, match + 0x116c, situation)
    _word(uc, home + 0x78, 255)
    _word(uc, away + 0x7c, 255)
    for player in range(22):
        _ptr(uc, glob + 0x2bc0 + player * 0x50, animes + player * 0x100)
        uc.mem_write(match + 0x1708 + player, b"\1")
    # One ongoing team actor is enough for the native protection loop.
    animated = animes + 15 * 0x100
    uc.mem_write(animated + 1, bytes([animation]))
    uc.mem_write(animated + 0x1a, struct.pack("<HH", elapsed, duration))
    uc.mem_write(animated + 0xa, bytes([0x40 if trap_ready else 0]))
    uc.mem_write(animated + 9, bytes([2 if kick_released else 0]))
    for order in range(11):
        _word(uc, away + 0x558 + order * 4, 255)
    if ball_transition:
        _word(uc, ball + 0x2920, 4)
        uc.mem_write(analyze + 0x251f8, b"\1")
    if keeper_near:
        uc.mem_write(away + 0x6e7, b"\1")
        # Native sorted ball-distance lookup: GK11, side1, index0, distance5m.
        uc.mem_write(analyze + 0x2470c + 0xb2 + 11, b"\0")
        uc.mem_write(analyze + 0x2470c + 0x58 + 4, struct.pack("<f", 25))
    visited = []

    def world_query(uc, address, size, unused):
        if address == 0x6370990:
            visited.append("ordinary_marker_scan")
        if address == 0x6801928 and not program:
            # This revision's IsProgram is always true. A false result here is
            # an explicit fault-injection check of the caller's existing gate.
            uc.reg_write(r.UC_ARM64_REG_X0, 0)
        if address not in calls or address in redirects:
            return
        result = 0
        if address == 0x3822b50:
            result = record
        elif address == 0x391fde0:
            result = carrier
        elif address == 0x38f5aa0:
            result = record
        elif address == 0x3925c20:
            result = 11
        elif address == 0x3901430:
            order = uc.reg_read(r.UC_ARM64_REG_W1)
            action = uc.reg_read(r.UC_ARM64_REG_W2)
            _word(uc, away + 0xa2a0 + order * 4, action)
        elif address == 0x389aac0:
            _word(uc, away + 0xa2a0 + uc.reg_read(r.UC_ARM64_REG_W1) * 4, 0)
        uc.reg_write(r.UC_ARM64_REG_X0, result)
    uc.hook_add(api.UC_HOOK_CODE, world_query)
    return uc, r, dict(away=away, read=away_read, inp=inp, carrier=carrier), visited


def _select(uc, r, world, nominee=None):
    team, carrier = world["away"], world["carrier"]
    saved = bytes(uc.mem_read(team + 0x558, 44))
    previous_primary = _uint(uc, team + 0x7c)
    published = bytes(uc.mem_read(world["read"], 0xc144))
    if nominee is not None:
        targets = list(struct.unpack("<11I", saved))
        targets = [255 if target == carrier else target for target in targets]
        targets[nominee - 11] = carrier
        uc.mem_write(team + 0x558, struct.pack("<11I", *targets))
        _word(uc, team + 0x7c, 0xffffffff)
    try:
        _run(uc, r, 0x63705c4, 0x1001000, world["inp"], team)
    finally:
        if nominee is not None:
            uc.mem_write(team + 0x558, saved)
    fresh_primary = _uint(uc, team + 0x7c)
    world["admitted"] = nominee is not None and fresh_primary == nominee and (
        _uint(uc, team + 0xa2a0 + (nominee - 11) * 4) == 58)
    if nominee is not None and fresh_primary == 0xffffffff:
        _word(uc, team + 0x7c, previous_primary)
    assert bytes(uc.mem_read(team + 0x558, 44)) == saved
    assert bytes(uc.mem_read(world["read"], 0xc144)) == published
    return _uint(uc, team + 0x7c)


def test_native_no_marker_is_not_an_animation_or_program_exclusion(native):
    uc, r, world, visited = _world(native)
    assert _select(uc, r, world) == 255
    assert "ordinary_marker_scan" in visited
    assert _select(uc, r, world, nominee=19) == 19
    assert _uint(uc, world["away"] + 0xa2a0 + 8 * 4) == 58


def test_native_nomination_supersedes_far_marker_and_restores_assignments(native):
    uc, r, world, _ = _world(native)
    _word(uc, world["away"] + 0x558, 4)
    _word(uc, world["away"] + 0x558 + 8 * 4, 2)
    assert _select(uc, r, world) == 11
    _word(uc, world["away"] + 0x7c, 255)
    assert _select(uc, r, world, nominee=19) == 19
    assert _uint(uc, world["away"] + 0x558) == 4
    assert _uint(uc, world["away"] + 0x558 + 8 * 4) == 2


@pytest.mark.parametrize("previous_primary", [255, 19])
@pytest.mark.parametrize("observation", [
    dict(animation=4), dict(animation=5), dict(animation=6),
    dict(animation=7), dict(animation=8), dict(animation=9), dict(animation=10),
    dict(program=False), dict(carrier=15), dict(situation=2),
    dict(ball_transition=True), dict(keeper_near=True),
])
def test_native_nomination_preserves_original_protection_gates(native, observation, previous_primary):
    uc, r, world, visited = _world(native, **observation)
    _word(uc, world["away"] + 0x7c, previous_primary)
    _word(uc, world["away"] + 0xa2a0 + 8 * 4, 58)
    assert _select(uc, r, world, nominee=19) == previous_primary
    assert not world["admitted"]
    assert "ordinary_marker_scan" not in visited


def test_native_nomination_recognizes_fresh_selection_of_same_actor(native):
    uc, r, world, visited = _world(native)
    _word(uc, world["away"] + 0x7c, 19)
    _word(uc, world["away"] + 0xa2a0 + 8 * 4, 58)
    assert _select(uc, r, world, nominee=19) == 19
    assert world["admitted"] and "ordinary_marker_scan" in visited


@pytest.mark.parametrize("observation", [
    dict(animation=4, duration=0), dict(animation=4, elapsed=11),
    dict(animation=7, trap_ready=True),
    dict(animation=8, kick_released=True),
    dict(animation=9, kick_released=True),
    dict(animation=10, kick_released=True),
])
def test_native_nomination_retains_native_animation_release_rules(native, observation):
    uc, r, world, visited = _world(native, **observation)
    assert _select(uc, r, world, nominee=19) == 19
    assert "ordinary_marker_scan" in visited
