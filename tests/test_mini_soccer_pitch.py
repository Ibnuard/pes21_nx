"""Compact geometry lifecycle plus optional bounded native ARM64 probes.

No proprietary payload is checked in. These probes establish native boundary,
restart and affine-collision behaviour; they do not replace Switch visual QA.
"""
from pathlib import Path
import ctypes
import faulthandler
import hashlib
import mmap
import os
import re
import shutil
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
NATIVE_SHA = "a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187"


@pytest.fixture(scope="module")
def policy(tmp_path_factory):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required")
    folder = tmp_path_factory.mktemp("mini-pitch")
    exe = folder / "pitch.exe"
    source = ROOT / "tests/test_mini_soccer_pitch.c"
    subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    source.as_posix(), "-o", exe.as_posix(), "-lm"], check=True)
    subprocess.run([str(exe)], check=True, capture_output=True, timeout=15)
    library = folder / ("policy.dll" if os.name == "nt" else "policy.so")
    bridge = folder / "policy.c"
    bridge.write_text('#include "mini_soccer_geometry.h"\n'
                      'void policy_field(float *p){mini_soccer_scale_field(p);}\n'
                      'void policy_matrix(float *p){mini_soccer_scale_collision(p);}\n', encoding="utf-8")
    bare_dll = ["-nostdlib", "-Wl,--entry,0"] if os.name == "nt" else []
    subprocess.run([compiler, "-shared", "-std=c11", "-O2", *bare_dll, "-I", (ROOT / "source").as_posix(),
                    bridge.as_posix(), "-o", library.as_posix()],
                   check=True)
    directory = os.add_dll_directory(str(Path(compiler).parent)) if os.name == "nt" else None
    was_enabled = faulthandler.is_enabled()
    if os.name == "nt" and was_enabled:
        faulthandler.disable()
    dll = ctypes.CDLL(str(library))
    dll._directory = directory
    dll.policy_field.argtypes = [ctypes.POINTER(ctypes.c_float)]
    dll.policy_matrix.argtypes = [ctypes.POINTER(ctypes.c_float)]
    try:
        yield dll
    finally:
        if os.name == "nt" and was_enabled:
            faulthandler.enable()


def test_geometry_adapter_lifecycle(policy):
    # The fixture runs the real adapter with registry, collision and actor mocks:
    # repeat load, ordinary-mode restoration, net maps, missing and tilted meshes.
    assert policy


def test_geometry_installer_abi_and_net_vtable_match_native(native):
    # Every hash must match the owned runtime, including call-through PLTs and
    # the relocated virtual entries. A wrong guard makes the whole mode unusable.
    from elftools.elf.elffile import ELFFile
    path = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    source = (ROOT / "source/mini_soccer_pitch_install.inc").read_text()
    named = re.findall(r'"([^"]+)",\s*(\d+)u,\s*(0x[0-9a-f]+)u', source)
    direct = re.findall(r'mini_pitch_guard_bytes\(module,\s*(0x[0-9a-f]+)u,\s*(\d+)u,\s*(0x[0-9a-f]+)u', source)
    wanted = {name.encode() for name, _, _ in named} | {b"_ZTV9UEGoalNet"}
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        dynsym = elf.get_section_by_name(".dynsym")
        strings = elf.get_section(dynsym["sh_link"])
        relocations = elf.get_section_by_name(".rela.dyn")
        segments = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD"]
        # Do not materialize this large runtime's entire symbol dictionary.
        # Keep only the adapter's symbols and read relocation entries in place.
        with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as image:
            symbols = {}
            for offset in range(dynsym["sh_offset"], dynsym["sh_offset"] + dynsym["sh_size"], dynsym["sh_entsize"]):
                name_offset = strings["sh_offset"] + struct.unpack_from("<I", image, offset)[0]
                name = image[name_offset:image.find(b"\0", name_offset)]
                if name in wanted:
                    symbols[name.decode()] = struct.unpack_from("<Q", image, offset+8)[0]

            def check(address, size, expected):
                size = int(size)
                segment = next(s for s in segments if s["p_vaddr"] <= address and
                               address + size <= s["p_vaddr"] + s["p_filesz"])
                offset = segment["p_offset"] + address - segment["p_vaddr"]
                value = 2166136261
                for byte in image[offset:offset+size]:
                    value = ((value ^ byte) * 16777619) & 0xffffffff
                assert value == int(expected, 16), hex(address)

            assert len(named) >= 25 and len(direct) == 12
            for name, size, expected in named:
                check(symbols[name], size, expected)
            for address, size, expected in direct:
                check(int(address, 16), size, expected)
            table = symbols["_ZTV9UEGoalNet"]
            expected = {symbols["_ZN9UEGoalNet12SetNetVertexEfffff"],
                        symbols["_ZN9UEGoalNet13SetRopeVertexEfffff"]}
            entries = set()
            for offset in range(relocations["sh_offset"], relocations["sh_offset"] + relocations["sh_size"], relocations["sh_entsize"]):
                address, info, addend = struct.unpack_from("<QQq", image, offset)
                if table + 16 <= address < table + 15 * 8:
                    symbol_offset = dynsym["sh_offset"] + (info >> 32) * dynsym["sh_entsize"]
                    entries.add(struct.unpack_from("<Q", image, symbol_offset+8)[0] + addend)
            assert expected <= entries


