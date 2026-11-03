"""Admission safety and bounded ARM64 native skill recognition.

Native tests read only requested pages from the optional compatible runtime.
They execute native recognition and unit dispatch, not rendered animations.
No extracted game code or command-table payload is embedded in this test.
"""
from pathlib import Path
import ctypes
import faulthandler
import os
import shutil
import struct
import subprocess

import pytest
from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "source/native_skill_controls.inc"


@pytest.fixture(scope="module")
def adapter(tmp_path_factory):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for skill admission tests")
    directory = tmp_path_factory.mktemp("native-skill-controls")
    code = r'''
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint64_t u64;
typedef struct { void *load_base; void *load_virtbase; uintptr_t load_size; } so_module;
static const char *symbols[] = {
  "_ZTVN5match3pad14ThinkUnitFeintE",
  "_ZN5match3pad13ThinkUnitListC2Ev",
  "_ZN5match3pad17ThinkUnitListWorkC2Ev",
  "_ZN5match3pad14ThinkUnitFeint4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE",
  "_ZNK5match8registry11PadAccessor16IsCommandEnteredEPKNS0_12FeintCommandERfbfifNS_14AnimeFeintKindE",
  "_ZN5match3pad18ThinkUnitInputDataC2ERKNS_22CommandPlayerInputDataE",
  "_ZNK5match8registry11PadAccessor7IsPressENS_5PadIdEi",
  "_ZNK5match8registry12PadInputUnit3GetEi"
};
static uintptr_t symbol_offsets[8];
uintptr_t so_try_find_addr_rx(so_module *module, const char *name) {
  for (unsigned i=0; i<8; ++i)
    if (!strcmp(name, symbols[i]))
      return symbol_offsets[i] ? (uintptr_t)module->load_virtbase+symbol_offsets[i] : 0;
  return 0;
}
void scene_runtime_note(const char *category, const char *message) {}
void set_symbol(unsigned i, uintptr_t offset) { symbol_offsets[i]=offset; }
'''
    for index, name in enumerate(["B", "A", "Y", "X", "L", "ZL", "StickL", "R",
                                 "ZR", "StickR", "Up", "Down", "Left", "Right",
                                 "Plus", "Minus", "AnySL", "AnySR"]):
        code += f"#define HidNpadButton_{name} (1ull << {index})\n"
    code += function((ROOT / "source/android_shim.c").read_text(encoding="utf-8"),
                     "native_lab_map_hid_buttons").replace("static ", "")
    code += SOURCE.read_text(encoding="utf-8").replace("static ", "")
    code += r'''
void *memcpy(void *dest, const void *source, size_t size) {
  unsigned char *d=dest; const unsigned char *s=source;
  for (size_t i=0; i<size; ++i) d[i]=s[i];
  return dest;
}
int strcmp(const char *a, const char *b) {
  while (*a && *a==*b) { ++a; ++b; }
  return (unsigned char)*a-(unsigned char)*b;
}
int test_install(void *base, uintptr_t size, uintptr_t virtual_base) {
  so_module module={base, (void *)virtual_base, size};
  return native_skill_controls_install(&module);
}
'''
    cfile = directory / "probe.c"
    library = directory / ("probe.dll" if os.name == "nt" else "probe.so")
    cfile.write_text(code, encoding="utf-8")
    flags = ["-nostdlib", "-Wl,--entry,0"] if os.name == "nt" else []
    subprocess.run([compiler, "-shared", "-std=c11", "-O2", "-fno-builtin",
                    *flags, str(cfile), "-o", str(library)], check=True,
                   capture_output=True, text=True)
    dll_dir = os.add_dll_directory(str(Path(compiler).parent)) if os.name == "nt" else None
    faults = faulthandler.is_enabled()
    if os.name == "nt" and faults:
        faulthandler.disable()
    lib = ctypes.CDLL(str(library))
    lib._dll_dir = dll_dir
    lib.native_skill_controls_candidate.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
        ctypes.c_uint32, ctypes.c_uint32, ctypes.c_int, ctypes.c_int, ctypes.c_int]
    lib.native_skill_controls_candidate.restype = ctypes.c_uint32
    lib.set_symbol.argtypes = [ctypes.c_uint, ctypes.c_size_t]
    lib.test_install.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_size_t]
    lib.test_install.restype = ctypes.c_int
    lib.native_lab_map_hid_buttons.argtypes = [ctypes.c_uint64]
    lib.native_lab_map_hid_buttons.restype = ctypes.c_uint32
    try:
        yield lib
    finally:
        if os.name == "nt" and faults:
            faulthandler.enable()


