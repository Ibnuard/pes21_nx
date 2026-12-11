"""Crowd routing, lifecycle restoration and visual-only referee admission.

Optional ARM64 probes execute small functions from the locally supplied game.
They prove the native setter contract, not Switch audio output or rendered frames.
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
from test_result_flow import build_and_run

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "source/mini_soccer_presentation.inc"


@pytest.fixture(scope="module")
def adapter(tmp_path_factory, request):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for the presentation adapter")
    folder = tmp_path_factory.mktemp("mini-presentation")
    experimental = getattr(request, "param", 1)
    code = f"#define PES_MINI_SOCCER_EXPERIMENT {experimental}\n"
    code += r'''
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define PESNX_MINI_PRESENTATION_HOST_TEST 1
static int active;
int mini_soccer_active(void) { return PES_MINI_SOCCER_EXPERIMENT && active; }
void set_active(int value) { active = value; }
float observed_field_gain;
void mini_soccer_audio_field_gain(float value) { observed_field_gain=value; }
'''
    code += SOURCE.read_text(encoding="utf-8").replace("static ", "")
    code += r'''
/* Avoid loading the MSYS runtime into Windows Python for this pure C probe. */
void *memcpy(void *dst, const void *src, size_t n) {
  unsigned char *d = dst; const unsigned char *s = src;
  for (size_t i=0; i<n; ++i) d[i] = s[i];
  return dst;
}
int strcmp(const char *left, const char *right) {
  for (; *left && *left == *right; ++left, ++right) {}
  return (unsigned char)*left - (unsigned char)*right;
}
int calls, category_result, init_calls, init_result, sequence, category_sequence, init_sequence;
int diagnostic_enabled, diagnostic_calls, last_category_null;
float last_volume;
char last_category[64];
int32_t category(const char *name, float volume) {
  ++calls; last_volume = volume; category_sequence=++sequence;
  last_category_null = !name;
  unsigned i=0;
  for (; name && i<63u && name[i]; ++i) last_category[i]=name[i];
  last_category[i]=0;
  return category_result;
}
int32_t diagnostic(const char *name, float volume) {
  ++diagnostic_calls;
  return mini_presentation_category_filter(name, volume);
}
int32_t test_category_pipeline(const char *name, float volume) {
  return diagnostic_enabled ? diagnostic(name, volume) :
      mini_presentation_category_filter(name, volume);
}
int32_t init_audio(void) { ++init_calls; init_sequence=++sequence; return init_result; }
void reset_probe(void) {
  active=0; calls=0; category_result=0; init_calls=0; init_result=0;
  observed_field_gain=-1.0f;
  diagnostic_enabled=0; diagnostic_calls=0; last_category_null=0;
  last_category[0]=0; last_volume=-1.0f; sequence=0; category_sequence=0; init_sequence=0;
  mini_presentation_chant_preference=1;
  mini_presentation_audio_valid=0;
  mini_presentation_audio_mini=0;
  mini_presentation_saved_field_gain=0;
  mini_presentation_refresh_sound=0;
  mini_presentation_category_native=category;
  mini_presentation_category_volume=test_category_pipeline;
  mini_presentation_match_audio_init_original=init_audio;
}
'''
    cfile = folder / "adapter.c"
    library = folder / ("adapter.dll" if os.name == "nt" else "adapter.so")
    cfile.write_text(code, encoding="utf-8")
    flags = ["-nostdlib", "-Wl,--entry,0"] if os.name == "nt" else []
    subprocess.run([compiler, "-shared", "-std=c11", "-O2", "-fno-builtin",
                    "-I", str(ROOT / "source"),
                    *flags, str(cfile), "-o", str(library)],
                   check=True, capture_output=True, text=True)
    dll_dir = os.add_dll_directory(str(Path(compiler).parent)) if os.name == "nt" else None
    had_fault_handler = faulthandler.is_enabled()
    if os.name == "nt" and had_fault_handler:
        faulthandler.disable()
    lib = ctypes.CDLL(str(library))
    lib._dll_dir = dll_dir
    lib.set_active.argtypes = [ctypes.c_int]
    lib.mini_soccer_presentation_sync.argtypes = [ctypes.c_uint32]
    lib.mini_soccer_presentation_sync.restype = ctypes.c_int
    if experimental:
        lib.mini_presentation_human_set_disp.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    lib.mini_presentation_match_audio_init.restype = ctypes.c_int32
    lib.mini_presentation_category_filter.argtypes = [ctypes.c_char_p, ctypes.c_float]
    lib.mini_presentation_category_filter.restype = ctypes.c_int32
    lib.test_category_pipeline.argtypes = [ctypes.c_char_p, ctypes.c_float]
    lib.test_category_pipeline.restype = ctypes.c_int32
    try:
        yield lib
    finally:
        if os.name == "nt" and had_fault_handler:
            faulthandler.enable()


def scalar(lib, name, kind=ctypes.c_int):
    return kind.in_dll(lib, name)


def test_observe_only_successful_field_gain_without_mutating_native(adapter):
    adapter.reset_probe()
    adapter.set_active(1)
    for volume in (0.0, 0.25, 1.0):
        assert adapter.test_category_pipeline(b"OptVol_On_the_Field", volume) == 0
        assert scalar(adapter, "last_volume", ctypes.c_float).value == volume
        assert scalar(adapter, "observed_field_gain", ctypes.c_float).value == volume
    scalar(adapter, "category_result").value = -1
    assert adapter.test_category_pipeline(b"OptVol_On_the_Field", 0.0) == -1
    assert scalar(adapter, "observed_field_gain", ctypes.c_float).value == 1.0
    scalar(adapter, "category_result").value = 0
    adapter.test_category_pipeline(b"OptVol_Crowd", 0.0)
    assert scalar(adapter, "observed_field_gain", ctypes.c_float).value == 1.0


def last_audio_call(lib):
    return ((ctypes.c_char * 64).in_dll(lib, "last_category").value.decode(),
            scalar(lib, "last_volume", ctypes.c_float).value)


def test_chant_only_writes_crowd_bus_and_deduplicates(adapter):
    adapter.reset_probe()
    # Native ball effects and other buses may already have non-default levels.
    buses = {"OptVol_On_the_Field": 0.7, "OptVol_Stadium_Music": 0.4,
             "OptVol_SA": 0.3, "OptVol_Commentary": 0.9, "OptVol_Crowd": 1.0}
    assert adapter.mini_soccer_presentation_sync(0) == 1
    category, value = last_audio_call(adapter)
    buses[category] = value
    assert buses == {"OptVol_On_the_Field": 0.7, "OptVol_Stadium_Music": 0.4,
                     "OptVol_SA": 0.3, "OptVol_Commentary": 0.9, "OptVol_Crowd": 0.0}
    for _ in range(90):
        assert adapter.mini_soccer_presentation_sync(0) == 1
    assert scalar(adapter, "calls").value == 1


def test_crowd_uses_saved_match_volume_across_mini_entry_and_restore(adapter):
    adapter.reset_probe()
    saved_gain = ctypes.c_float(.35)
    callback = ctypes.CFUNCTYPE(ctypes.c_float)(lambda: saved_gain.value)
    scalar(adapter, "mini_presentation_saved_field_gain", ctypes.c_void_p).value = ctypes.cast(
        callback, ctypes.c_void_p).value
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert last_audio_call(adapter)[1] == pytest.approx(.35)
    saved_gain.value = .6
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert last_audio_call(adapter)[1] == pytest.approx(.6)
    adapter.set_active(1)
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert last_audio_call(adapter) == ("OptVol_Crowd", 0.)
    adapter.set_active(0)
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert last_audio_call(adapter)[1] == pytest.approx(.6)
    saved_gain.value = 0.
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert last_audio_call(adapter) == ("OptVol_Crowd", 0.)
    adapter.reset_probe()


@pytest.mark.parametrize("preference", [0, 1])
def test_mini_mutes_and_restores_ordinary_preference(adapter, preference):
    adapter.reset_probe()
    assert adapter.mini_soccer_presentation_sync(preference) == 1
    adapter.set_active(1)
    assert adapter.mini_soccer_presentation_sync(preference) == 1
    assert last_audio_call(adapter) == ("OptVol_Crowd", 0.0)
    # A new native match reapplies the policy even when its target is unchanged.
    calls = scalar(adapter, "calls").value
    scalar(adapter, "init_result").value = -1
    assert adapter.mini_presentation_match_audio_init() == -1
    assert scalar(adapter, "init_calls").value == 1
    assert scalar(adapter, "calls").value == calls + 1
    assert scalar(adapter, "category_sequence").value > scalar(adapter, "init_sequence").value
    assert last_audio_call(adapter) == ("OptVol_Crowd", 0.0)
    adapter.set_active(0)
    assert adapter.mini_soccer_presentation_sync(preference) == 1
    assert last_audio_call(adapter) == ("OptVol_Crowd", float(preference))


@pytest.mark.parametrize("adapter", [0], indirect=True)
def test_ordinary_build_keeps_audio_fix_without_referee_hook(adapter):
    adapter.reset_probe()
    adapter.set_active(1)  # The ordinary build cannot enter experimental mode.
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert last_audio_call(adapter) == ("OptVol_Crowd", 1.0)
    assert adapter.mini_soccer_presentation_sync(0) == 1
    assert last_audio_call(adapter) == ("OptVol_Crowd", 0.0)
    with pytest.raises(AttributeError):
        getattr(adapter, "mini_presentation_human_set_disp")


def test_audio_not_initialized_does_not_cache_false_success(adapter):
    adapter.reset_probe()
    adapter.set_active(1)
    scalar(adapter, "category_result").value = -1
    assert adapter.mini_soccer_presentation_sync(1) == 0
    assert scalar(adapter, "mini_presentation_audio_valid", ctypes.c_uint32).value == 0
    scalar(adapter, "category_result").value = 0
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert scalar(adapter, "calls").value == 2
    assert last_audio_call(adapter) == ("OptVol_Crowd", 0.0)


@pytest.mark.parametrize("active", [0, 1])
@pytest.mark.parametrize("diagnostic", [0, 1])
def test_category_filter_is_exact_and_composes_with_diagnostics(adapter, active, diagnostic):
    adapter.reset_probe()
    adapter.set_active(active)
    scalar(adapter, "diagnostic_enabled").value = diagnostic
    scalar(adapter, "category_result").value = -17
    categories = ["OptVol_Crowd", "OptVol_On_the_Field", "OptVol_Stadium_Music",
                  "OptVol_SA", "OptVol_Commentary", "OptVol_CrowdExtra",
                  "optvol_crowd", ""]
    for name in categories:
        assert adapter.test_category_pipeline(name.encode(), 0.375) == -17
        assert last_audio_call(adapter) == (name, 0.0 if active and name == "OptVol_Crowd" else 0.375)
    # A null name belongs to the native validator; don't dereference or replace it.
    assert adapter.test_category_pipeline(None, 0.375) == -17
    assert scalar(adapter, "last_category_null").value == 1
    assert scalar(adapter, "calls").value == len(categories) + 1
    assert scalar(adapter, "diagnostic_calls").value == diagnostic * (len(categories) + 1)


def test_equal_target_mode_transition_reasserts_ordinary_preference(adapter):
    adapter.reset_probe()
    assert adapter.mini_soccer_presentation_sync(0) == 1
    # An ordinary native setting reload can change the actual bus independently.
    assert adapter.test_category_pipeline(b"OptVol_Crowd", 0.75) == 0
    adapter.set_active(1)
    assert adapter.mini_soccer_presentation_sync(0) == 1
    assert last_audio_call(adapter) == ("OptVol_Crowd", 0.0)
    assert scalar(adapter, "calls").value == 3
    adapter.set_active(0)
    assert adapter.mini_soccer_presentation_sync(0) == 1
    assert scalar(adapter, "calls").value == 4


@pytest.mark.parametrize("experimental", [0, 1])
def test_install_preflights_every_guard_and_recognizes_only_owned_hook(experimental):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for guarded installation probe")
    source = SOURCE.read_text(encoding="utf-8")
    code = f"#define PES_MINI_SOCCER_EXPERIMENT {experimental}\n"
    code += r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef struct { uintptr_t load_base, load_virtbase, load_size; } so_module;
static int32_t (*mini_presentation_category_volume)(const char *,float);
static int32_t (*mini_presentation_category_native)(const char *,float);
static int32_t (*mini_presentation_match_audio_init_original)(void);
static int32_t mini_presentation_category_filter(const char *s,float f) { return 0; }
static int32_t mini_presentation_match_audio_init(void) { return 0; }
static void mini_presentation_human_set_disp(void *p,uint32_t n) {}
static unsigned guards, failure, writes, notes;
static uintptr_t destinations[3], writers[3];
static uintptr_t mini_presentation_guard_symbol(so_module *m,const char *s,
                                                uint32_t n,uint32_t h) {
  ++guards;
  return guards == failure ? 0 : m->load_virtbase + 0x20u*guards;
}
static int mini_presentation_guard_bytes(so_module *m,uintptr_t o,
                                          uint32_t n,uint32_t h) {
  return ++guards != failure;
}
static void hook_arm64(uintptr_t address,uintptr_t destination) {
  assert(writes < 3u);
  writers[writes]=address; destinations[writes++]=destination;
}
static void scene_runtime_note(const char *name,const char *message) { ++notes; }
'''
    code += function(source, "mini_presentation_category_hook_owned") + "\n"
    code += function(source, "mini_soccer_presentation_install") + "\n"
    code += r'''
/* Reserve address space for the real RVA; only its final page is touched. */
static unsigned char module_bytes[0x37e3c20u];
int main(void) {
  so_module m={(uintptr_t)module_bytes,0x10000000u,sizeof(module_bytes)};
  const unsigned needed = PES_MINI_SOCCER_EXPERIMENT ? 8u : 6u;
  for (failure=1; failure<=needed; ++failure) {
    guards=0; writes=0; notes=0;
    assert(!mini_soccer_presentation_install(&m));
    assert(writes==0 && notes==0);
  }
  failure=0; guards=0; writes=0; notes=0;
  assert(mini_soccer_presentation_install(&m));
  assert(guards==needed && writes==(PES_MINI_SOCCER_EXPERIMENT ? 3u : 2u));
  assert(notes==1);
  assert(writers[0]==m.load_base+0x37e3c10u);
  assert(destinations[0]==(uintptr_t)mini_presentation_category_filter);
  assert(writers[1]==m.load_base+0x38c4670u);
  assert(destinations[1]==(uintptr_t)mini_presentation_match_audio_init);
#if PES_MINI_SOCCER_EXPERIMENT
  assert(destinations[2]==(uintptr_t)mini_presentation_human_set_disp);
#endif
  assert(!mini_presentation_category_hook_owned(NULL));
  assert(!mini_presentation_category_hook_owned(&m));
  unsigned char *entry=module_bytes+0x37e3c10u;
  const uint32_t words[2]={0x58000051u,0xd61f0220u};
  uintptr_t target=(uintptr_t)mini_presentation_category_filter;
  memcpy(entry,words,sizeof(words)); memcpy(entry+8,&target,sizeof(target));
  assert(mini_presentation_category_hook_owned(&m));
  --m.load_size;
  assert(!mini_presentation_category_hook_owned(&m));
  m.load_size=0x37e3c0fu;
  assert(!mini_presentation_category_hook_owned(&m));
  m.load_size=sizeof(module_bytes);
  for (unsigned i=0; i<16; ++i) {
    entry[i]^=1;
    assert(!mini_presentation_category_hook_owned(&m));
    entry[i]^=1;
  }
  m.load_base=0;
  assert(!mini_presentation_category_hook_owned(&m));
  writes=0; assert(!mini_soccer_presentation_install(&m)); assert(writes==0);
  return 0;
}
'''
    build_and_run(compiler, code)


@pytest.fixture(scope="module")
def native():
    path = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not path.is_file():
        pytest.skip("Optional legally supplied compatible PES21 libUE4.so required")
    unicorn = pytest.importorskip("unicorn")
    regs = pytest.importorskip("unicorn.arm64_const")
    stream = path.open("rb")
    header = stream.read(64)
    if header[:6] != b"\x7fELF\x02\x01":
        stream.close()
        pytest.skip("The optional fixture must be the compatible ARM64 ELF")
    stream.seek(struct.unpack_from("<Q", header, 32)[0])
    entry_size, count = struct.unpack_from("<HH", header, 54)
    segments = []
    for _ in range(count):
        kind, flags, offset, address, _, size, memory_size, align = struct.unpack(
            "<IIQQQQQQ", stream.read(entry_size))
        if kind == 1:
            segments.append((address, offset, size))

    class Probe:
        OPTION = 0x6D00730
        DISPLAY = 0x7B23F04
        CATEGORY = 0x37E3C10
        BASE = 0x70000000
        RENDER = BASE + 0x400

        def __init__(self):
            self.uc = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)
            self.pages = set()
            self.audio = []
            self.category_sink = None
            self.visibility = []
            self.map_data(self.BASE, bytes(0x10000))
            for address, size in [(self.OPTION, 160), (self.DISPLAY, 36),
                                  (0x820F000, 0x1000), (0x9437E98, 56),
                                  (self.CATEGORY, 4)]:
                self.map_data(address, self.read(address, size))
            self.map_data(0x9597CB8, struct.pack("<Q", self.BASE + 0x100))
            self.uc.mem_write(self.BASE + 0x100, b"\x01")
            self.uc.hook_add(unicorn.UC_HOOK_CODE, self.hook)

        def read(self, address, size):
            for start, offset, length in segments:
                if start <= address and address + size <= start + length:
                    stream.seek(offset + address - start)
                    return stream.read(size)
            raise AssertionError(f"Native range unavailable: {address:#x}+{size:#x}")

        def map_data(self, address, data):
            for page in range(address & ~4095, (address + len(data) + 4095) & ~4095, 4096):
                if page not in self.pages:
                    self.uc.mem_map(page, 4096)
                    self.pages.add(page)
            self.uc.mem_write(address, data)

        def hook(self, uc, address, size, _):
            if address == self.BASE:
                uc.emu_stop()
            elif address == self.CATEGORY:
                name = bytes(uc.mem_read(uc.reg_read(regs.UC_ARM64_REG_X0), 64)).split(b"\0")[0]
                volume = struct.unpack("<f", struct.pack("<I", uc.reg_read(regs.UC_ARM64_REG_S0)))[0]
                self.audio.append((name.decode(), volume))
                result = self.category_sink(name, volume) if self.category_sink else 0
                uc.reg_write(regs.UC_ARM64_REG_X0, result & 0xFFFFFFFF)
                uc.reg_write(regs.UC_ARM64_REG_PC, uc.reg_read(regs.UC_ARM64_REG_LR))
            elif address == self.RENDER:
                self.visibility.append(uc.reg_read(regs.UC_ARM64_REG_W1))
                uc.reg_write(regs.UC_ARM64_REG_PC, uc.reg_read(regs.UC_ARM64_REG_LR))

        def run(self, address, x0, x1=0):
            self.uc.reg_write(regs.UC_ARM64_REG_X0, x0)
            self.uc.reg_write(regs.UC_ARM64_REG_X1, x1)
            self.uc.reg_write(regs.UC_ARM64_REG_SP, self.BASE + 0xF000)
            self.uc.reg_write(regs.UC_ARM64_REG_LR, self.BASE)
            self.uc.emu_start(address, self.BASE, count=1000)

        def option(self, kind, value, category_sink=None):
            self.audio.clear()
            self.category_sink = category_sink
            try:
                self.uc.reg_write(regs.UC_ARM64_REG_S0, struct.unpack("<I", struct.pack("<f", value))[0])
                self.run(self.OPTION, kind)
            finally:
                self.category_sink = None
            return list(self.audio)

        def display(self, kind, requested, renderer):
            self.visibility.clear()
            data = bytearray([0xA5] * 0x448)
            struct.pack_into("<I", data, 8, kind)
            struct.pack_into("<Q", data, 0x440, self.BASE + 0x200 if renderer else 0)
            self.uc.mem_write(self.BASE + 0x1000, bytes(data))
            self.uc.mem_write(self.BASE + 0x200, struct.pack("<Q", self.BASE + 0x300))
            self.uc.mem_write(self.BASE + 0x318, struct.pack("<Q", self.RENDER))
            self.run(self.DISPLAY, self.BASE + 0x1000, requested)
            return bytes(self.uc.mem_read(self.BASE + 0x1000, 0x440)), list(self.visibility)

    had_fault_handler = faulthandler.is_enabled()
    if os.name == "nt" and had_fault_handler:
        faulthandler.disable()
    try:
        yield Probe()
    finally:
        stream.close()
        if os.name == "nt" and had_fault_handler:
            faulthandler.enable()


def fnv(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


def test_native_guarded_contracts(native):
    # No symbol-cache or extracted-tree dependency, only bounded ELF reads.
    for address, size, expected in [
        (0x6D00598, 28, 0x60EBA5FF), (0x6D032D8, 96, 0x39280B2A),
        (0x77E4730, 4, 0x3CB7FF56), (0x77EF018, 68, 0x108DF295),
        (0x37E3C10, 16, 0xD630E64A),
        (0x38C4670, 16, 0xE793EF43), (0x7B23F04, 36, 0x2DC69DD8),
        (0x7B22ABC, 412, 0xE7A4B349), (0x6D00730, 160, 0xE19DF6E5),
    ]:
        assert fnv(native.read(address, size)) == expected


def test_native_option_three_also_mutes_ball_effects(native):
    assert native.option(3, 0.0) == [
        ("OptVol_Crowd", 0.0), ("OptVol_Stadium_Music", 0.0),
        ("OptVol_SA", 0.0), ("OptVol_On_the_Field", 0.0),
    ]
    assert native.option(2, 0.5) == [("OptVol_Commentary", 0.5)]
    assert native.option(6, 1.0) == [("OptVol_On_the_Field", 1.0)]


@pytest.mark.parametrize("diagnostic", [0, 1])
def test_late_native_option_reload_mutes_only_mini_crowd(adapter, native, diagnostic):
    adapter.reset_probe()
    scalar(adapter, "diagnostic_enabled").value = diagnostic
    adapter.set_active(1)
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert adapter.mini_presentation_match_audio_init() == 0
    actual = []

    def sink(name, volume):
        result = adapter.test_category_pipeline(name, volume)
        actual.append(last_audio_call(adapter))
        return result

    # Run the original ARM64 option setter after our Init/sync cache is valid.
    # Native supplies four nonzero levels; only the exact crowd bus is clamped.
    requested = native.option(3, 0.75, sink)
    assert requested == [(name, 0.75) for name in
                         ["OptVol_Crowd", "OptVol_Stadium_Music", "OptVol_SA", "OptVol_On_the_Field"]]
    assert actual == [("OptVol_Crowd", 0.0), ("OptVol_Stadium_Music", 0.75),
                      ("OptVol_SA", 0.75), ("OptVol_On_the_Field", 0.75)]
    assert scalar(adapter, "calls").value == 6
    assert scalar(adapter, "diagnostic_calls").value == diagnostic * 6

    adapter.set_active(0)
    assert adapter.mini_soccer_presentation_sync(1) == 1
    assert last_audio_call(adapter) == ("OptVol_Crowd", 1.0)
    actual.clear()
    native.option(3, 0.375, sink)
    assert actual == [(name, 0.375) for name, _ in requested]
    assert scalar(adapter, "calls").value == 11
    assert scalar(adapter, "diagnostic_calls").value == diagnostic * 11


def display_adapter(adapter, kind, requested, renderer):
    data = ctypes.create_string_buffer(bytes([0xA5] * 0x448), 0x448)
    ctypes.c_uint32.from_buffer(data, 8).value = kind
    seen = []
    callback_type = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint32)
    callback = callback_type(lambda obj, visible: seen.append(visible))
    vtable = (ctypes.c_void_p * 4)(None, None, None, ctypes.cast(callback, ctypes.c_void_p))
    model = ctypes.c_void_p(ctypes.addressof(vtable))
    ctypes.c_void_p.from_buffer(data, 0x440).value = ctypes.addressof(model) if renderer else None
    adapter.mini_presentation_human_set_disp(data, requested)
    return data.raw[:0x440], seen


@pytest.mark.parametrize("kind,requested,renderer", [
    (0, 1, True), (0, 0, True), (2, 1, True), (2, 0, False),
    (3, 3, True), (2, 2, True), (1, 255, False),
])
def test_ordinary_display_matches_native_exactly(adapter, native, kind, requested, renderer):
    adapter.reset_probe()
    assert display_adapter(adapter, kind, requested, renderer) == native.display(kind, requested, renderer)


@pytest.mark.parametrize("kind", [0, 1, 2, 3, 4])
def test_mini_hides_only_referee_and_only_changes_visibility(adapter, kind):
    adapter.reset_probe()
    adapter.set_active(1)
    body, seen = display_adapter(adapter, kind, 1, True)
    expected = bytearray([0xA5] * 0x440)
    struct.pack_into("<I", expected, 8, kind)
    expected[0x56] = 0 if kind == 2 else 1
    assert body == expected
    assert seen == [expected[0x56]]
