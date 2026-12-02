"""Mini goal-kick ball placement and formation destinations.

The optional native tests execute bounded ARM64 functions from a legally
supplied library. Motion samples are synthetic: no copyrighted animation
assets are copied, and this is not a hardware visual/animation test.
"""
import ctypes
import math
import struct

import pytest

from test_mini_soccer_setpieces import (
    LENGTH, WIDTH, Vector, adapter, native, snapshot, state, u32,
)


def goal_state(s, side=0, direction=1):
    u32(s["match"], 0x1514, 3)
    u32(s["match"], 0x1518, side)
    u32(s["match"], 0x16fc, side * 11 + 7)
    u32(s["owner"], 0x228, side * 11 + 7)
    s["ai"][side][0x254] = bytes([direction & 255])


DEPTH = 7.25


def goal_ball(adapter, s, ball, kind=3):
    result = Vector()
    adapter.goal_ball(kind, s["field"], ctypes.byref(ball), ctypes.byref(result))
    return result


@pytest.mark.parametrize("direction", [-1, 1])
@pytest.mark.parametrize("z", [-2.6, 2.6])
def test_advance_ball_at_both_goals_without_mutating_field_or_height(adapter, state, direction, z):
    before = bytes(state["field"])
    ball = Vector(direction * (state["field"][4] + .7), .12, z)
    adjusted = goal_ball(adapter, state, ball)
    assert adjusted.x == pytest.approx(direction * (LENGTH - DEPTH))
    assert adjusted.y == ball.y and adjusted.z == ball.z
    assert bytes(state["field"]) == before
    # Repeated helper calls cannot keep moving the destination forwards.
    assert bytes(goal_ball(adapter, state, adjusted)) == bytes(adjusted)
    assert abs(adjusted.x) > state["field"][6] + .25


@pytest.mark.parametrize("status,restart,active", [(1, 3, 1), (3, 4, 1), (3, 5, 1), (2, 3, 0)])
def test_other_restarts_open_play_and_ordinary_modes_preserved(adapter, state, status, restart, active):
    s = state
    goal_state(s)
    u32(s["match"], 0x116c, status)
    u32(s["match"], 0x1514, restart)
    adapter.set_active(active)
    ball = Vector(-25, 0, 2)
    if restart != 3 or not active:
        assert bytes(goal_ball(adapter, s, ball, restart)) == bytes(ball)
    before = bytes(s["positions"])
    assert adapter.mini_setpiece_goalkick_targets(s["match"], s["ai"][0], s["field"],
                                                  0, 7, s["positions"]) == 0
    assert bytes(s["positions"]) == before


def test_ball_rejects_wrong_dimensions_and_nonfinite_input(adapter, state):
    s = state
    ball = Vector(-25, 0, 2)
    field_before = bytes(s["field"])
    for index, value in ((0, 52.56), (0, float("nan")), (0, float("inf")),
                         (1, 34.06), (4, 10.), (6, 25.), (6, 0.)):
        ctypes.memmove(s["field"], field_before, len(field_before))
        s["field"][index] = value
        assert bytes(goal_ball(adapter, s, ball)) == bytes(ball)
    ctypes.memmove(s["field"], field_before, len(field_before))
    for xyz in ((float("nan"), 0, 2), (float("inf"), 0, 2), (0, 0, 2),
                (-25, float("nan"), 2), (-25, 1, 2), (-25, 0, WIDTH + 1)):
        ball = Vector(*xyz)
        assert bytes(goal_ball(adapter, s, ball)) == bytes(ball)
    result = Vector()
    adapter.goal_ball(3, None, ctypes.byref(ball), ctypes.byref(result))
    assert bytes(result) == bytes(ball)


