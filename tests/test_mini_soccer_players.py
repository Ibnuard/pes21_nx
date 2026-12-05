"""Native admission equivalence and real reduced-team forfeiture checks.

The optional ARM64 probes execute the supplied compatible native library.
They do not emulate an entire Switch match or establish rendered behaviour.
"""
from pathlib import Path
import ctypes
import faulthandler
import hashlib
import os
import re
import shutil
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "source/mini_soccer_players.inc"
NATIVE_SHA = "a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187"


@pytest.fixture(scope="module")
def adapter(tmp_path_factory):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for native admission adapter")
    folder = tmp_path_factory.mktemp("mini-admission")
    source = SOURCE.read_text(encoding="utf-8")
    code = '#include "mini_soccer.h"\n#include <string.h>\n'
    code += 'static int weekly_knockout;\nvoid set_weekly_knockout(int x){weekly_knockout=x;}\n'
    code += 'int mini_story_knockout_active(void){return weekly_knockout;}\n'
    code += 'void set_active(int x){if(x){mini_soccer_set_capability(MINI_SOCCER_REQUIRED_CAPS,1);mini_soccer_begin();}else mini_soccer_end();}\n'
    code += source.split("static void mini_soccer_players_install", 1)[0].replace("static ", "")
    code += r'''
/* The host probe needs no MSYS runtime inside Windows Python. */
void *memcpy(void *dst, const void *src, size_t n) {
  unsigned char *d=dst; const unsigned char *s=src;
  for(size_t i=0;i<n;i++) d[i]=s[i];
  return dst;
}
void *memset(void *dst, int value, size_t n) {
  unsigned char *d=dst;
  for(size_t i=0;i<n;i++) d[i]=(unsigned char)value;
  return dst;
}
uint32_t member(const void *c, uint32_t n) {
  return n < 40u ? ((const uint8_t *)c)[0x1b4u+n] : 255u;
}
uint32_t order(const void *o, uint32_t m) {
  if (m > 39u) return 255u;
  const uint32_t *p = (const uint32_t *)((const uint8_t *)o+4u);
  for (uint32_t i=0; i<40u; i++) if (p[i] == m) return i;
  return 255u;
}
void set_member(void *o, uint32_t n, uint32_t m) {
  if (n < 40u && (m < 40u || m == 255u))
    memcpy((uint8_t *)o+4u+n*4u, &m, 4u);
}
void *test_registry;
uint32_t test_coach;
void *get_registry(void) { return test_registry; }
uint32_t is_coach(const void *c, uint32_t side) { return test_coach; }
void set_coach_context(void *registry, uint32_t coach) {
  test_registry=registry; test_coach=coach;
}
void init_helpers(void) {
  mini_soccer_common_member=member;
  mini_soccer_native_order=order;
  mini_soccer_order_member=set_member;
  mini_soccer_native_registry=get_registry;
  mini_soccer_cursor_is_coach=is_coach;
}
'''
    cfile = folder / "adapter.c"
    dll = folder / ("adapter.dll" if os.name == "nt" else "adapter.so")
    cfile.write_text(code, encoding="utf-8")
    runtime_flags = ["-nostdlib", "-Wl,--entry,0"] if os.name == "nt" else []
    subprocess.run([compiler, "-shared", "-std=c11", "-DPES_MINI_SOCCER_EXPERIMENT=1", "-O2", "-fno-builtin", *runtime_flags, "-I", str(ROOT / "source"),
                    str(cfile), str(ROOT / "source/mini_soccer.c"), "-o", str(dll)], check=True, capture_output=True, text=True)
    dll_directory = os.add_dll_directory(str(Path(compiler).parent)) if os.name == "nt" else None
    had_faulthandler = faulthandler.is_enabled()
    if os.name == "nt" and had_faulthandler:
        faulthandler.disable()
    lib = ctypes.CDLL(str(dll))
    lib._dll_directory = dll_directory
    lib.init_helpers()
    lib.set_active.argtypes = [ctypes.c_int]
    for name in ["mini_soccer_match_info_set_entry", "mini_soccer_flow_output_set_entry"]:
        getattr(lib, name).argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32]
    lib.mini_soccer_match_env_from_common.argtypes = [ctypes.c_void_p] + [ctypes.c_uint8] * 3
    lib.mini_soccer_match_env_from_tmpdb.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    lib.mini_soccer_plan_to_team_pre.argtypes = [ctypes.c_void_p] * 3 + [ctypes.c_uint32]
    lib.mini_soccer_team_set_tmp_role.argtypes = [ctypes.c_void_p, ctypes.c_int32, ctypes.c_uint32,
                                                 ctypes.c_int32, ctypes.c_uint32]
    lib.mini_soccer_team_set_tmp_position.argtypes = [ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p,
                                                     ctypes.c_int32, ctypes.c_uint32]
    lib.mini_soccer_team_set_captain.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    lib.mini_soccer_team_set_kicker.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32]
    lib.mini_soccer_team_set_overlap.argtypes = [ctypes.c_void_p, ctypes.c_int32, ctypes.c_uint32]
    lib.mini_soccer_team_set_auto_member.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    lib.set_coach_context.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    lib.mini_soccer_auto_member_mode.argtypes = [ctypes.c_void_p]
    lib.mini_soccer_auto_member_mode.restype = ctypes.c_uint32
    try:
        yield lib
    finally:
        if os.name == "nt" and had_faulthandler:
            faulthandler.enable()


