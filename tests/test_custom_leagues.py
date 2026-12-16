"""Round-trip the Windows export into the C catalogue and match carrier planner."""
from pathlib import Path
import re
import shutil
import struct
import subprocess
import unittest

import pytest

ROOT = Path(__file__).resolve().parents[1]


def test_custom_pair_and_native_kit_records(tmp_path, monkeypatch):
    cc = shutil.which("gcc")
    if not cc:
        pytest.skip("Host GCC required")
    monkeypatch.syspath_prepend(str(ROOT / "tools"))
    from cyol_pack import demo_project, export_pack, import_avatar_data
    from PIL import Image

    pack = tmp_path / "CustomLeagues.fnx"
    export_pack(demo_project(), pack)
    first_photo = tmp_path / "first.png"
    second_photo = tmp_path / "second.webp"
    Image.new("RGBA", (120, 80), (20, 40, 60, 255)).save(first_photo)
    Image.new("RGB", (90, 140), (160, 120, 80)).save(second_photo, lossless=True)
    project = demo_project()
    home, away = project["leagues"][0]["teams"]
    home["players"][0]["avatar"] = import_avatar_data(first_photo)
    away["players"][0]["avatar"] = import_avatar_data(second_photo)
    export_pack(project, tmp_path / "WithAvatars.fnx")
    source = tmp_path / "check.c"
    source.write_text(r'''
#include <assert.h>
#include <string.h>
#include "custom_leagues.h"

int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "avatar")) {
    assert(cyol_load(argv[1]) == -1);
    assert(cyol_league_count() == 0 && cyol_team_count() == 0);
    return 0;
  }
  assert(cyol_load("missing.fnx") == 0);
  assert(cyol_load(argc > 1 ? "WithAvatars.fnx" : "CustomLeagues.fnx") == 1);
  assert(cyol_league_count() == 1 && cyol_team_count() == 2);
  const CyolLeague *league = cyol_league(0);
  assert(!strcmp(league->name, "NUSANTARA LEAGUE") && league->count == 2);
  const CyolTeam *home = cyol_team(league->teams[0]), *away = cyol_team(league->teams[1]);
  assert(!strcmp(home->code, "GRD") && !strcmp(away->code, "SMD"));
  assert(!strcmp(home->players[0].name, "Damar Wiratama"));
  assert(!strcmp(away->players[10].name, "Bagas Samudra"));
  assert(home->players[0].role == 0 && home->players[11].role == 0);
  assert(home->players[0].id == 1 && away->players[0].id == 1);
  const uint32_t home_avatar = cyol_portrait_id(home, &home->players[0]);
  const uint32_t away_avatar = cyol_portrait_id(away, &away->players[0]);
  assert(cyol_is_portrait(home_avatar) && cyol_is_portrait(away_avatar));
  assert(!cyol_is_portrait(UINT32_MAX) && !cyol_is_portrait(100001));
  assert(cyol_portrait_id(away, &away->players[1]) == CYOL_PORTRAIT_DEFAULT);
  if (argc > 1) {
    assert(home_avatar != away_avatar);
    const uint8_t *first = cyol_avatar(home_avatar);
    const uint8_t *second = cyol_avatar(away_avatar);
    assert(first && first[0] == 20 && first[1] == 40 && first[2] == 60 && first[3] == 255);
    assert(second && second[0] == 160 && second[1] == 120 && second[2] == 80 && second[3] == 255);
  } else {
    assert(home_avatar == CYOL_PORTRAIT_DEFAULT && away_avatar == CYOL_PORTRAIT_DEFAULT);
    assert(!cyol_avatar(home_avatar));
  }
  assert(home->players[17].shirt == 18);
  assert(cyol_team_logo(home->id) == 1 && cyol_logo(2) == away->logo);
  assert(home->kits[0].pixels[0] == 0x16 && away->kits[1].pixels[0] == 0x0c);
  assert(home->kits[2].preview_size > 100 && home->kits[2].preview[0] == 137);

  const uint32_t slots[] = {108, 114, 100};
  const uint32_t physical[] = {0, 0}, ids[] = {home->id, away->id};
  uint32_t carriers[2];
  assert(!cyol_plan_carriers(ids, physical, slots, 1, carriers));
  assert(cyol_admit_match(ids, physical, slots, 3));
  assert(cyol_match_team(0) == home && cyol_match_team(1) == away);
  assert(cyol_native_team(home->id) == 108 && cyol_native_team(away->id) == 114);
  assert(cyol_match_kit(1, 1) == &away->kits[1]);
  assert(cyol_match_kit(0, 2) == &home->kits[2]);
  const uint32_t reverse[] = {away->id, home->id};
  assert(cyol_admit_match(reverse, physical, slots, 3));
  assert(cyol_native_team(away->id) == 108 && cyol_native_team(home->id) == 114);
  const uint32_t mixed[] = {home->id, 108}, mixed_native[] = {0, 108};
  assert(cyol_admit_match(mixed, mixed_native, slots, 3));
  assert(cyol_native_team(home->id) == 114 && !cyol_match_team(1));
  cyol_clear_match();
  assert(!cyol_match_team(0) && !cyol_match_team(1));
  assert(cyol_team(home->id) == home);
}
''', encoding="utf-8")
    executable = tmp_path / "check.exe"
    subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "source"),
                    str(source), str(ROOT / "source/custom_leagues.c"), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], cwd=tmp_path, check=True)
    subprocess.run([str(executable), "avatar"], cwd=tmp_path, check=True)

    data = pack.read_bytes()
    for i, damaged in enumerate((data[:-1], data[:8] + struct.pack("<I", 9) + data[12:],
                                 data[:1024] + bytes([data[1024] ^ 99]) + data[1025:])):
        name = f"damaged-{i}.fnx"
        (tmp_path / name).write_bytes(damaged)
        subprocess.run([str(executable), name], cwd=tmp_path, check=True)

    data = (tmp_path / "WithAvatars.fnx").read_bytes()
    assert data[:8] == b"FNXCYL02"
    payload = data[24:-1]
    digest = 0xcbf29ce484222325
    for byte in payload:
        digest = ((digest ^ byte) * 0x100000001b3) & 0xffffffffffffffff
    (tmp_path / "truncated-avatars.fnx").write_bytes(data[:16] + struct.pack("<Q", digest) + payload)
    subprocess.run([str(executable), "truncated-avatars.fnx"], cwd=tmp_path, check=True)