@pytest.mark.parametrize("phase,side", [(0, 0), (1, 0), (2, 1), (3, 1)])
def test_restart_wrappers_keep_native_arguments_and_original_is_called_once(adapter, state, phase, side):
    point, result = Vector(26, .2, -2.6), Vector()
    native_result = Vector.in_dll(adapter, "restart_result")
    native_result.x, native_result.y, native_result.z = point.x, point.y, point.z
    args = (ctypes.c_size_t * 4).in_dll(adapter, "restart_args")
    adapter.restart_test(3, state["field"], ctypes.byref(point), 18, ctypes.byref(result))
    assert list(args) == [3, ctypes.addressof(state["field"]), ctypes.addressof(point), 18]
    assert ctypes.c_uint.in_dll(adapter, "restart_calls").value == 1
    assert result.x == pytest.approx(LENGTH - DEPTH)
    adapter.restart_phase_test(3, state["field"], phase, side, ctypes.byref(result))
    assert list(args) == [3, ctypes.addressof(state["field"]), phase, side]
    assert ctypes.c_uint.in_dll(adapter, "restart_phase_calls").value == 1
    assert result.x == pytest.approx(LENGTH - DEPTH)
    adapter.set_active(0)
    adapter.restart_test(3, state["field"], ctypes.byref(point), 18, ctypes.byref(result))
    assert bytes(result) == bytes(point)


@pytest.mark.parametrize("side", [0, 1])
def test_goal_kick_blocks_keep_real_keeper_and_admission_but_defend_near_midfield(adapter, state, side):
    s = state
    goal_state(s)
    before = snapshot(s["positions"])
    assert adapter.mini_setpiece_goalkick_targets(s["match"], s["ai"][side], s["field"],
                                                  side, 7, s["positions"]) == 1
    after = snapshot(s["positions"])
    for slot in (1, 3, 5, 7, 8, 10):
        assert after[slot] == before[slot]
    outfield = (0, 2, 4, 6, 9)
    if side == 1:
        assert min(after[i][0] for i in outfield) > -LENGTH * .11
        assert max(after[i][0] for i in outfield) < LENGTH * .51
    else:
        assert after[2][0] == pytest.approx(-LENGTH * .4)
        assert after[9][0] == pytest.approx(LENGTH * .48)
    assert min(math.dist(after[a], after[b]) for a in outfield for b in outfield if a < b) > 8
    s["match"][0x1708 + side * 11 + 2] = b"\0"
    s["positions"][2] = Vector(42, 1, -3)
    admission = bytes(s["match"])
    assert adapter.mini_setpiece_goalkick_targets(s["match"], s["ai"][side], s["field"],
                                                  side, 7, s["positions"]) == 1
    assert snapshot(s["positions"])[2] == (42, 1, -3)
    assert bytes(s["match"]) == admission


@pytest.mark.parametrize("side", [0, 1])
def test_seven_player_goal_kick_keeps_six_outfield_targets_spaced(adapter, state, side):
    s = state
    goal_state(s)
    s["match"][0x1708 + side * 11 + 3] = b"\1"
    u32(s["ai"][side], 0x4c00 + 3 * 4, 5)
    before = snapshot(s["positions"])
    admission = bytes(s["match"])
    assert adapter.mini_setpiece_goalkick_targets(s["match"], s["ai"][side], s["field"],
        side, 7, s["positions"]) == 1
    after = snapshot(s["positions"])
    outfield = (0, 2, 3, 4, 6, 9)
    assert all(after[i] != before[i] for i in outfield)
    assert all(after[i] == before[i] for i in (1, 5, 7, 8, 10))
    assert min(math.dist(after[a], after[b]) for a in outfield for b in outfield if a < b) > 8
    assert bytes(s["match"]) == admission


def test_initial_and_running_goal_kick_destinations_match_and_call_original(adapter, state):
    s = state
    goal_state(s)
    u32(s["owner"], 0x228, 0)  # Stale corner taker must not replace current GK7.
    adapter.mini_setpiece_goalkick(s["owner"], s["input"], s["formation"], s["positions"])
    expected = snapshot(s["positions"])
    assert expected[0] != (42, 1, -3)
    assert ctypes.c_uint.in_dll(adapter, "goalkick_calls").value == 1
    for kind in (0, 1):
        adapter.mini_setpiece_adjust(s["owner"], kind, None)
        output = (Vector * 11).from_buffer(s["formation"], 0x3ba4 + kind * 0x84)
        assert snapshot(output) == expected
    adapter.set_active(0)
    adapter.mini_setpiece_goalkick(s["owner"], s["input"], s["formation"], s["positions"])
    assert snapshot(s["positions"]) == [(42, 1, -3)] * 11