@pytest.fixture(scope="module")
def native():
    library = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not library.is_file():
        pytest.skip("Optional legally supplied compatible PES21 libUE4.so required")
    elfapi = pytest.importorskip("elftools.elf.elffile")
    ucapi = pytest.importorskip("unicorn")
    regs = pytest.importorskip("unicorn.arm64_const")
    names = {
        "info": "_ZN5match8registry9MatchInfo8SetEntryE8PlayerNob",
        "flow": "_ZN5match10FlowOutput8SetEntryE8PlayerNob",
        "env": "_ZN9game_mode21SetMatchEnvFromCommonEPN5match8registry8MatchEnvEhhh",
        "count": "_ZNK5match8registry9MatchInfo11GetEntryNumE8HomeAway",
        "entry_check": "_ZN5match4Flow14ExecEntryCheckEPKN5cobra4game7ContextE",
        "env_ctor": "_ZN5match8registry8MatchEnvC1Ev",
        "pre": "_ZN9game_mode30SetMatchPlanToTeamParameterPreEPN5match8registry9OrderInfoEPNS1_10TeamAIInfoEPKN9matchPlan4DataE8HomeAway",
        "tmp_role": "_ZN5match5input13TeamParameter10SetTmpRoleE7OrderNo8PositionNS0_13FormationTypeENS0_19TeamTacticsPlanKindE",
        "tmp_position": "_ZN5match5input13TeamParameter14SetTmpPositionE7OrderNoRKN4math7Vector3ENS0_13FormationTypeENS0_19TeamTacticsPlanKindE",
        "common_member": "_ZNK9matchPlan14CommonDataInfo11GetMemberIdE7OrderNo",
        "native_order": "_ZNK5match8registry9OrderInfo22GetOrderNoFromMemberIdE8MemberId",
        "order_member": "_ZN5match8registry9OrderInfo11SetMemberIdEj8MemberId",
        "now": "_ZN9game_mode30SetMatchPlanToTeamParameterNowEPPKN5match8registry9OrderInfoEPNS1_10TeamAIInfoEPKNS1_9FieldInfoEPNS1_25ConceptArrangeReleaseInfoEPKN9matchPlan4DataEPKNS_12CheckControlE8HomeAwaybbjb",
        "reflect": "_ZN5match5input13TeamParameter24ReflectTmpToOrdinaryDataEv",
        "captain": "_ZN5match5input13TeamParameter10SetCaptainE8MemberId",
        "kicker": "_ZN5match5input13TeamParameter9SetKickerE8MemberId12FreeKickKind",
        "overlap": "_ZN5match5input13TeamParameter19SetDfOverlapSetplayENS1_15DfOverlapNumberE8MemberId",
        "auto_member": "_ZN5match5input13TeamParameter19SetAutoMemberChangeENS1_16AutoMemberChangeE",
        "auto_mode": "_ZN5match2ai16TeamMemberChange19GetAutoMemberChangeEv",
        "registry": "_ZN5match8registry14GlobalRegistry19GetInstanceForRetryEv",
        "coach": "_ZNK5match8registry10CursorInfo15IsUserCoachTeamE8HomeAway",
        "get_auto": "_ZNK5match5input13TeamParameter19GetAutoMemberChangeEv",
        "tmpdb_env": "_ZN9game_mode31SetTmpdbMatchToRegistryMatchEnvEPN5match8registry8MatchEnvERKN5tmpdb5MatchE",
        "offside_player": "_ZN5match2ai5Judge18GetOffsidePlayerNoEv",
        "judge_offside": "_ZN5match2ai5Judge12JudgeOffsideEv",
    }
    values = {}
    with library.open("rb") as stream:
        assert hashlib.file_digest(stream, "sha256").hexdigest() == NATIVE_SHA
        elf = elfapi.ELFFile(stream)
        dyn = elf.get_section_by_name(".dynsym")
        strings = elf.get_section(dyn["sh_link"]).data()
        for off, info, other, section, address, length in struct.iter_unpack("<IBBHQQ", dyn.data()):
            name = strings[off:strings.find(b"\0", off)].decode()
            if name not in names.values():
                continue
            stream.seek(next(elf.address_offsets(address)))
            values[next(key for key, wanted in names.items() if wanted == name)] = (
                address, stream.read(length))
    assert values.keys() == names.keys()
    was_enabled = faulthandler.is_enabled()
    if os.name == "nt" and was_enabled:
        faulthandler.disable()
    try:
        vm = ucapi.Uc(ucapi.UC_ARCH_ARM64, ucapi.UC_MODE_ARM)
        mapped = set()
        for address, raw in values.values():
            for page in range(address & ~4095, (address + len(raw) + 4095) & ~4095, 4096):
                if page not in mapped:
                    vm.mem_map(page, 4096)
                    mapped.add(page)
            vm.mem_write(address, raw)
        vm.mem_map(0x100000000, 0x40000)
        plt_targets = {0x3825570: "count", 0x38e7400: "common_member",
                       0x381d530: "native_order", 0x37faad0: "order_member",
                       0x38cb470: "get_auto"}
        for address in plt_targets:
            if (address & ~4095) not in mapped:
                vm.mem_map(address & ~4095, 4096)
                mapped.add(address & ~4095)
        vm.reg_write(regs.UC_ARM64_REG_CPACR_EL1, 3 << 20)

        def redirect(vm, address, length, user):
            if address in plt_targets:
                vm.reg_write(regs.UC_ARM64_REG_PC, values[plt_targets[address]][0])
        for address in plt_targets:
            vm.hook_add(ucapi.UC_HOOK_CODE, redirect, begin=address, end=address)
        vm.mem_map(0x95c2000, 4096)
        vm.mem_map(0x3820000, 4096)
        def coach_result(vm, address, length, user):
            # Isolate the original getter's dispatch from unrelated sys::Status.
            vm.reg_write(regs.UC_ARM64_REG_X0, vm.mem_read(vm.reg_read(regs.UC_ARM64_REG_X0), 1)[0])
            vm.reg_write(regs.UC_ARM64_REG_PC, vm.reg_read(regs.UC_ARM64_REG_LR))
        vm.hook_add(ucapi.UC_HOOK_CODE, coach_result, begin=0x38206f0, end=0x38206f0)
        yield vm, regs, values, names
    finally:
        if os.name == "nt" and was_enabled:
            faulthandler.enable()