def admission_objects(adapter, count=35):
    data = ctypes.create_string_buffer(0x4000)
    inp = ctypes.create_string_buffer(0x60)
    commands = ctypes.create_string_buffer(0x7300)
    vptr = 0x777000
    ctypes.c_size_t.in_dll(adapter, "native_skill_feint_vptr").value = vptr
    struct.pack_into("<Q", data, 0x3cc0, ctypes.addressof(data)+0x770)
    struct.pack_into("<QI", data, 0x770, vptr, 36)
    struct.pack_into("<Q", inp, 0x10, ctypes.addressof(commands))
    struct.pack_into("<I", commands, 0, count)
    return data, inp, commands


def test_owned_unit_admission_is_stateless_for_two_pads_and_rematch(adapter):
    pads = [admission_objects(adapter), admission_objects(adapter)]
    for _ in range(3):
        for data, inp, commands in pads:
            snapshot = data.raw, inp.raw, commands.raw
            assert adapter.native_skill_controls_candidate(data, inp, 10, 0, 1, 0, 1) == 25
            assert snapshot == (data.raw, inp.raw, commands.raw)
    a, b = pads
    struct.pack_into("<Q", b[0], 0x3cc0, ctypes.addressof(a[0])+0x770)
    assert adapter.native_skill_controls_candidate(b[0], b[1], 10, 0, 1, 0, 1) == 0


@pytest.mark.parametrize("previous,buttons,attack,defence,live", [
    (0, 0, 1, 0, 1), (1, 0, 1, 0, 1), (2, 0, 1, 0, 1), (3, 0, 1, 0, 1),
    (10, 1, 1, 0, 1), (10, 2, 1, 0, 1), (10, 4, 1, 0, 1), (10, 8, 1, 0, 1),
    (10, 0, 0, 1, 1), (10, 0, 1, 1, 1), (10, 0, 1, 0, 0),
])
def test_preserves_kicks_face_buttons_defence_and_nonplay_context(
        adapter, previous, buttons, attack, defence, live):
    data, inp, _ = admission_objects(adapter)
    assert adapter.native_skill_controls_candidate(data, inp, previous, buttons,
                                                    attack, defence, live) == 0


@pytest.mark.parametrize("failure", ["uninstalled", "empty", "oversize", "nulltable",
                                   "wrongvptr", "wrongpad", "nullinput", "nulllist"])
def test_missing_or_mismatched_native_contract_leaves_existing_route(adapter, failure):
    data, inp, commands = admission_objects(adapter)
    if failure == "uninstalled":
        ctypes.c_size_t.in_dll(adapter, "native_skill_feint_vptr").value = 0
    elif failure == "empty": struct.pack_into("<I", commands, 0, 0)
    elif failure == "oversize": struct.pack_into("<I", commands, 0, 101)
    elif failure == "nulltable": struct.pack_into("<Q", inp, 0x10, 0)
    elif failure == "wrongvptr": struct.pack_into("<Q", data, 0x770, 123)
    elif failure == "wrongpad": struct.pack_into("<I", data, 0x778, 7)
    elif failure == "nullinput": inp = None
    elif failure == "nulllist": data = None
    assert adapter.native_skill_controls_candidate(data, inp, 10, 0, 1, 0, 1) == 0