@pytest.fixture(scope="module")
def native():
    path = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not path.is_file():
        pytest.skip("Optional legally supplied compatible PES21 libUE4.so required")
    elfapi = pytest.importorskip("elftools.elf.elffile")
    uc = pytest.importorskip("unicorn")
    regs = pytest.importorskip("unicorn.arm64_const")
    stream = path.open("rb")
    assert hashlib.file_digest(stream, "sha256").hexdigest() == NATIVE_SHA
    stream.seek(0)
    elf = elfapi.ELFFile(stream)
    segments = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD"]
    was_enabled = faulthandler.is_enabled()
    if os.name == "nt" and was_enabled:
        faulthandler.disable()  # Unicorn JIT uses handled SEH on Windows.
    vm = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
    mapped = set()

    def page(address):
        base = address & ~4095
        if base in mapped:
            return True
        segment = next((s for s in segments if s["p_vaddr"] <= base < s["p_vaddr"] + s["p_filesz"]), None)
        if segment is None:
            return False
        vm.mem_map(base, 4096)
        stream.seek(segment["p_offset"] + base - segment["p_vaddr"])
        vm.mem_write(base, stream.read(min(4096, segment["p_vaddr"] + segment["p_filesz"] - base)))
        mapped.add(base)
        return True

    vm.hook_add(uc.UC_HOOK_MEM_READ_UNMAPPED | uc.UC_HOOK_MEM_FETCH_UNMAPPED,
                lambda engine, access, address, size, value, data: page(address))
    memory = 0x100000000
    vm.mem_map(memory, 0x20000)
    vm.reg_write(regs.UC_ARM64_REG_CPACR_EL1, 3 << 20)

    def run(address, *args, floats=()):
        for index, value in enumerate(args):
            vm.reg_write(getattr(regs, f"UC_ARM64_REG_X{index}"), value)
        for index, value in enumerate(floats):
            vm.reg_write(getattr(regs, f"UC_ARM64_REG_S{index}"), struct.unpack("<I", struct.pack("<f", value))[0])
        vm.reg_write(regs.UC_ARM64_REG_SP, memory + 0x1f000)
        vm.reg_write(regs.UC_ARM64_REG_LR, memory)
        vm.emu_start(address, memory, count=20000)
        return vm.reg_read(regs.UC_ARM64_REG_X0)

    def floats(address, count):
        return struct.unpack(f"<{count}f", vm.mem_read(address, count * 4))

    try:
        yield vm, regs, run, floats, memory + 0x1000
    finally:
        stream.close()
        if os.name == "nt" and was_enabled:
            faulthandler.enable()


def test_native_goal_plane_and_touchlines_follow_length_reduction(native, policy):
    vm, regs, run, read_floats, base = native
    run(0x6802264, base)  # native FieldInfo constructor
    full = read_floats(base, 18)
    half = (ctypes.c_float * 18)(*full)
    policy.policy_field(half)
    vm.mem_write(base, bytes(half))
    assert half[0] == pytest.approx(full[0] * .5**.5 * .75)
    assert half[1] == pytest.approx(full[1] * .5**.5)
    assert half[0] * half[1] / (full[0] * full[1]) == pytest.approx(.375, rel=1e-6)
    assert half[2] == pytest.approx(full[2] * .5**.5)  # v127 goal width unchanged.
    assert half[3] == full[3]  # Goal height remains native.
    current, previous, crossing = base + 0x100, base + 0x120, base + 0x140

    def goal(y, z, sign=1):
        vm.mem_write(current, struct.pack("<3f", sign * (half[0] + .3), y, z))
        vm.mem_write(previous, struct.pack("<3f", sign * (half[0] - .3), y, z))
        vm.mem_write(crossing, struct.pack("<3f", sign * half[0], y, z))
        return run(0x68309E0, current, previous, crossing, base) & 1

    for sign in (-1, 1):
        assert goal(1, half[2] - .1, sign) == 1
        assert goal(1, half[2] + .3, sign) == 0
        assert goal(half[3] + .3, 0, sign) == 0
    vm.mem_write(current, struct.pack("<3f", 70, 3, -70))
    run(0x68326D4, base, current, floats=(0, 0))
    assert read_floats(current, 3) == pytest.approx((half[0], 3, -half[1]))
    vm.mem_write(base, struct.pack("<18f", *full))
    assert goal(1, 0) == 0  # Same crossing is not a goal on the ordinary pitch.