def call_native(native, name, *args):
    vm, regs, values, _ = native
    for register, arg in zip([regs.UC_ARM64_REG_X0, regs.UC_ARM64_REG_X1,
                              regs.UC_ARM64_REG_X2, regs.UC_ARM64_REG_X3,
                              regs.UC_ARM64_REG_X4], args):
        vm.reg_write(register, arg)
    vm.reg_write(regs.UC_ARM64_REG_LR, 0x100000000)
    vm.reg_write(regs.UC_ARM64_REG_SP, 0x10003f000)
    vm.emu_start(values[name][0], 0x100000000, count=20000)
    assert vm.reg_read(regs.UC_ARM64_REG_PC) == 0x100000000
    return vm.reg_read(regs.UC_ARM64_REG_X0)


def team_buffers(side, permutation):
    orders = ctypes.create_string_buffer(0x100)
    team = ctypes.create_string_buffer(0xb000)
    plan = ctypes.create_string_buffer(0x500)
    for order in range(40):
        struct.pack_into("<I", orders, 4 + order * 4, order)
    members = permutation + list(range(11, 40))
    for slot, member in enumerate(members):
        plan[0x14 + side * 0x218 + 0x1b4 + slot] = member
    return orders, team, plan


def make_team(adapter, side, permutation):
    buffers = team_buffers(side, permutation)
    adapter.mini_soccer_plan_to_team_pre(*buffers, side)
    return buffers