def test_native_goal_kick_point_and_contact_contract_fingerprints(native):
    read, _, _ = native
    functions = [(0x63e7440, 732, 0xfcf662f5), (0x388f650, 16, 0xd550ca74),
        (0x657bb1c, 156, 0xe2258e38), (0x645dda8, 72, 0x8eb315ac),
        (0x645eff0, 144, 0x8a61b99d), (0x65cdad0, 256, 0xc0fa5344),
        (0x646cbd4, 12, 0x0a71cbb5), (0x657c048, 2904, 0x46168074),
        (0x645ee2c, 272, 0x388ba741), (0x7b186fc, 588, 0x0516f691),
        (0x7b1903c, 1772, 0x2dd8ea02), (0x63ef058, 16120, 0x8e8d7093),
        (0x628e2bc, 500, 0xd52319e0), (0x628e4b0, 160, 0x6e74a975),
        (0x628e97c, 960, 0xc1fc2417), (0x6807748, 56, 0xa423e2f7),
        (0x384fcc0, 16, 0xef4236f7), (0x3852200, 16, 0x84ca54a5)]
    for address, size, expected in functions:
        digest = 2166136261
        for byte in read(address, size):
            digest = ((digest ^ byte) * 16777619) & 0xffffffff
        assert digest == expected, hex(address)


def _goal_machine(native):
    """Bounded small function pages, synthetic state and contact samples."""
    import unicorn
    read, _, regs = native
    uc = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)
    pages = set()
    def mapping(address, size):
        for page in range(address & ~0xfff, (address + size + 0xfff) & ~0xfff, 0x1000):
            if page not in pages:
                uc.mem_map(page, 0x1000)
                pages.add(page)
    for address, size in ((0x657bb1c, 156), (0x65cdad0, 256), (0x645ee2c, 272),
                          (0x7b186fc, 588), (0x7b1903c, 1772), (0x657c048, 2904),
                          (0x628e2bc, 500), (0x628e4b0, 160), (0x628e97c, 960),
                          (0x6807748, 56), (0x81ab000, 0x1000), (0x7e61000, 0x1000),
                          (0x7e25000, 0x1000), (0x7e2a000, 0x1000), (0x7e53000, 0x1000)):
        mapping(address, size)
        uc.mem_write(address, read(address, size))
    mapping(0x1000000, 0x20000)
    stubs = [0x3868f50, 0x38b4900, 0x380fc20, 0x38e8ec0, 0x387ec00, 0x3889d10,
             0x3909b10, 0x383c750, 0x3889650, 0x391e670, 0x392e0e0, 0x3802ed0,
             0x3884f30, 0x387e070, 0x384fcc0, 0x3852200, 0x38825e0]
    for address in stubs:
        mapping(address, 4)
        uc.mem_write(address, struct.pack("<I", 0xd65f03c0))
    uc.mem_write(0x1000800, struct.pack("<I", 0xd65f03c0))
    uc.reg_write(regs.UC_ARM64_REG_SP, 0x101f000)
    return uc, regs


def _put_float(uc, register, value):
    uc.reg_write(register, struct.unpack("<I", struct.pack("<f", value))[0])


def _get_float(uc, register):
    return struct.unpack("<f", struct.pack("<I", uc.reg_read(register)))[0]


def _run(uc, regs, address, arguments, stop=0x1000800, count=6000):
    for index, value in enumerate(arguments):
        uc.reg_write(getattr(regs, f"UC_ARM64_REG_X{index}"), value)
    uc.reg_write(regs.UC_ARM64_REG_LR, stop)
    uc.emu_start(address, stop, count=count)
    assert uc.reg_read(regs.UC_ARM64_REG_PC) == stop


