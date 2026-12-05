"""Mini rules use the native per-team offside gates, not a hidden HUD.

Execute the supplied ARM64 fixture initializer and judge; replace unrelated
tmpdb getters and candidate physics with explicit boundary stubs. This proves
rule gating and mode isolation, not a complete played Switch match.
"""
import ctypes
from pathlib import Path
import struct

import pytest

from test_mini_soccer_players import ROOT, SOURCE, adapter, native, call_native


@pytest.fixture(scope="module")
def rule_engine(native):
    import unicorn
    vm, regs, values, _ = native
    # Native tmpdb getters return stable fixture settings. Unrelated emotional
    # and golden-goal setters are no-ops at this explicit test boundary.
    getters = {0x38db6e0: 0, 0x390c380: 1, 0x382ace0: 1, 0x38a3030: 0,
        0x38bc9a0: 2, 0x3918ba0: 1, 0x3844d10: 0, 0x3914f10: 1,
        0x38339d0: 1, 0x37e2b10: 10, 0x38c8a80: 3, 0x384fcf0: 7,
        0x38ca200: 4, 0x38d3ac0: 0}
    boundaries = set(getters) | {0x38a3720, 0x38b1780, 0x3913650, 0x38960d0, 0x381a800}
    state = {"candidates": [], "awards": []}
    for address in boundaries:
        page = address & ~4095
        if not any(start <= page <= end for start, end, _ in vm.mem_regions()):
            vm.mem_map(page, 4096)
    def boundary(vm, address, length, user):
        x0 = vm.reg_read(regs.UC_ARM64_REG_X0)
        x1 = vm.reg_read(regs.UC_ARM64_REG_X1)
        if address == 0x38960d0:
            vm.reg_write(regs.UC_ARM64_REG_PC, values["offside_player"][0])
            return
        if address in getters:
            vm.reg_write(regs.UC_ARM64_REG_X0, getters[address])
        elif address in (0x38a3720, 0x38b1780):
            pass
        elif address == 0x3913650:
            state["candidates"].append(x1)
            vm.reg_write(regs.UC_ARM64_REG_X0, 1)
        elif address == 0x381a800:
            state["awards"].append(x1)
        vm.reg_write(regs.UC_ARM64_REG_PC, vm.reg_read(regs.UC_ARM64_REG_LR))
    hooks = [vm.hook_add(unicorn.UC_HOOK_CODE, boundary, begin=p, end=p) for p in boundaries]
    try:
        yield native, state
    finally:
        for hook in hooks:
            vm.hook_del(hook)


def test_initializer_plt_binding_is_guarded_native_entry(native):
    from elftools.elf.elffile import ELFFile
    import os
    library = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    with library.open("rb") as stream:
        elf = ELFFile(stream)
        dyn = elf.get_section_by_name(".dynsym")
        target = native[3]["tmpdb_env"]
        strings = elf.get_section(dyn["sh_link"]).data()
        names = [strings[off:strings.find(b"\0", off)].decode()
            for off, *_ in struct.iter_unpack("<IBBHQQ", dyn.data())]
        base = elf.get_section_by_name(".plt")["sh_addr"]
        slots = [base + 32 + index * 16 for index, (_, info, _) in enumerate(
            struct.iter_unpack("<QQq", elf.get_section_by_name(".rela.plt").data()))
            if names[info >> 32] == target]
        assert slots == [0x387b510]
        stream.seek(next(elf.address_offsets(slots[0])))
        hash_value = 2166136261
        for byte in stream.read(16):
            hash_value = ((hash_value ^ byte) * 16777619) & 0xffffffff
        assert hash_value == 0xc98bd160
    source = SOURCE.read_text(encoding="utf-8")
    assert "const size_t env_plt = 0x387b510u" in source
    assert "plt_hash != 0xc98bd160u" in source


@pytest.mark.parametrize("player", [2, 14])
def test_native_offside_award_is_disabled_for_each_mini_team_and_restored(adapter, rule_engine, player):
    native, state = rule_engine
    vm, regs, _, _ = native
    judge, pointer, registry, env = 0x100001000, 0x100002000, 0x100003000, 0x100008000
    analyze = 0x100009000
    vm.mem_write(judge, b"\0" * 0x400)
    vm.mem_write(judge + 0x3b8, struct.pack("<Q", pointer))
    vm.mem_write(pointer, struct.pack("<Q", registry))
    vm.mem_write(registry, b"\0" * 0x900)
    vm.mem_write(registry + 0x40, struct.pack("<Q", analyze))
    vm.mem_write(registry + 0x590, struct.pack("<Q", env))
    vm.mem_write(0x95c2b68, struct.pack("<Q", pointer))
    vm.mem_write(analyze, b"\0" * 0x26000)
    vm.mem_write(analyze + 0x253c4 + (player // 11) * 16, struct.pack("<I", 1 << player))
    baseline = bytes((i * 13 + 7) & 255 for i in range(0x90))
    original_calls = []
    # Run the real native initializer first, then bridge its result into the
    # production C wrapper. The wrapper must leave every other byte intact.
    vm.mem_write(env, baseline)
    call_native(native, "tmpdb_env", env, 0x100000100)
    initialized = bytes(vm.mem_read(env, len(baseline)))
    assert initialized[0x6e:0x70] == b"\1\1"
    callback_type = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_void_p)
    @callback_type
    def initialize(destination, match):
        original_calls.append(match)
        ctypes.memmove(destination, initialized, len(initialized))
    binding = ctypes.c_void_p.in_dll(adapter, "mini_soccer_tmpdb_environment_original")
    binding.value = ctypes.cast(initialize, ctypes.c_void_p).value
    try:
        for active, weekly_knockout in [(0, 0), (1, 0), (1, 1), (0, 0)]:
            adapter.set_active(active)
            adapter.set_weekly_knockout(weekly_knockout)
            buf = ctypes.create_string_buffer(baseline, len(baseline))
            adapter.mini_soccer_match_env_from_tmpdb(buf, 0x1234)
            expected = bytearray(initialized)
            if active:
                expected[0x6e:0x70] = b"\0\0"
            if weekly_knockout:
                expected[0x66:0x68] = b"\0\1"
            assert buf.raw == expected
            vm.mem_write(env, buf.raw)
            state["candidates"].clear()
            state["awards"].clear()
            call_native(native, "judge_offside", judge)
            assert state["candidates"] == ([] if active else [player])
            assert state["awards"] == ([] if active else [player])
        assert original_calls == [0x1234] * 4
    finally:
        binding.value = None
        adapter.set_weekly_knockout(0)
        adapter.set_active(0)