def test_native_restarts_use_the_resized_field(native, policy):
    vm, regs, run, read_floats, base = native
    run(0x6802264, base)
    field = (ctypes.c_float * 18)(*read_floats(base, 18))
    policy.policy_field(field)
    vm.mem_write(base, bytes(field))

    def restart(kind, phase=1, side=0):
        run(0x628E4B0, kind, base, phase, side)
        return tuple(struct.unpack("<f", struct.pack("<I", vm.reg_read(getattr(regs, f"UC_ARM64_REG_S{i}"))))[0] for i in range(3))

    assert restart(1) == (0, 0, 0)
    penalty = restart(6)
    assert abs(penalty[0]) == pytest.approx(field[8]) and penalty[1:] == (0, 0)
    goal_kick = restart(3)
    assert abs(goal_kick[0]) == pytest.approx(field[4])
    assert abs(goal_kick[2]) < field[1]
    corner = restart(4)
    assert abs(abs(corner[0]) - field[0]) < .5
    assert abs(abs(corner[2]) - field[1]) < .5
    assert restart(6, side=1)[0] == pytest.approx(-penalty[0])


def test_native_collision_matrix_supports_horizontal_scale(native, policy):
    vm, regs, run, read_floats, base = native
    # A post primitive at native goal X and width Z. Its full world matrix is
    # handled by the actual FOX routine, including the true inverse matrix.
    matrix = (ctypes.c_float * 16)(1,0,0,0, 0,1,0,0, 0,0,1,0, 52.56,0,3.66,1)
    policy.policy_matrix(matrix)
    assert matrix[0] == pytest.approx(.5**.5 * .75)
    assert matrix[10] == pytest.approx(.5**.5)
    vm.mem_write(base, bytes(0x80))
    vm.mem_write(base + 0x20, bytes(matrix))
    vm.mem_write(base + 0x10, struct.pack("<3f", 0, 2.44, 0))
    centre, extent, world, inverse = base + 0x100, base + 0x120, base + 0x140, base + 0x180
    run(0x76A1E04, base, centre, extent, world, inverse)
    assert read_floats(centre, 3) == pytest.approx((matrix[12], 2.44, matrix[14]), rel=1e-6)
    inv = read_floats(inverse, 16)
    assert inv[0] == pytest.approx(1 / matrix[0], rel=1e-5)
    assert inv[5] == pytest.approx(1, rel=1e-5)
    assert inv[10] == pytest.approx(1 / matrix[10], rel=1e-5)
    # World post centre maps back to its local origin under the native inverse.
    local = tuple(inv[row] * matrix[12] + inv[4 + row] * matrix[13] +
                  inv[8 + row] * matrix[14] + inv[12 + row] for row in range(3))
    assert local == pytest.approx((0, 0, 0), abs=2e-5)


def test_native_net_export_proves_ue_length_axis_and_metres_to_cm(native):
    vm, regs, run, read_floats, base = native
    draw_net, vertex_data, ue_net, table = base, base+0x200, base+0x400, base+0x600
    container, ue_data, emitted, uv = base+0x800, base+0xa00, base+0xc00, base+0xd00
    vm.mem_write(draw_net+0x28, struct.pack("<Q", ue_net))
    vm.mem_write(container+8, struct.pack("<Q", vertex_data))
    vm.mem_write(ue_net, struct.pack("<QQ", table, ue_data))
    vm.mem_write(table+0x40, struct.pack("<Q", 0x3f0a75c))
    vm.mem_write(vertex_data, struct.pack("<6f", 52.56, 2.44, 3.66, 0, .25, .75))
    vm.reg_write(regs.UC_ARM64_REG_X19, draw_net)
    vm.reg_write(regs.UC_ARM64_REG_X20, container)
    # Execute the real native net-export slice, including its units constant.
    # Stop at the virtual call: its float arguments must be UE(X,Z,Y)*100.
    vm.emu_start(0x7b1e4b4, 0x7b1e4f0, count=30)
    args = tuple(struct.unpack("<f", struct.pack("<I", vm.reg_read(getattr(regs, f"UC_ARM64_REG_S{i}"))))[0]
                 for i in range(5))
    assert args == pytest.approx((5256, 366, 244, .25, .75), abs=.001)
    vm.mem_write(ue_data+0x10, struct.pack("<Qii", emitted, 0, 1))
    vm.mem_write(ue_data+0x30, struct.pack("<Qii", uv, 0, 1))
    vm.mem_write(ue_data+0x120, struct.pack("<I", 0))
    run(0x3f0a75c, ue_net, floats=args)
    assert read_floats(emitted, 3) == pytest.approx((5256, 366, 244), abs=.001)
    assert read_floats(uv, 2) == (.25, .75)