@pytest.mark.parametrize("direction", [-1, 1])
@pytest.mark.parametrize("active", [0, 1])
def test_native_judge_publishes_forward_ball_as_both_restart_destinations(
        native, adapter, state, direction, active):
    """Execute the real judge's goal-kick block, producer and record writer.

    Only the intercepted native return value passes through the compiled C
    policy. This verifies the HFA return and authoritative write boundaries;
    no live ball transform is injected by the wrapper.
    """
    import unicorn
    uc, r = _goal_machine(native)
    registry, owner, judge, field, match, ball, registry_slot = (
        0x1004000, 0x1002000, 0x1003000, 0x1001000, 0x100a000, 0x1001100, 0x1001200)
    for base, offset, value in ((registry, 0x90, ball), (registry, 0x4f0, match),
                                (owner, 0x3c0, judge), (registry_slot, 0, registry)):
        uc.mem_write(base + offset, struct.pack("<Q", value))
    uc.mem_write(field, bytes(state["field"]))
    uc.mem_write(match + 0x16fc, struct.pack("<I", 18))
    uc.mem_write(ball, struct.pack("<3f", direction * LENGTH, .12, -3.1))
    adapter.set_active(active)
    returned, observed = [], []
    return_site = [0]
    def intercept(machine, address, size, _):
        if address == 0x3889650:
            assert machine.reg_read(r.UC_ARM64_REG_X0) == ball
            machine.reg_write(r.UC_ARM64_REG_X0, ball)
        elif address == 0x384fcc0:
            assert machine.reg_read(r.UC_ARM64_REG_W0) == 3
            assert machine.reg_read(r.UC_ARM64_REG_X1) == field
            assert machine.reg_read(r.UC_ARM64_REG_X2) == ball
            assert machine.reg_read(r.UC_ARM64_REG_W3) == 18
            return_site[0] = machine.reg_read(r.UC_ARM64_REG_LR)
            machine.reg_write(r.UC_ARM64_REG_LR, 0x1000820)
            machine.reg_write(r.UC_ARM64_REG_PC, 0x628e2bc)
        elif address == 0x1000820:
            point = Vector(*(_get_float(machine, reg) for reg in
                             (r.UC_ARM64_REG_S0, r.UC_ARM64_REG_S1, r.UC_ARM64_REG_S2)))
            returned.append((point.x, point.y, point.z))
            adjusted = goal_ball(adapter, state, point)
            for reg, value in zip((r.UC_ARM64_REG_S0, r.UC_ARM64_REG_S1, r.UC_ARM64_REG_S2),
                                   (adjusted.x, adjusted.y, adjusted.z)):
                _put_float(machine, reg, value)
            machine.reg_write(r.UC_ARM64_REG_PC, return_site[0])
        elif address == 0x38825e0:
            assert machine.reg_read(r.UC_ARM64_REG_X0) == judge
            observed.append(struct.unpack("<3f", machine.mem_read(machine.reg_read(r.UC_ARM64_REG_X1), 12)))
            machine.reg_write(r.UC_ARM64_REG_PC, 0x6807748)
    uc.hook_add(unicorn.UC_HOOK_CODE, intercept)
    for register, value in ((r.UC_ARM64_REG_X19, owner), (r.UC_ARM64_REG_X23, 3),
                            (r.UC_ARM64_REG_X27, field), (r.UC_ARM64_REG_X28, registry_slot)):
        uc.reg_write(register, value)
    _run(uc, r, 0x628ebac, [registry], stop=0x628ecc0)
    assert len(returned) == len(observed) == 1
    assert returned[0][0] == pytest.approx(direction * (state["field"][4] + .7))
    expected_x = direction * (LENGTH - DEPTH) if active else returned[0][0]
    expected = (expected_x, *returned[0][1:])
    for offset in (8, 0x14):
        assert struct.unpack("<3f", uc.mem_read(judge + offset, 12)) == pytest.approx(expected, abs=2e-6)
    assert observed[0] == pytest.approx(expected, abs=2e-6)
    assert bytes(uc.mem_read(field, len(bytes(state["field"])))) == bytes(state["field"])
    assert struct.unpack("<3f", uc.mem_read(ball, 12)) == pytest.approx((direction * LENGTH, .12, -3.1))


@pytest.mark.parametrize("phase", [0, 1, 2, 3, 4, 5])
@pytest.mark.parametrize("side", [0, 1])
def test_native_phase_helper_keeps_native_goal_sign_and_lateral_choice(native, adapter, state, phase, side):
    uc, r = _goal_machine(native)
    uc.mem_write(0x1001000, bytes(state["field"]))
    _run(uc, r, 0x628e4b0, [3, 0x1001000, phase, side])
    point = Vector(*(_get_float(uc, reg) for reg in
                     (r.UC_ARM64_REG_S0, r.UC_ARM64_REG_S1, r.UC_ARM64_REG_S2)))
    adjusted = goal_ball(adapter, state, point)
    assert abs(point.x) == pytest.approx(state["field"][4])
    assert adjusted.x == pytest.approx(math.copysign(LENGTH - DEPTH, point.x))
    assert adjusted.y == point.y and adjusted.z == point.z