def test_pre_bridge_is_native_equivalent_with_permuted_members(adapter, native):
    adapter.set_active(0)
    adapter.mini_soccer_players_prepare_match()
    permutation = [5, 1, 7, 3, 2, 0, 9, 4, 10, 6, 8]
    vm = native[0]
    for side in [0, 1]:
        orders, team, plan = team_buffers(side, permutation)
        for address, buffer in [(0x100005000, orders), (0x100006000, plan),
                                 (0x100010000, team)]:
            vm.mem_write(address, buffer.raw)
        call_native(native, "pre", 0x100005000, 0x100010000, 0x100006000, side)
        adapter.mini_soccer_plan_to_team_pre(orders, team, plan, side)
        assert orders.raw == bytes(vm.mem_read(0x100005000, len(orders)))
        assert team.raw == bytes(vm.mem_read(0x100010000, len(team)))


def test_initial_entries_are_remapped_before_kickoff_and_reset_on_rematch(adapter, native):
    adapter.set_active(1)
    adapter.mini_soccer_players_prepare_match()
    info = ctypes.create_string_buffer(0x3000)
    for player in range(22):
        adapter.mini_soccer_match_info_set_entry(info, player, 1)
    assert info.raw[0x1708:0x171e] == b"\1" * 22
    permutations = [[5, 1, 7, 3, 2, 0, 9, 4, 10, 6, 8],
                    [3, 2, 0, 4, 8, 6, 1, 7, 10, 9, 5]]
    teams = []
    for side, permutation in enumerate(permutations):
        teams.append(make_team(adapter, side, permutation))
        expected = bytes(int(order in [permutation[i] for i in (0,2,4,6,7,8,10)]) for order in range(11))
        assert info.raw[0x1708 + side * 11:0x1713 + side * 11] == expected
        assert expected[permutation[0]] == 1  # The actual keeper can have odd actor order.
    native[0].mem_write(0x100010000, info.raw)
    assert call_native(native, "count", 0x100010000, 0) == 7
    assert call_native(native, "count", 0x100010000, 1) == 7
    before_reset = info.raw
    adapter.mini_soccer_players_prepare_match()
    fresh = ctypes.create_string_buffer(0x3000)
    for player in range(22):
        adapter.mini_soccer_match_info_set_entry(fresh, player, 1)
    assert fresh.raw[0x1708:0x171e] == b"\1" * 22
    new_teams = [make_team(adapter, side, list(range(11))) for side in range(2)]
    assert fresh.raw[0x1708:0x171e] == bytes([1,0,1,0,1,0,1,1,1,0,1]) * 2
    assert info.raw == before_reset  # No stale previous-match pointer writes.