def test_export_validates_logo_template_and_squad(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / "tools"))
    from PIL import Image
    from cyol_pack import (KIT_SIZE, blank_kit_template, crest, demo_project, export_pack, image_data,
                          image_from_project, import_avatar_data, import_kit_data, kit_template, png)

    project = demo_project()
    team = project["leagues"][0]["teams"][0]
    picture = tmp_path / "input.png"
    picture.write_bytes(png(Image.new("RGBA", (256, 256), "white")))
    with pytest.raises(ValueError, match="transparan"):
        image_data(picture, (256, 256), True)
    picture.write_bytes(png(crest(team, team["code"])))
    team["logo"] = image_data(picture, (256, 256), True)
    spec = team["kits"][0]
    picture.write_bytes(png(kit_template(spec, crest(team, team["code"]))))
    spec["png"] = image_data(picture, (256, 384))
    output = tmp_path / "CustomLeagues.fnx"
    export_pack(project, output)
    before = output.read_bytes()
    team["players"][17]["shirt"] = 1
    with pytest.raises(ValueError, match="nomor unik"):
        export_pack(project, output)
    assert output.read_bytes() == before

    plain = blank_kit_template()
    guided = blank_kit_template(guides=True)
    assert plain.size == guided.size == KIT_SIZE
    assert plain.tobytes() != guided.tobytes()
    assert plain.getpixel((20, 310)) != plain.getpixel((120, 230))
    picture.write_bytes(png(blank_kit_template(size=(2048, 2048))))
    converted = image_from_project(import_kit_data(picture), KIT_SIZE)
    for position in [(20, 300), (130, 220), (230, 142)]:
        assert converted.getpixel(position) == plain.getpixel(position)
    picture.write_bytes(png(Image.new("RGBA", (120, 90))))
    with pytest.raises(ValueError, match="terlihat"):
        import_avatar_data(picture)
    with pytest.raises(ValueError, match="Atlas kit"):
        import_kit_data(picture)


def test_native_fingerprints_and_consumers():
    from test_referee_native_contract import RefereeNativeContractTests as native

    try:
        native.setUpClass()
    except unittest.SkipTest as unavailable:
        pytest.skip(str(unavailable))
    try:
        hook = (ROOT / "source/custom_leagues_native.inc").read_text(encoding="utf-8")
        entries = re.findall(r"\{(0x[\da-f]+)u,(\d+)u,(0x[\da-f]+)u\}", hook)
        assert entries
        for address, length, expected in entries:
            fingerprint = 2166136261
            for byte in native.read(int(address, 16), int(length)):
                fingerprint = ((fingerprint ^ byte) * 16777619) & 0xffffffff
            assert fingerprint == int(expected, 16), address

        canvas = "_ZN5cobra6texlib6Canvas9DrawImageERKN3fox9SharedPtrINS0_8RawImageEEERKNS1_16DrawMatParameterE"
        body = "_ZN6render11PlayerModel15WaitBodyTextureEv"
        assert native.plts[canvas] in native.branches(body, 0x94000000)
        cloth_call = 0x7e11b24
        assert native.word(cloth_call) == 0x94000000 | (((native.plts[canvas] - cloth_call) // 4) & 0x3ffffff)
        assert native.word(0x7e1195c) == 0xb9408e76  # model uniform slot
        assert native.word(0x7b257c8) == 0x0b080321  # side * 2 + goalkeeper
        team_code = ("_ZN7match2D7Utility8Function12GetTeamName3E8HomeAwayRN5cobra3stl"
                     "12basic_stringIcNSt6__ndk111char_traitsIcEENS4_9AllocatorIcEEEE")
        assert native.branches("_ZN7match2D6Screen4Time4InitEv", 0x94000000).count(native.plts[team_code]) == 2
    finally:
        native.tearDownClass()