@pytest.mark.parametrize("angle,foot", [(90., 0), (270., 1), (96., -3), (264., 255)])
def test_native_standby_retains_full_runup_from_advanced_ball(native, adapter, state, angle, foot):
    import unicorn
    uc, r = _goal_machine(native)
    hit = (.3, .1, 6.)
    calls = []
    def intercept(machine, address, size, _):
        if address == 0x3868f50:
            machine.reg_write(r.UC_ARM64_REG_W0, foot & 0xffffffff)
        elif address == 0x38b4900:
            calls.append((machine.reg_read(r.UC_ARM64_REG_W1), machine.reg_read(r.UC_ARM64_REG_W2)))
            for reg, value in zip((r.UC_ARM64_REG_S0, r.UC_ARM64_REG_S1, r.UC_ARM64_REG_S2), hit):
                _put_float(machine, reg, value)
        elif address == 0x380fc20:
            machine.reg_write(r.UC_ARM64_REG_PC, 0x65cdad0)
        elif address == 0x38e8ec0:
            _put_float(machine, r.UC_ARM64_REG_S0,
                math.sin(math.radians(_get_float(machine, r.UC_ARM64_REG_S0))) * _get_float(machine, r.UC_ARM64_REG_S1))
    uc.hook_add(unicorn.UC_HOOK_CODE, intercept)
    direction = 1 if angle < 180 else -1
    ball = Vector(-(state["field"][4] + .7) * direction, .12, 3.1)
    arg = (ctypes.c_float * 4)(ball.x, ball.y, ball.z, angle)
    uc.mem_write(0x1001000, bytes(arg))
    _run(uc, r, 0x657bb1c, [0x1002000, 0x1003000, 0x1001100, 0x1001200, 0x1001000])
    expected = struct.unpack("<3f", uc.mem_read(0x1001100, 12))
    assert calls == [(0x6b1, int(foot != 0))]
    assert expected[0] * direction < -LENGTH
    advanced = goal_ball(adapter, state, ball)
    arg[0] = advanced.x
    uc.mem_write(0x1001000, bytes(arg))
    _run(uc, r, 0x657bb1c, [0x1002000, 0x1003000, 0x1001100, 0x1001200, 0x1001000])
    actual = struct.unpack("<3f", uc.mem_read(0x1001100, 12))
    assert actual == pytest.approx((expected[0] + advanced.x - ball.x,
                                   expected[1], expected[2]), abs=3e-6)
    assert -LENGTH + 1.0 < actual[0] * direction < advanced.x * direction
    assert math.dist(actual, (advanced.x, advanced.y, advanced.z)) == pytest.approx(
        math.dist(expected, (ball.x, ball.y, ball.z)), abs=3e-6)
    assert struct.unpack("<f", uc.mem_read(0x1001200, 4))[0] == angle
    assert calls == [(0x6b1, int(foot != 0))] * 2