def test_default_parameter_setters_match_native(adapter, native):
    adapter.set_active(0)
    adapter.mini_soccer_players_prepare_match()
    vm = native[0]
    baseline = bytearray(b"\xa5" * 0x1600)
    struct.pack_into("<I", baseline, 0, 2)
    position = (ctypes.c_float * 3)(-18.25, 0.0, 7.5)
    vm.mem_write(0x100008000, bytes(position))
    for order, formation, tactics in [(0, 0, 0), (10, 2, 2), (5, 1, 3),
                                      (11, 0, 0), (0, 3, 0), (0, 0, 4)]:
        for kind in ["tmp_role", "tmp_position"]:
            vm.mem_write(0x100010000, bytes(baseline))
            buf = ctypes.create_string_buffer(bytes(baseline), len(baseline))
            value = 5 if kind == "tmp_role" else 0x100008000
            call_native(native, kind, 0x100010000, order & 0xffffffff, value, formation, tactics)
            if kind == "tmp_role":
                adapter.mini_soccer_team_set_tmp_role(buf, order, 5, formation, tactics)
            else:
                adapter.mini_soccer_team_set_tmp_position(buf, order, position, formation, tactics)
            assert buf.raw == bytes(vm.mem_read(0x100010000, len(baseline)))


def test_invalid_indices_and_member_maps_fail_closed(adapter):
    original = (ctypes.c_float * 3)(10.0, 20.0, 30.0)
    for active in [0, 1]:
        adapter.set_active(active)
        baseline = b"\xa5" * 0x1600
        for order, formation in [(-1, 0), (0, -1), (-2147483648, 0), (0, -2147483648)]:
            buf = ctypes.create_string_buffer(baseline, len(baseline))
            adapter.mini_soccer_team_set_tmp_role(buf, order, 5, formation, 0)
            adapter.mini_soccer_team_set_tmp_position(buf, order, original, formation, 0)
            assert buf.raw == baseline
    for missing in [False, True]:
        adapter.mini_soccer_players_prepare_match()
        info = ctypes.create_string_buffer(0x3000)
        for player in range(22):
            adapter.mini_soccer_match_info_set_entry(info, player, 1)
        orders, team, plan = team_buffers(0, [0] * 11)
        adapter.mini_soccer_plan_to_team_pre(orders, team, None if missing else plan, 0)
        assert adapter.mini_soccer_players_setup_failed() == 1
        assert info.raw[0x1708:0x1713] == b"\0" * 11
        for player in range(11):
            adapter.mini_soccer_match_info_set_entry(info, player, 1)
        assert info.raw[0x1708:0x1713] == b"\0" * 11
    adapter.mini_soccer_players_prepare_match()
    assert adapter.mini_soccer_players_setup_failed() == 0


def test_default_restart_and_auto_change_setters_match_native(adapter, native):
    adapter.set_active(0)
    vm = native[0]
    cases = [
        ("captain", "mini_soccer_team_set_captain", [(0,), (39,), (40,), (255,)]),
        ("kicker", "mini_soccer_team_set_kicker", [(0, 0), (39, 5), (40, 0), (255, 5), (0, 6)]),
        ("overlap", "mini_soccer_team_set_overlap", [(0, 0), (2, 39), (0, 40), (2, 255), (3, 0)]),
        ("auto_member", "mini_soccer_team_set_auto_member", [(0,), (1,), (2,), (3,), (4,)])]
    baseline = b"\xa5" * 0x1600
    for name, replacement, args_list in cases:
        for args in args_list:
            vm.mem_write(0x100010000, baseline)
            buf = ctypes.create_string_buffer(baseline, len(baseline))
            call_native(native, name, 0x100010000, *args)
            getattr(adapter, replacement)(buf, *args)
            assert buf.raw == bytes(vm.mem_read(0x100010000, len(baseline)))


