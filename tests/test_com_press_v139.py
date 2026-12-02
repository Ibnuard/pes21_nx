"""Optional native Press transition/target contracts, not full-match simulation.

Owned ELF/PE bytes are read at test time and pinned. Caller admission, animation
gates and ActionMove physics remain outside these deliberately bounded probes.
"""
import struct

from test_com_defence_v130 import native, _run, _ptr, _word
from test_com_defence_v131 import _jump, _stubs
from test_fl26_defence_v138 import fl26


def test_mobile_published_outfield_pressure_reopens_delay_command(native):
    """A published Matchup (58) or Press (52) can replace Delay (51) immediately.
    Same-action 51 takes the native scheduling branch instead.
    """
    _, machine, api, r = native
    uc, mapping = machine(((0x66be47c, 2504, 0x55882ac7),))
    inp, team, move = 0x1001000, 0x2000000, 0x1003000
    mapping(team, 0xc000)
    for reg, value in ((r.UC_ARM64_REG_X19, inp),
        (r.UC_ARM64_REG_X21, team), (r.UC_ARM64_REG_X22, move)):
        uc.reg_write(reg, value)
    stopped = []

    def branch(mu, address, size, unused):
        if address in (0x66bec24, 0x66bec4c):
            stopped.append(address)
            mu.emu_stop()

    uc.hook_add(api.UC_HOOK_CODE, branch)
    for player in (1, 10, 12, 20, 21):
        _word(uc, inp + 4, player)
        _word(uc, move + 0x5d0, 51)
        _word(uc, team + 0x558 + (player % 11)*4, 255)
        for desired, expected in ((58, 0x66bec24), (52, 0x66bec24), (51, 0x66bec4c)):
            _word(uc, team + 0xa2a0 + (player % 11)*4, desired)
            uc.reg_write(r.UC_ARM64_REG_W26, 0)
            uc.emu_start(0x66bebd4, 0x1000800, count=100)
            assert stopped[-1] == expected
            if desired != 51:
                assert uc.reg_read(r.UC_ARM64_REG_W26) == 1


def test_mobile_press_exec_refreshes_all_carriers_before_action_move(native):
    """The actual target helper is executed, not a replacement target policy.
    A selected away outfield actor targets the current valid carrier each Exec;
    its old marking assignment is not consulted by this fast path.
    """
    _, machine, api, r = native
    uc, mapping = machine(((0x67796c8, 648, 0x4ef6f1ef),
        (0x6779950, 88, 0xdec0f80e)))
    actor, inp, output, action, registry = (0x1001000, 0x1002000,
        0x1003000, 0x1004000, 0x1005000)
    _word(uc, inp + 4, 21)
    _ptr(uc, inp + 0x38, registry)
    _word(uc, action, 52)
    _word(uc, actor + 0x40, 7)  # Deliberately stale previous target.
    _stubs(uc, mapping, (0x38d2fa0, 0x38d3ac0, 0x380ac00))
    _jump(uc, 0x38d2fa0, 0x67796c8)
    carrier, observed = [0], []

    def boundary(mu, address, size, unused):
        if address == 0x38d3ac0:
            assert mu.reg_read(r.UC_ARM64_REG_X0) == registry
            assert mu.reg_read(r.UC_ARM64_REG_W1) == 0
            mu.reg_write(r.UC_ARM64_REG_W0, carrier[0])
        elif address == 0x380ac00:
            assert [mu.reg_read(getattr(r, f"UC_ARM64_REG_X{i}")) for i in range(4)] == [actor, inp, output, action]
            observed.append(struct.unpack("<I", mu.mem_read(actor + 0x40, 4))[0])

    uc.hook_add(api.UC_HOOK_CODE, boundary)
    for owner in range(22):
        carrier[0] = owner
        _run(uc, r, 0x6779950, actor, inp, output, action)
    assert observed == list(range(22))
    assert struct.unpack("<I", uc.mem_read(actor + 0x50, 4))[0] == 22


def test_pc_press_exec_has_same_current_carrier_forwarding(fl26):
    """Actual FL26 target helper and Exec mirror the Mobile contract. Only
    owner lookup and the downstream ActionMove entry are environment stubs.
    """
    _, checked, api, r = fl26
    getter = checked(0x9634b0, 455, "28268cc7fd6672f69665434c9aafb69b6cf5b00c0a9a3882e1e880f3b0828b47")
    executor = checked(0x961fb0, 84, "2acaa428d2e6ee079e769d47a68a5dac2cfefe4f828e290d71c4683b6902c527")
    uc = api.Uc(api.UC_ARCH_X86, api.UC_MODE_64)
    for page in (0x961000, 0x962000, 0x963000, 0xa62000, 0x514000):
        uc.mem_map(page, 4096)
    uc.mem_write(0x9634b0, getter)
    uc.mem_write(0x961fb0, executor)
    owner_query, action_move = 0xa627e0, 0x5141f0
    for address in (owner_query, action_move):
        uc.mem_write(address, b"\xc3")  # Test-owned return boundary.
    actor, inp, output, action, registry = (0x10000000, 0x10010000,
        0x10020000, 0x10030000, 0x10040000)
    stack, stop = 0x20000000, 0x30000000
    uc.mem_map(actor, 0x50000)
    uc.mem_map(stack, 0x10000)
    uc.mem_map(stop, 4096)
    _word(uc, inp + 4, 21)
    _ptr(uc, inp + 0x38, registry)
    _word(uc, action, 52)
    _word(uc, actor + 0x48, 7)
    carrier, observed = [0], []

    def boundary(mu, address, size, unused):
        if address == owner_query:
            assert mu.reg_read(r.UC_X86_REG_RCX) == registry
            assert mu.reg_read(r.UC_X86_REG_EDX) == 0
            mu.reg_write(r.UC_X86_REG_EAX, carrier[0])
        elif address == action_move:
            assert [mu.reg_read(reg) for reg in (r.UC_X86_REG_RCX,
                r.UC_X86_REG_RDX, r.UC_X86_REG_R8, r.UC_X86_REG_R9)] == [actor, inp, output, action]
            observed.append(struct.unpack("<I", mu.mem_read(actor + 0x48, 4))[0])

    uc.hook_add(api.UC_HOOK_CODE, boundary)
    for owner in range(22):
        carrier[0] = owner
        _ptr(uc, stack + 0x8008, stop)
        for reg, value in ((r.UC_X86_REG_RCX, actor), (r.UC_X86_REG_RDX, inp),
            (r.UC_X86_REG_R8, output), (r.UC_X86_REG_R9, action),
            (r.UC_X86_REG_RSP, stack + 0x8008)):
            uc.reg_write(reg, value)
        uc.emu_start(0x961fb0, stop, count=1000)
        assert uc.reg_read(r.UC_X86_REG_RIP) == stop
    assert observed == list(range(22))
    assert struct.unpack("<I", uc.mem_read(actor + 0x58, 4))[0] == 22