@pytest.mark.parametrize("direction", [1, -1])
@pytest.mark.parametrize("frames", [8, 15, 30])
def test_native_contact_interpolator_retains_runup_after_ball_translation(native, direction, frames):
    """Native interpolation with the same full approach translated forward.

    Even durations do not sample the triangular blend's midpoint. Assert the
    integrator's exact discrete residual, shared by the original-start control,
    rather than assuming exact continuous integration or just widening a bound.
    """
    uc, r = _goal_machine(native)
    adjust, vtable, target, current, first, last = [0x1002000 + i * 0x100 for i in range(6)]
    uc.mem_write(adjust, struct.pack("<Q", vtable))
    uc.mem_write(vtable + 0x18, struct.pack("<Q", 0x1000800))
    # The native root-at-hit remains ball minus foot-contact displacement.
    first_velocity = (.12 * direction, 0., -.02)
    last_velocity = (.23 * direction, 0., -.01)
    uc.mem_write(first, struct.pack("<3f", *first_velocity))
    uc.mem_write(last, struct.pack("<3f", *last_velocity))
    # A distinct leaf stub is needed: the function's ordinary return address
    # is also 0x1000800 and must not prematurely stop its virtual Init call.
    uc.mem_write(vtable + 0x18, struct.pack("<Q", 0x1000804))
    uc.mem_write(0x1000804, struct.pack("<I", 0xd65f03c0))
    residuals = []
    for depth in (5.5 * .530330086 - .7, DEPTH):
        end = (-LENGTH + depth - .4) * direction
        start_x = (-LENGTH + depth - 6.) * direction
        uc.mem_write(target, struct.pack("<3f", end, 0, 3.1))
        uc.mem_write(current, struct.pack("<3f", start_x, 0, 3.35))
        _run(uc, r, 0x7b186fc, [adjust, target, current, frames, first, last])
        alpha = struct.unpack("<f", uc.mem_read(adjust + 0x48, 4))[0]
        assert .25 <= alpha <= .75
        path = []
        for _ in range(frames):
            _run(uc, r, 0x7b1903c, [adjust, 0, current, 0x1002900])
            path.append(struct.unpack("<3f", uc.mem_read(current, 12)))
        residual = tuple(-(a - b) * (alpha - .5) / (2 * (frames - 1)) if frames % 2 == 0 else 0.
                         for a, b in zip(first_velocity, last_velocity))
        expected = tuple(value + delta for value, delta in zip((end, 0., 3.1), residual))
        assert path[-1] == pytest.approx(expected, abs=2e-5)
        # At N8 the existing interpolator's maximum residual for these
        # velocities is 1.965mm; neither start introduces a new contact error.
        for actual, wanted, a, b in zip(path[-1], (end, 0., 3.1), first_velocity, last_velocity):
            assert abs(actual - wanted) <= abs(a - b) / (8 * (frames - 1)) + 2e-5
        residuals.append(tuple(actual - wanted for actual, wanted in zip(path[-1], (end, 0., 3.1))))
        if depth == DEPTH:
            assert all(p[0] * direction > -LENGTH for p in path)
    assert residuals[0] == pytest.approx(residuals[1], abs=2e-5)
    if frames % 2 == 0:
        assert any(abs(value) > 2e-5 for value in residuals[0])  # Native original-start control.


@pytest.mark.parametrize("direction", [1, -1])
def test_native_goal_kick_main_contact_block_uses_advanced_ball_and_full_runup(native, direction):
    """Actual Main contact block and hit-root calculation, synthetic motion table.

    This intentionally tests the correction block's ABI/data contract rather
    than pretending to emulate animation scheduling or a whole match.
    """
    import unicorn
    uc, r = _goal_machine(native)
    player, ball, table, vtable, adjust_vtable = 0x1004000, 0x1001000, 0x1001100, 0x1002000, 0x1002200
    angle = 90. if direction == 1 else 270.
    frames = 15
    ball_x = (-LENGTH + DEPTH) * direction
    start = (ball_x - 6 * direction, 0., 3.1)
    uc.mem_write(player, struct.pack("<Q", vtable))
    uc.mem_write(player + 8, struct.pack("<3f", *start))
    uc.mem_write(player + 0x20, struct.pack("<f", angle))
    uc.mem_write(player + 0x39d8, struct.pack("<f", 1.))
    uc.mem_write(ball, struct.pack("<3f", ball_x, 0., 3.1))
    uc.mem_write(table, struct.pack("<H", 0x6b1))
    for offset, target in ((0x78, 0x1000810), (0x80, 0x1000814)):
        uc.mem_write(vtable + offset, struct.pack("<Q", target))
        uc.mem_write(target, struct.pack("<I", 0xd65f03c0))
    uc.mem_write(player + 0x420, struct.pack("<Q", adjust_vtable))
    uc.mem_write(adjust_vtable + 0x18, struct.pack("<Q", 0x1000818))
    uc.mem_write(0x1000818, struct.pack("<I", 0xd65f03c0))
    observed = []
    def vector(machine, values):
        for register, value in zip((r.UC_ARM64_REG_S0, r.UC_ARM64_REG_S1, r.UC_ARM64_REG_S2), values):
            _put_float(machine, register, value)
    def intercept(machine, address, size, _):
        if address == 0x1000810:
            machine.reg_write(r.UC_ARM64_REG_X0, 0)
        elif address == 0x1000814:
            machine.reg_write(r.UC_ARM64_REG_X0, table)
        elif address == 0x3889650:
            machine.reg_write(r.UC_ARM64_REG_X0, ball)
        elif address == 0x387ec00:
            machine.reg_write(r.UC_ARM64_REG_X0, 0x1001200)
        elif address == 0x3889d10:
            vector(machine, (0., 0., 600.))
        elif address == 0x3909b10:
            vector(machine, (0., 0., 560.))
        elif address == 0x383c750:
            machine.reg_write(r.UC_ARM64_REG_PC, 0x645ee2c)
        elif address == 0x3802ed0:
            vector(machine, (0., 0., .23))
        elif address == 0x3884f30:
            vector(machine, (.12 * direction, 0., 0.))
        elif address == 0x387e070:
            target = struct.unpack("<3f", machine.mem_read(machine.reg_read(r.UC_ARM64_REG_X1), 12))
            current = struct.unpack("<3f", machine.mem_read(machine.reg_read(r.UC_ARM64_REG_X2), 12))
            observed.append((target, current, machine.reg_read(r.UC_ARM64_REG_W3)))
            machine.reg_write(r.UC_ARM64_REG_PC, 0x7b186fc)
        elif address == 0x38e8ec0:
            _put_float(machine, r.UC_ARM64_REG_S0,
                math.sin(math.radians(_get_float(machine, r.UC_ARM64_REG_S0))) * _get_float(machine, r.UC_ARM64_REG_S1))
    uc.hook_add(unicorn.UC_HOOK_CODE, intercept)
    for register, value in ((r.UC_ARM64_REG_X8, vtable), (r.UC_ARM64_REG_X19, player),
                            (r.UC_ARM64_REG_X20, 0x1001300), (r.UC_ARM64_REG_X21, frames)):
        uc.reg_write(register, value)
    _put_float(uc, r.UC_ARM64_REG_S8, angle)
    _put_float(uc, r.UC_ARM64_REG_S10, 0.)
    _run(uc, r, 0x657c59c, [], stop=0x657c788)
    assert len(observed) == 1
    target, current, duration = observed[0]
    assert current == pytest.approx(start, abs=2e-6)
    assert target == pytest.approx((ball_x - .4 * direction, 0., 3.1), abs=2e-6)
    assert duration == frames
    for _ in range(frames):
        _run(uc, r, 0x7b1903c, [player + 0x420, 0, player + 8, 0x1002900])
    assert struct.unpack("<3f", uc.mem_read(player + 8, 12)) == pytest.approx(target, abs=2e-5)