def test_restarts_only_assign_admitted_members_and_auto_subs_are_disabled(adapter):
    adapter.set_active(1)
    adapter.mini_soccer_players_prepare_match()
    info = ctypes.create_string_buffer(0x3000)
    for player in range(22):
        adapter.mini_soccer_match_info_set_entry(info, player, 1)
    permutation = [5, 1, 7, 3, 2, 0, 9, 4, 10, 6, 8]
    orders, team, plan = make_team(adapter, 0, permutation)
    parameters = ctypes.addressof(team) + 0x8e08
    read = lambda offset: ctypes.c_uint32.from_address(parameters + offset).value
    for kind in range(6):
        adapter.mini_soccer_team_set_kicker(parameters, 1, kind)
        assert read(0x143c + kind*4) == 8  # Excluded member -> actual forward.
        adapter.mini_soccer_team_set_kicker(parameters, 7, kind)
        assert read(0x143c + kind*4) == 7  # Keep an admitted original taker.
    adapter.mini_soccer_match_info_set_entry(info, 8, 0)  # Forward sent off.
    adapter.mini_soccer_team_set_kicker(parameters, 8, 0)
    assert read(0x143c) == 10  # Fall back to another admitted outfield player.
    adapter.mini_soccer_team_set_captain(parameters, 1)
    assert read(0x1438) == 10
    adapter.mini_soccer_team_set_overlap(parameters, 0, 1)
    assert read(0x1454) == 255
    adapter.mini_soccer_team_set_overlap(parameters, 0, 7)
    assert read(0x1454) == 7
    adapter.mini_soccer_team_set_auto_member(parameters, 3)
    assert read(0x1460) == 0


def test_com_and_coach_auto_change_dispatch_matches_native_and_mini_is_off(adapter, native):
    vm = native[0]
    change = ctypes.create_string_buffer(0x400)
    registry = ctypes.create_string_buffer(0x400)
    team = ctypes.create_string_buffer(0xb000)
    cursor = ctypes.create_string_buffer(8)
    struct.pack_into("<Q", change, 0x370, ctypes.addressof(team))
    struct.pack_into("<Q", registry, 0x310, ctypes.addressof(cursor))
    vm.mem_write(0x95c2b68, struct.pack("<Q", 0x100008000))
    vm.mem_write(0x100008000, struct.pack("<Q", 0x100006000))
    vm.mem_write(0x100006310, struct.pack("<Q", 0x100007000))
    vm.mem_write(0x100005370, struct.pack("<Q", 0x100010000))
    for side in [0, 1]:
        struct.pack_into("<I", change, 8, side)
        vm.mem_write(0x100005008, struct.pack("<I", side))
        for coach in [0, 1]:
            adapter.set_coach_context(registry, coach)
            vm.mem_write(0x100007000, bytes([coach]))
            for setting in [0, 1, 2, 255]:
                team[0xa290] = setting
                struct.pack_into("<I", team, 0x8e08 + 0x1460, 3)
                vm.mem_write(0x100010000, team.raw)
                expected = call_native(native, "auto_mode", 0x100005000)
                adapter.set_active(0)
                assert adapter.mini_soccer_auto_member_mode(change) == expected
                adapter.set_active(1)
                assert adapter.mini_soccer_auto_member_mode(change) == 0


def test_mapped_keeper_and_231_shape_survive_native_tmp_reflection(adapter, native):
    adapter.set_active(1)
    adapter.mini_soccer_players_prepare_match()
    permutation = [5, 1, 7, 3, 2, 0, 9, 4, 10, 6, 8]
    orders, team, plan = make_team(adapter, 0, permutation)
    parameters = ctypes.addressof(team) + 0x8e08
    original = (ctypes.c_float * 3)(-50.0, 0.0, 33.0)
    for slot, order in enumerate(permutation):
        for tactics in range(3):
            for formation in range(3):
                adapter.mini_soccer_team_set_tmp_role(parameters, order, 0 if slot == 0 else 1,
                                                      formation, tactics)
                adapter.mini_soccer_team_set_tmp_position(parameters, order, original, formation, tactics)
    raw = ctypes.string_at(parameters, 0x1600)
    vm = native[0]
    vm.mem_write(0x100010000, raw)
    call_native(native, "reflect", 0x100010000)
    reflected = bytes(vm.mem_read(0x100010000, len(raw)))
    expected = {0: (0, (-23.50720, 0, 0)), 2: (1, (-11.75360, 0, -9.44840)),
                4: (1, (-11.75360, 0, 9.65638)), 6: (6, (3.20553, 0, -14.56628)),
                7: (5, (3.20553, 0, 0)), 8: (7, (3.20553, 0, 14.67770)),
                10: (12, (18.16465, 0, 0))}
    for tactics in range(3):
        for formation in range(3):
            roles = [struct.unpack_from("<I", reflected, 0x28 + tactics*0x84 + order*12 + formation*4)[0]
                     for order in range(11)]
            assert [order for order, role in enumerate(roles) if role == 0] == [permutation[0]]
            for slot, (role, position) in expected.items():
                order = permutation[slot]
                assert roles[order] == role
                assert struct.unpack_from("<fff", reflected,
                    0x31c + tactics*0x18c + order*36 + formation*12) == pytest.approx(position, abs=1e-3)


