from pathlib import Path
import re
import shutil
import struct
import subprocess

import pytest
from test_com_defence_v130 import native, _run


ROOT = Path(__file__).resolve().parents[1]


def test_story_full_season_and_save_recovery(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    exe = tmp_path / "story.exe"
    files = ("mini_soccer_story.c", "mini_soccer_save.c", "mini_soccer_competition.c",
             "league_tournament.c", "cup_tournament.c")
    subprocess.run([
        compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "source"),
        str(ROOT / "tests/test_mini_soccer_story.c"),
        *(str(ROOT / "source" / name) for name in files),
        "-o", str(exe),
    ], check=True)
    subprocess.run([str(exe)], cwd=tmp_path, check=True, timeout=15)
    assert {path.name for path in (tmp_path / "SaveData").iterdir()} == {
        "footballnx_mini_story_a.bin", "footballnx_mini_story_b.bin",
        "footballnx_mini_competition_a.bin",
    }


def test_own_runtime_substitution_reservation_orders_incoming_before_outgoing(native):
    _, machine, _, registers = native
    add = 0x6809000
    reserved = 0x6808F60
    cpu_side = 0x6800D94
    uc, _ = machine(((add, 56, 0xD368FA6D), (reserved, 16, 0x853C092D),
                     (cpu_side, 100, 0xCA91EDB3)))
    queue, cursor = 0x1000900, 0x1002000
    _run(uc, registers, reserved, queue)
    assert not uc.reg_read(registers.UC_ARM64_REG_X0)
    _run(uc, registers, add, queue, 1, 29, 6)
    assert struct.unpack("<4I", uc.mem_read(queue, 16)) == (1, 1, 6, 29)
    _run(uc, registers, reserved, queue)
    assert uc.reg_read(registers.UC_ARM64_REG_X0) == 1

    # HOME slot has physical pad 0 and is initially a native human owner.
    for slot in range(1, 24):
        uc.mem_write(cursor + slot * 0xA0, b"\x02")
        uc.mem_write(cursor + slot * 0xA0 + 0x0D, b"\x01")
    _run(uc, registers, cpu_side, cursor, 0)
    assert uc.reg_read(registers.UC_ARM64_REG_X0) == 1
    uc.mem_write(cursor + 0x0D, b"\x01")
    uc.mem_write(cursor + 0x10, struct.pack("<i", -1))
    _run(uc, registers, cpu_side, cursor, 0)
    assert not uc.reg_read(registers.UC_ARM64_REG_X0)


def test_native_story_model_body_labels_round_trip(native):
    read, machine, _, registers = native
    get_data, set_data = 0x6D51970, 0x6D51FCC
    uc, mapping = machine(((get_data, 1628, 0x0EDE79EB), (set_data, 5644, 0xC37A9D99)))
    table = 0x8217360
    mapping(table, 432)
    uc.mem_write(table, read(table, 432))
    player, value = 0x1001000, 0x1002000
    original = bytes([0x35]) * 0x120
    uc.mem_write(player, original)
    for label, number in ((46, 183), (47, 77)):
        _run(uc, registers, set_data, player, label, number)
    assert uc.mem_read(player + 2, len(original) - 2) == original[2:]
    for label, number in ((46, 183), (47, 77)):
        _run(uc, registers, get_data, player, label, value)
        assert struct.unpack("<I", uc.mem_read(value, 4))[0] == number


def test_native_story_model_admission_pins_match_owned_runtime(native):
    _, machine, _, _ = native
    source = (ROOT / "source/mini_soccer_story_model.inc").read_text(encoding="utf-8")
    pins = [(int(address, 16), int(size), int(digest, 16))
            for address, size, digest in re.findall(
                r"\{0x([0-9a-f]+)u,(\d+)u,0x([0-9a-f]+)u\}", source)]
    assert pins
    machine(pins)
