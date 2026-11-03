"""Native preset ABI boundaries, using the optional legally supplied ELF.

The actual ARM64 GetMatchPlanSettings writes the result; the test checks every
logical byte and sentinels after the production C return type. No game payload
or instruction sequence is included in the public test.
"""
from pathlib import Path
import hashlib
import os
import shutil
import struct as binary
import subprocess

import pytest

from test_gameplan_editor import struct

ROOT = Path(__file__).resolve().parents[1]
NATIVE_SHA = "a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187"


def test_native_settings_return_preserves_canary_and_all_serialized_fields(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required")
    library = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
    if not library.is_file():
        pytest.skip("Optional owned compatible PES21 libUE4.so required")
    ucapi = pytest.importorskip("unicorn")
    regs = pytest.importorskip("unicorn.arm64_const")
    elfapi = pytest.importorskip("elftools.elf.elffile")
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    source = '#include <stdint.h>\n#include <stdio.h>\n#include "gameplan_preset.h"\n'
    source += struct(hooks, "TmpdbMatchPlanSettingsValue")
    source += '\nint main(void){printf("%zu %zu",sizeof(TmpdbMatchPlanSettingsValue),sizeof(((GameplanPreset*)0)->settings));}\n'
    cfile, exe = tmp_path / "native-size.c", tmp_path / "native-size.exe"
    cfile.write_text(source)
    subprocess.run([compiler, "-std=c11", "-I", str(ROOT / "source"), str(cfile),
                    "-o", str(exe)], check=True, capture_output=True, text=True)
    result = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
    storage_size, file_size = map(int, result.stdout.split())
    assert file_size == 52  # No change to existing preset/career save layouts.

    symbols = {}
    requested = {
        "get": "_ZNK5tmpdb9SquadData20GetMatchPlanSettingsEv",
        "set": "_ZN5tmpdb9SquadData20SetMatchPlanSettingsERKNS_17MatchPlanSettingsE",
    }
    with library.open("rb") as stream:
        assert hashlib.file_digest(stream, "sha256").hexdigest() == NATIVE_SHA
        elf = elfapi.ELFFile(stream)
        dyn = elf.get_section_by_name(".dynsym")
        strings = elf.get_section(dyn["sh_link"]).data()
        for offset, info, other, section, address, length in binary.iter_unpack("<IBBHQQ", dyn.data()):
            name = strings[offset:strings.find(b"\0", offset)].decode()
            for key, wanted in requested.items():
                if name == wanted:
                    stream.seek(next(elf.address_offsets(address)))
                    symbols[key] = (address, stream.read(length))
    assert symbols.keys() == requested.keys()
    import faulthandler
    enabled = faulthandler.is_enabled()
    if os.name == "nt" and enabled:
        faulthandler.disable()  # Windows Unicorn JIT uses handled SEH probes.
    try:
        vm = ucapi.Uc(ucapi.UC_ARCH_ARM64, ucapi.UC_MODE_ARM)
        mapped = set()
        for address, raw in symbols.values():
            for page in range(address & ~4095, (address + len(raw) + 4095) & ~4095, 4096):
                if page not in mapped:
                    vm.mem_map(page, 4096)
                    mapped.add(page)
            vm.mem_write(address, raw)
        vm.mem_map(0x100000000, 0x20000)
        squad, output, saved, stop = 0x100001000, 0x100003000, 0x100004000, 0x100000000
        logical = bytes([(i * 7) % 18 for i in range(18)])
        logical += bytes(range(18, 26)) + b"\xff" * 14
        logical += bytes([4, 5, 6, 7, 8, 9, 10, 11, 0xff, 12, 1, 0])
        vm.mem_write(saved, logical)
        vm.reg_write(regs.UC_ARM64_REG_CPACR_EL1, 3 << 20)

        def invoke(name, arg0, arg1=0, out=0):
            vm.reg_write(regs.UC_ARM64_REG_X0, arg0)
            vm.reg_write(regs.UC_ARM64_REG_X1, arg1)
            vm.reg_write(regs.UC_ARM64_REG_X8, out)
            vm.reg_write(regs.UC_ARM64_REG_SP, 0x10001f000)
            vm.reg_write(regs.UC_ARM64_REG_LR, stop)
            vm.emu_start(symbols[name][0], stop, count=10000)
            assert vm.reg_read(regs.UC_ARM64_REG_PC) == stop

        invoke("set", squad, saved)
        vm.mem_write(output, b"\xa5" * 80)
        invoke("get", squad, out=output)
        data = bytes(vm.mem_read(output, 80))
        assert data[:file_size] == logical
        # Explicitly establish the native write past the old 52-byte type.
        assert data[52:56] == b"\0" * 4
        assert data[storage_size:] == b"\xa5" * (80 - storage_size), (
            f"GetMatchPlanSettings overran the {storage_size}-byte wrapper return type")
        assert storage_size == 56
    finally:
        if os.name == "nt" and enabled:
            faulthandler.enable()