def test_default_setters_match_native_for_all_slots_and_invalid_values(adapter, native):
    adapter.set_active(0)
    vm = native[0]
    baseline = b"\xa5" * 0x3000
    for target, function_name in [("info", "mini_soccer_match_info_set_entry"),
                                   ("flow", "mini_soccer_flow_output_set_entry")]:
        for player in [*range(24), 0xffffffff]:
            for enabled in [0, 1, 2, 3, 255]:
                vm.mem_write(0x100010000, baseline)
                buf = ctypes.create_string_buffer(baseline, len(baseline))
                call_native(native, target, 0x100010000, player, enabled)
                getattr(adapter, function_name)(buf, player, enabled)
                assert buf.raw == bytes(vm.mem_read(0x100010000, len(baseline)))


def test_edited_plans_keep_side_tactic_identity_across_pause_and_rematch(adapter, native):
    adapter.set_active(1)
    adapter.mini_soccer_players_prepare_match()
    permutation = [5, 1, 7, 3, 2, 0, 9, 4, 10, 6, 8]
    teams = [make_team(adapter, side, permutation) for side in range(2)]
    # An edited central midfielder becomes an attacking midfielder. The away
    # defensive plan and home attacking plan must not alias the same buffer.
    adapter.mini_soccer_plan_set(0, 0, 7, 8, 34, 52)
    adapter.mini_soccer_plan_set(1, 1, 7, 4, 17, 52)
    adapter.mini_soccer_plan_select(1, 1)
    dummy = (ctypes.c_float * 3)(-50, 0, 33)
    for reopen in range(3):
        if reopen:
            adapter.mini_soccer_players_prepare_match()
            teams = [make_team(adapter, side, permutation) for side in range(2)]
        for side, tactic, role, sign in [(0, 0, 8, 1), (1, 1, 4, -1), (1, 2, 4, -1)]:
            parameters = ctypes.addressof(teams[side][1]) + 0x8e08
            order = permutation[7]
            adapter.mini_soccer_team_set_tmp_role(parameters, order, 1, 0, tactic)
            adapter.mini_soccer_team_set_tmp_position(parameters, order, dummy, 0, tactic)
            native[0].mem_write(0x100010000, ctypes.string_at(parameters, 0x1600))
            call_native(native, "reflect", 0x100010000)
            reflected = bytes(native[0].mem_read(0x100010000, 0x1600))
            assert struct.unpack_from("<I", reflected, 0x28 + tactic*0x84 + order*12)[0] == role
            x, y, z = struct.unpack_from("<fff", reflected, 0x31c + tactic*0x18c + order*36)
            assert x * sign > 5 and y == z == 0
    # Starting a fresh fixture resets the old edits, but a pause/rematch did not.
    adapter.set_active(1)
    parameters = ctypes.addressof(teams[0][1]) + 0x8e08
    adapter.mini_soccer_team_set_tmp_role(parameters, permutation[7], 1, 0, 0)
    assert ctypes.c_uint32.from_address(parameters + 0x8c8 + permutation[7]*12).value == 5


def test_seven_real_entries_per_side_survive_pause_rejoin_and_keep_removals(adapter, native):
    adapter.set_active(1)
    adapter.mini_soccer_players_prepare_match()
    teams = [make_team(adapter, side, list(range(11))) for side in range(2)]
    info = ctypes.create_string_buffer(0x3000)
    flow = ctypes.create_string_buffer(0x3000)
    for _ in range(3):  # Initial setup, pause restoration, and a rejoin pass.
        for player in range(22):
            adapter.mini_soccer_flow_output_set_entry(flow, player, 1)
            adapter.mini_soccer_match_info_set_entry(info, player, flow.raw[0x2f00 + player])
        assert info.raw[0x1708:0x171e] == bytes([1,0,1,0,1,0,1,1,1,0,1]) * 2
        native[0].mem_write(0x100010000, info.raw)
        assert call_native(native, "count", 0x100010000, 0) == 7
        assert call_native(native, "count", 0x100010000, 1) == 7
    # A native injury/red-card exclusion must never be overridden to true.
    adapter.mini_soccer_match_info_set_entry(info, 2, 0)
    native[0].mem_write(0x100010000, info.raw)
    assert call_native(native, "count", 0x100010000, 0) == 6
    assert call_native(native, "count", 0x100010000, 1) == 7