def test_native_long_goal_kick_uses_absolute_depth_then_mini_block_restores_spacing(native, adapter, state):
    """Synthetic constant proves the native dimensional contract, not a dump
    of a particular team's tactics or an asserted real constant value."""
    import unicorn
    read, machine, r = native
    uc = machine()
    for address in (0x63e7000, 0x7e27000, 0x7f10000, 0x380e000, 0x38f7000, 0x38e1000):
        uc.mem_map(address, 0x1000)
    for address, size in ((0x63e7440, 732), (0x7e27f40, 4), (0x7f102dc, 4), (0x81acfc0, 28)):
        uc.mem_write(address, read(address, size))
    for address in (0x380ef50, 0x38f71e0, 0x38e1260):
        uc.mem_write(address, struct.pack("<I", 0xd65f03c0))
    inp, positions, field, match, ai, constants, anime = (
        0x1010000, 0x1030000, 0x1031000, 0x1032000, 0x1050000, 0x1035000, 0x1036000)
    s = state
    goal_state(s)
    uc.mem_write(inp, bytes(s["input"]))
    uc.mem_write(match, bytes(s["match"]))
    uc.mem_write(ai, bytes(s["ai"][1]))
    uc.mem_write(field, bytes(s["field"]))
    for offset, pointer in ((0, field), (0x10, ai), (0x18, ai), (0x28, match),
                            (0xf0, constants), (0xf8, 0x1040000), (0x128, ai + 0x4c00)):
        uc.mem_write(inp + offset, struct.pack("<Q", pointer))
    uc.mem_write(inp + 0x110, struct.pack("<I", 1))
    uc.mem_write(inp + 0x10c, b"\0")
    uc.mem_write(constants + 0x1b4, struct.pack("<f", 100.))
    uc.mem_write(constants + 0x1c4, struct.pack("<f", -20.))
    uc.mem_write(constants + 0x1c8, struct.pack("<f", .5))
    def intercept(machine, address, size, _):
        if address == 0x380ef50:
            machine.reg_write(r.UC_ARM64_REG_X0, anime)
        elif address in (0x38f71e0, 0x38e1260):
            machine.reg_write(r.UC_ARM64_REG_X0, 0)
    uc.hook_add(unicorn.UC_HOOK_CODE, intercept)
    for half_length in (52.56, LENGTH):
        uc.mem_write(field, struct.pack("<f", half_length))
        uc.mem_write(positions, bytes(s["positions"]))
        _run(uc, r, 0x63e7440, [0x1001000, inp, 0x1020000, positions])
        values = struct.unpack("<33f", uc.mem_read(positions, 132))
        assert all(values[slot * 3] == -20. for slot in (0, 2, 4, 6, 9))
    ctypes.memmove(s["positions"], bytes(uc.mem_read(positions, 132)), 132)
    assert adapter.mini_setpiece_goalkick_targets(s["match"], s["ai"][1], s["field"],
                                                  1, 7, s["positions"]) == 1
    assert min(s["positions"][slot].x for slot in (0, 2, 4, 6, 9)) > -LENGTH * .11