class NativeImage:
    def __init__(self, path):
        self.stream = path.open("rb")
        h = self.stream.read(64)
        self.stream.seek(struct.unpack_from("<Q", h, 32)[0])
        size, count = struct.unpack_from("<HH", h, 54)
        self.segments = []
        for _ in range(count):
            kind, _, off, va, _, length, _, _ = struct.unpack("<IIQQQQQQ", self.stream.read(size))
            if kind == 1:
                self.segments.append((va, off, length))

    def read(self, address, size):
        for va, offset, length in self.segments:
            if va <= address and address+size <= va+length:
                self.stream.seek(offset+address-va)
                return self.stream.read(size)
        raise ValueError(f"No file-backed native range: {address:#x}+{size}")


def fnv(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xffffffff
    return value


@pytest.fixture(scope="module")
def native_image():
    path = ROOT / "dist/pes21_nx/libUE4.so"
    if not path.exists():
        pytest.skip("Optional compatible local PES21 runtime required for ARM64 skill oracle")
    image = NativeImage(path)
    assert fnv(image.read(0x66aa938, 1364)) == 0x11c401c5, "Unsupported native fixture"
    try:
        yield image
    finally:
        image.stream.close()


class SkillOracle:
    DATA, STACK, STOP = 0x11000000, 0x12000000, 0x13000000

    def __init__(self, image):
        u = pytest.importorskip("unicorn")
        self.reg = pytest.importorskip("unicorn.arm64_const")
        self.uc = u.Uc(u.UC_ARCH_ARM64, u.UC_MODE_ARM)
        self.image, self.pages, self.stubs = image, set(), {}
        for address, size in [(self.DATA, 0x20000), (self.STACK, 0x10000), (self.STOP, 4096)]:
            self.uc.mem_map(address, size)
            self.pages.update(range(address, address+size, 4096))
        for address, size in [(0x6813ca0, 3752), (0x6815144, 0x1bc0), (0x6818fa0, 32),
            (0x93af8c8, 160), (0x81c4d00, 16), (0x7e2a130, 24), (0x7e61b5c, 4),
            (0x81a9a78, 8), (0x80edc8c, 4)]:
            self.native(address, size)
        self.redirect(0x38e3780, 0x6818fa0)
        self.uc.hook_add(u.UC_HOOK_CODE, self.hook)
        self.uc.hook_add(u.UC_HOOK_MEM_READ_UNMAPPED, self.missing)

    def native(self, address, size):
        for page in range(address & ~4095, (address+size+4095) & ~4095, 4096):
            if page not in self.pages:
                payload = self.image.read(page, 4096)
                assert (len(self.pages)+1)*4096 < 1024*1024
                self.uc.mem_map(page, 4096)
                self.pages.add(page)
                self.uc.mem_write(page, payload)

    def missing(self, uc, access, address, size, value, user):
        try:
            self.native(address, size)
            return True
        except ValueError:
            return False

    def hook(self, uc, address, size, user):
        if address in self.stubs:
            self.stubs[address]()

    def redirect(self, plt, target):
        self.native(plt, 4)
        self.stubs[plt] = lambda: self.uc.reg_write(self.reg.UC_ARM64_REG_PC, target)

    def run(self, address, args=(), floats=()):
        for i, value in enumerate(args): self.uc.reg_write(self.reg.UC_ARM64_REG_X0+i, value)
        for i, value in enumerate(floats):
            self.uc.reg_write(self.reg.UC_ARM64_REG_S0+i,
                              struct.unpack("<I", struct.pack("<f", value))[0])
        self.uc.reg_write(self.reg.UC_ARM64_REG_SP, self.STACK+0xf000)
        self.uc.reg_write(self.reg.UC_ARM64_REG_LR, self.STOP)
        self.uc.emu_start(address, self.STOP, count=100000)
        assert self.uc.reg_read(self.reg.UC_ARM64_REG_PC) == self.STOP, "Native instruction budget"
        return self.uc.reg_read(self.reg.UC_ARM64_REG_W0)

    def recognizes(self, steps, history, mirror=0, angle=0):
        unit, accessor, command, output = [self.DATA+x for x in (0, 0x1000, 0x1100, 0x2000)]
        self.uc.mem_write(unit, bytes(0x800))
        # Newest-first samples; the real native Get() wraps its 100-entry ring.
        for i, sample in enumerate(history):
            self.uc.mem_write(unit+((99-i) % 100)*20, struct.pack("<Iffff", *sample))
        self.uc.mem_write(unit+0x7d0, struct.pack("<I", 99))
        self.uc.mem_write(accessor, struct.pack("<Q", unit))
        self.uc.mem_write(command, struct.pack("<III", 11, 0, len(steps))+b"".join(steps))
        return self.run(0x6813ca0, (accessor, command, output, mirror, 100, 11), (angle, angle))

    def main(self, steps, history, kind=26, auto=None):
        self.recognizes(steps, history)
        unit, inp, table = [self.DATA+x for x in (0x3000, 0x4000, 0x5000)]
        constant, registry, glob = [self.DATA+x for x in (0x7000, 0x9000, 0xa000)]
        support, anime, move, info = [self.DATA+x for x in (0x14000, 0x16000, 0x17000, 0x18000)]
        q = lambda a, v: self.uc.mem_write(a, struct.pack("<Q", v))
        w = lambda a, v: self.uc.mem_write(a, struct.pack("<I", v))
        for address, size in [(0x66aa938, 1364), (0x66aae8c, 32), (0x6826a10, 84),
                             (0x6826e78, 8), (0x67e58e8, 108), (0x68135d0, 64), (0x681d138, 8)]:
            self.native(address, size)
        self.native(0x9584da8, 8)
        self.native(0x95c2b68, 8)
        q(0x9584da8, constant+0x100)
        q(constant+0x100, constant)
        q(0x95c2b68, constant+0x108)
        q(constant+0x108, glob)
        q(glob+0x2bc0, anime)
        q(glob+0x32a0, move)
        q(glob+0x4060, info)
        q(glob+0x590, constant+0x200)
        w(constant+0x244, 2)
        q(glob+0x310, support)
        q(inp, registry)
        q(inp+8, self.DATA+0x1000)
        q(inp+0x10, table)
        w(table, 1)
        record = (struct.pack("<III", kind, 1, len(steps))+b"".join(steps)).ljust(0x124, b"\0")
        self.uc.mem_write(table+4, record)
        self.native(0x38abec0, 4)

        def constants():
            # Only the external constant data provider is mocked. Native command
            # recognition, assist, registry access and unit selection execute.
            self.uc.reg_write(self.reg.UC_ARM64_REG_X0, constant)
            self.uc.reg_write(self.reg.UC_ARM64_REG_PC, self.uc.reg_read(self.reg.UC_ARM64_REG_LR))
        self.stubs[0x38abec0] = constants
        for plt, target in [(0x380ef50, 0x67e58e8), (0x3855570, 0x67e590c),
            (0x38d18e0, 0x67e5930), (0x38ae540, 0x68135d0), (0x3884890, 0x6826e78),
            (0x37f2610, 0x681d138), (0x390c740, 0x6813ca0)]:
            self.redirect(plt, target)
        self.run(0x6826a10, (support+0x6c,))
        assert self.run(0x6826e78, (support+0x6c,)) == 1  # Native default assist.
        if auto is not None:
            self.uc.mem_write(support+0x75, bytes([auto]))
        self.run(0x66aae8c, (unit,))
        for _ in range(8): result = self.run(0x66aa938, (unit, inp, 10))
        return result, struct.unpack("<I", self.uc.mem_read(unit+0x38, 4))[0]


def pad(mask, kind=1, minimum=0, maximum=0):
    return struct.pack("<IBBBBB3xffff", mask, kind, minimum, maximum, 0, 0, 0., 0., 0., .9)


def stick(axis, kind=1, minimum=0, maximum=0, angle=0, low=-180, high=180, threshold=.8):
    return struct.pack("<IBBBBB3xffff", axis, kind, minimum, maximum, 0, 1, angle, low, high, threshold)


NEUTRAL = (0, 0, 0, 0, 0)
HEEL_STEPS = [pad(1 << 21, 4, 0, 24), pad(1 << 21), pad(1 << 9, 8)]
HEEL_HISTORY = [(1 << 21, 0, 0, 0, 0), NEUTRAL, (1 << 21, 0, 0, 0, 0), NEUTRAL]
SEMI_STEPS = [stick(1, maximum=18, low=-30, high=30), stick(0), pad(1 << 9, 8)]
SEMI_HISTORY = [(0, 0, 1, 0, 1), (0, 0, 0, 0, 1), NEUTRAL]
DOUBLE_STEPS = [stick(1, 0, maximum=60, angle=90, low=-25, high=25), stick(0), pad(1 << 9, 8)]
DOUBLE_HISTORY = [(0, 0, 1, 90, 1), (0, 0, 0, 90, 1), (0, 0, 0, 90, 1), NEUTRAL]


@pytest.mark.parametrize("steps,history", [
    ([pad(1 << 20)], [(1 << 20, 0, 0, 0, 0), NEUTRAL]),
    (HEEL_STEPS, HEEL_HISTORY), (SEMI_STEPS, SEMI_HISTORY), (DOUBLE_STEPS, DOUBLE_HISTORY),
    ([stick(1, 0, angle=180, low=-30, high=30), stick(0), pad(1 << 9, 8)],
     [(0, 0, 1, 180, 1), (0, 0, 0, 180, 1), (0, 0, 0, 180, 1), NEUTRAL]),
    ([stick(1, 7, maximum=18, angle=270, low=-30, high=30)],
     [NEUTRAL, (0, 0, 0, 270, 1), NEUTRAL]),
])
def test_native_recognizer_requires_real_button_or_stick_history(native_image, steps, history):
    oracle = SkillOracle(native_image)
    assert oracle.recognizes(steps, history) == 1
    assert oracle.recognizes(steps, [NEUTRAL]*10) == 0
    assert len(oracle.pages)*4096 < 1024*1024


def test_native_recognizer_rejects_wrong_direction_missing_second_click_and_modifier(native_image):
    oracle = SkillOracle(native_image)
    assert oracle.recognizes([stick(1, angle=90, low=-20, high=20)],
                             [(0, 0, 0, 270, 1), NEUTRAL]) == 0
    assert oracle.recognizes(HEEL_STEPS, HEEL_HISTORY[:2]) == 0
    blocked = [(sample[0] | (1 << 9), *sample[1:]) for sample in HEEL_HISTORY]
    assert oracle.recognizes(HEEL_STEPS, blocked) == 0


def test_native_default_assist_dispatches_directional_skill_and_heel_lift(native_image):
    oracle = SkillOracle(native_image)
    assert oracle.main(HEEL_STEPS, HEEL_HISTORY) == (0x5c, 26)
    assert oracle.main(SEMI_STEPS, SEMI_HISTORY, kind=2) == (0x5c, 2)
    assert oracle.main(HEEL_STEPS, [NEUTRAL]*10) == (0, 44)
    assert len(oracle.pages)*4096 < 1024*1024


def test_native_assist_filters_manual_requests_and_l_keeps_its_existing_action(native_image):
    oracle = SkillOracle(native_image)
    assert oracle.main(DOUBLE_STEPS, DOUBLE_HISTORY, kind=17) == (0, 44)
    assert oracle.main(DOUBLE_STEPS, DOUBLE_HISTORY, kind=17, auto=0) == (0x5c, 17)
    held_l = [(sample[0] | (1 << 10), *sample[1:]) for sample in HEEL_HISTORY]
    assert oracle.main(HEEL_STEPS, held_l) == (0, 44)


def test_native_constructor_and_recognizer_match_installer_contract(native_image):
    for address, size, expected in [(0x6691964, 1084, 0x1fa002cb),
        (0x6691da0, 6840, 0xa57f8bea), (0x66aa938, 1364, 0x11c401c5),
        (0x6813ca0, 3752, 0x110ce3ba)]:
        assert fnv(native_image.read(address, size)) == expected
    # Constructor-independent proof of the slot selected by production code.
    oracle = SkillOracle(native_image)
    oracle.native(0x6691964, 1084)
    # The original list constructor calls its work constructor first; stub only
    # that nested construction to exercise the list's actual object table writes.
    capstone = pytest.importorskip("capstone")
    cs = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    for ins in cs.disasm(native_image.read(0x6691964, 1084), 0x6691964):
        if ins.mnemonic == "bl":
            target = int(ins.op_str[1:], 16)
            oracle.native(target, 4)
            oracle.stubs[target] = lambda: oracle.uc.reg_write(oracle.reg.UC_ARM64_REG_PC,
                oracle.uc.reg_read(oracle.reg.UC_ARM64_REG_LR))
    oracle.run(0x6691964, (oracle.DATA,))
    assert struct.unpack("<Q", oracle.uc.mem_read(oracle.DATA+0x3cc0, 8))[0] == oracle.DATA+0x770


def test_installer_requires_native_bodies_and_bounded_optional_symbols(adapter, native_image):
    memory = ctypes.create_string_buffer(0x5000)
    layout = [(0x100, 0, 0), (0x200, 0x6691964, 1084), (0x800, 0x6691da0, 6840),
              (0x2400, 0x66aa938, 1364), (0x3000, 0x6813ca0, 3752),
              (0x4000, 0x66902fc, 180), (0x4100, 0x68135d0, 64),
              (0x4200, 0x6818fa0, 32)]
    for i, (offset, native, size) in enumerate(layout):
        adapter.set_symbol(i, offset)
        if size: ctypes.memmove(ctypes.addressof(memory)+offset, native_image.read(native, size), size)
    struct.pack_into('<Q', memory, 0x158, 0x70002400)
    assert adapter.test_install(memory, len(memory), 0x70000000) == 1
    assert struct.unpack_from('<Q', memory, 0x158)[0] == ctypes.cast(
        adapter.native_skill_feint_main, ctypes.c_void_p).value
    assert adapter.test_install(memory, len(memory), 0x70000000) == 1
    struct.pack_into('<Q', memory, 0x158, 0x12345678)
    assert adapter.test_install(memory, len(memory), 0x70000000) == 0
    assert struct.unpack_from('<Q', memory, 0x158)[0] == 0x12345678
    struct.pack_into('<Q', memory, 0x158, 0x70002400)
    for i, (offset, native, size) in enumerate(layout):
        adapter.set_symbol(i, 0)
        assert adapter.test_install(memory, len(memory), 0x70000000) == 0
        assert ctypes.c_size_t.in_dll(adapter, "native_skill_feint_vptr").value == 0
        adapter.set_symbol(i, offset)
        if size:
            original = memory[offset]
            memory[offset] = bytes([original[0] ^ 1])
            assert adapter.test_install(memory, len(memory), 0x70000000) == 0
            assert struct.unpack_from('<Q', memory, 0x158)[0] == 0x70002400
            memory[offset] = original
    adapter.set_symbol(0, 0x4ff0)
    assert adapter.test_install(memory, len(memory), 0x70000000) == 0
    adapter.set_symbol(0, 0x100)
    assert adapter.test_install(memory, 0x3800, 0x70000000) == 0
    assert adapter.test_install(None, len(memory), 0x70000000) == 0


def test_native_key_configuration_matches_actual_physical_controller_mapper(adapter, native_image):
    oracle = SkillOracle(native_image)
    for address, size in [(0x68065d0, 276), (0x6806c48, 276), (0x6806e9c, 56)]:
        oracle.native(address, size)
    oracle.native(0x9564558, 8)
    oracle.uc.mem_write(0x9564558, struct.pack("<Q", 0x81cd58c))
    oracle.redirect(0x38512d0, 0x6806e9c)
    oracle.run(0x68065d0, (oracle.DATA,))
    # Real native default PadId -> Cobra bit, then real wrapper HID -> Cobra.
    for physical_index, pad_id in [(0, 14), (1, 13), (2, 15), (3, 12),
                                   (4, 10), (5, 8), (6, 20), (7, 11), (8, 9), (9, 21)]:
        cobra_bit = oracle.run(0x6806c48, (oracle.DATA, pad_id))
        assert adapter.native_lab_map_hid_buttons(1 << physical_index) == 1 << cobra_bit