def test_environment_mapping_matches_native_and_only_mini_changes_minimum(adapter, native):
    vm = native[0]
    for active in [0, 1]:
        adapter.set_active(active)
        for weather in [0, 1, 2, 3, 255]:
            for night, season in [(0, 0), (1, 1), (2, 255)]:
                baseline = bytearray(b"\xa5" * 0x90)
                baseline[0x17] = 7
                vm.mem_write(0x100010000, bytes(baseline))
                call_native(native, "env", 0x100010000, weather, night, season)
                expected = bytearray(vm.mem_read(0x100010000, len(baseline)))
                if active:
                    expected[0x17] = 4
                buf = ctypes.create_string_buffer(bytes(baseline), len(baseline))
                adapter.mini_soccer_match_env_from_common(buf, weather, night, season)
                assert buf.raw == expected
    adapter.set_active(0)
    adapter.mini_soccer_match_env_from_common(buf, 0, 0, 0)
    assert buf.raw[0x17] == 7


def test_native_forfeit_branch_accepts_six_and_preserves_four_player_minimum(adapter, native):
    vm, regs, _, _ = native
    pointer, registry, env, info, flow = (0x100001000, 0x100002000, 0x100003000,
                                         0x100010000, 0x100020000)
    vm.mem_write(pointer, struct.pack("<Q", registry))
    vm.mem_write(registry + 0x590, struct.pack("<Q", env))
    for counts, minimum, expected in [((7, 7), 4, "continue"), ((7, 3), 4, "forfeit"), ((6, 6), 7, "forfeit"), ((6, 6), 4, "continue"),
                                       ((4, 6), 4, "continue"), ((3, 6), 4, "forfeit"),
                                       ((6, 3), 4, "forfeit"), ((11, 11), 7, "continue")]:
        vm.mem_write(info, b"\0" * 0x2400)
        for side, count in enumerate(counts):
            vm.mem_write(info + 0x1708 + side * 11, b"\1" * count + b"\0" * (11 - count))
        vm.mem_write(env + 0x17, bytes([minimum]))
        vm.reg_write(regs.UC_ARM64_REG_X22, info)
        vm.reg_write(regs.UC_ARM64_REG_X29, pointer)
        vm.reg_write(regs.UC_ARM64_REG_X28, flow)
        # Execute the actual native threshold comparisons and both native count
        # calls, stopping before either branch begins changing match state.
        result = []
        def stop_branch(vm, address, length, user):
            if address in (0x61fa518, 0x61fa63c):
                result.append("forfeit" if address == 0x61fa518 else "continue")
                vm.emu_stop()
        import unicorn
        token = vm.hook_add(unicorn.UC_HOOK_CODE, stop_branch, begin=0x61fa518, end=0x61fa63c)
        try:
            vm.emu_start(0x61fa4ac, 0x61fa640, count=20000)
        finally:
            vm.hook_del(token)
        assert result == [expected], (counts, minimum, result)


def test_all_installer_fingerprints_match_owned_native(native):
    source = SOURCE.read_text(encoding="utf-8")
    guards = {name: (int(size), int(value, 16)) for name, size, value in re.findall(
        r'\{"([^"]+)",\s*(\d+)u,\s*(0x[0-9a-f]+)u\}', source)}
    _, _, values, names = native
    assert len(guards) == 25
    for key, name in names.items():
        raw = values[key][1]
        value = 2166136261
        for byte in raw:
            value = ((value ^ byte) * 16777619) & 0xffffffff
        assert guards[name] == (len(raw), value)