@pytest.mark.parametrize("side,direction", [(0, 1), (0, -1), (1, 1), (1, -1)])
@pytest.mark.parametrize("restart", [3, 4])
def test_native_world_conversion_matches_initial_boundary_for_both_sides_and_halves(
        native, adapter, state, side, direction, restart):
    """Native final direction/store loop proves the later boundary is world
    space. Compare changed targets only; preserve every other original slot."""
    read, _, _ = native
    uc, r = _goal_machine(native)
    uc.mem_map(0x63f2000, 0x2000)
    uc.mem_write(0x63f2c50, read(0x63f2c50, 0x2b4))
    uc.mem_map(0x81a9000, 0x1000)
    uc.mem_write(0x81a9000, read(0x81a9000, 0x1000))
    s = state
    taker = 7 if restart == 3 else 0
    u32(s["match"], 0x1514, restart)
    u32(s["match"], 0x1518, 0)
    u32(s["match"], 0x16fc, taker)
    u32(s["owner"], 0, side)
    u32(s["owner"], 0x228, taker)
    s["ai"][side][0x254] = bytes([direction & 255])
    if restart == 3:
        changed = adapter.mini_setpiece_goalkick_targets(s["match"], s["ai"][side], s["field"],
                                                         side, taker, s["positions"])
    else:
        changed = adapter.mini_setpiece_targets(s["match"], s["ai"][side], s["formation"],
                                                s["field"], side, taker, s["positions"])
    assert changed == 1
    sp = 0x101f000
    owner, ai, analysis, match, formation = 0x1003000, 0x1006000, 0x1008000, 0x1009000, 0x100d000
    uc.mem_write(ai, bytes(s["ai"][side])[:0x280])
    uc.mem_write(match, bytes(s["match"]))
    uc.mem_write(owner, struct.pack("<I", side))
    # Enter the native branch that converts the computed restart destinations;
    # alternate native branches restore native temporary/keeper positions.
    uc.mem_write(owner + 8, struct.pack("<I", 0x7ff))
    uc.mem_write(owner + 0x40, struct.pack("<I", 0x7ff))
    uc.mem_write(owner + 0xba8, struct.pack("<Q", formation))
    uc.mem_write(sp + 0x1c0, bytes(s["positions"]))
    for offset, value in ((0x290, ai), (0x2a0, analysis), (0x2a8, match), (0x30, owner), (0x18, 1)):
        uc.mem_write(sp + offset, struct.pack("<Q", value))
    uc.mem_write(sp + 0x390, struct.pack("<I", 1))
    uc.reg_write(r.UC_ARM64_REG_X22, sp + 0x1c0)
    _run(uc, r, 0x63f2c50, [], stop=0x63f2f04)
    native_world = struct.unpack("<33f", uc.mem_read(formation + 0x3c28, 132))
    adapter.mini_setpiece_adjust(s["owner"], 1, None)
    actual = (Vector * 11).from_buffer(s["formation"], 0x3c28)
    for order in range(11):
        role = struct.unpack_from("<I", s["ai"][side], 0x4c00 + order * 4)[0]
        admitted = s["match"][0x1708 + side * 11 + order] != b"\0"
        if admitted and role and not (side == 0 and order == taker):
            assert (actual[order].x, actual[order].y, actual[order].z) == pytest.approx(
                native_world[order * 3:order * 3 + 3], abs=1e-6)
            assert actual[order].x == pytest.approx(s["positions"][order].x * direction)
            assert actual[order].z == pytest.approx(s["positions"][order].z * direction)
        else:
            assert (actual[order].x, actual[order].y, actual[order].z) == (42, 1, -3)
