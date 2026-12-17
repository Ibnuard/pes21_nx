"""Synthetic tests plus an opt-in check against the locally built pair."""
import os
from pathlib import Path
import struct
import sys

import pytest
from test_custom_playlist_native_v120 import run_c

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from stage_arabic_commentary import (Utf, audio, main_label, member, mobile_index,
                                     rc_labels, rc_trees, target)

LANGUAGE = ROOT / "source/commentary_language.c"


def test_choice_restart_default_and_partial_pack(tmp_path):
    (tmp_path / "Commentary").mkdir()
    (tmp_path / "pes21_nx.cfg").write_text("video_resolution 2\nvideo_player 3\ncustom_playlist 1\n")
    run_c(tmp_path, r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "commentary_language.h"
int main(void) {
    assert(!read_config(CONFIG_NAME));
    assert(!video_override(VIDEO_COMMENTARY));
    assert(!strcmp(video_label(VIDEO_COMMENTARY), "COMMENTARY LANGUAGE"));
    assert(!strcmp(video_value_label(VIDEO_COMMENTARY, 0), "ENGLISH"));
    assert(!strcmp(video_value_label(VIDEO_COMMENTARY, 1), "ARABIC"));
    assert(strstr(video_restart_hint(VIDEO_COMMENTARY, 1), "RESTART"));
    assert(video_save_override(VIDEO_COMMENTARY, 2) < 0);
    unsigned revision = video_settings_revision();
    assert(!video_save_override(VIDEO_COMMENTARY, 1));
    assert(revision == video_settings_revision() && !commentary_arabic_active());
    assert(strstr(video_restart_hint(VIDEO_COMMENTARY, 1), "RESTART"));
    assert(!read_config(CONFIG_NAME) && video_override(VIDEO_COMMENTARY) == 1);
    assert(!strcmp(video_restart_hint(VIDEO_COMMENTARY, 1), "ARABIC PACK SELECTED"));
    assert(strstr(video_restart_hint(VIDEO_COMMENTARY, 0), "RESTART"));
    assert(screen_width == 1920 && video_player_detail() == 3 && config.custom_playlist == 1);
    assert(!commentary_init("5751fb78acb52b65", 1));
    FILE *f = fopen("Commentary/ArabicControl.cpk", "wb");
    assert(f && fwrite("CPK ", 1, 4, f) == 4);
    fclose(f);
    video_set_arabic_available(commentary_init("5751fb78acb52b65", 1));
    assert(!commentary_arabic_active() && video_choice_count(VIDEO_COMMENTARY) == 1);
    assert(!video_override(VIDEO_COMMENTARY) && video_save_override(VIDEO_COMMENTARY, 1) < 0);
    assert(strstr(video_restart_hint(VIDEO_COMMENTARY, 0), "UNAVAILABLE"));
    const char *path = "Download/dt510_mobile_eng_all.cpk";
    assert(commentary_read_path(path) == path);
    assert(!commentary_plain_header("HCA", 3, NULL, 0));
}
''', [ROOT / "source/config.c", LANGUAGE])


def test_identity_and_speaker_scope():
    def route(bank, name):
        return target(bank, name, {77: 92}, {108}, {"AR_A1C_01_0001"})
    assert route("00_TEAM", "AR_A1_T0_R0108") == ("00_TEAM", "EN_A1_T0_R0108")
    assert route("00_TEAM", "AR_A1_T0_F0108") is None
    assert route("00_TEAM", "AR_A1_T0_R0109") is None
    assert route("10_PLAYER", "AR_A1_P0_R000077") == ("10_PLAYER", "EN_A1_P0_R000092")
    assert route("10_PLAYER", "AR_A1_P0_R000092") is None
    assert route("10_PLAYER", "AR_A1_P0_R000077_01x") is None
    assert route("20_MAIN", "AR_A1C_01_0001") == ("30_MAIN", "EN_B1_01_0001")
    assert route("20_MAIN", "AR_A1C_01_0002") is None
    assert main_label("AR_A1A1C_01_0050") == ("40_MAIN", "EN_A1B1_01_0050")
    with pytest.raises(ValueError):
        main_label("AR_B9_01_0001")


def test_bad_stream_rejected():
    with pytest.raises(ValueError, match="invalid recording length"):
        list(audio(struct.pack("<4s4BIHHHII", b"AFS2", 1, 4, 2, 0, 1, 32, 0, 0, 26, 26)))


def test_local_arabic_banks_and_native_gate(tmp_path):
    folder = os.environ.get("PESNX_ARABIC_COMMENTARY")
    if not folder:
        pytest.skip("set PESNX_ARABIC_COMMENTARY to the local Commentary directory")
    files = Path(folder)
    pack, control = files / "Arabic.cpk", files / "ArabicControl.cpk"
    assert rc_trees(pack) == rc_trees(control) and rc_labels(pack) == rc_labels(control)
    assert len(mobile_index(pack)[0]) == 17
    main = set()
    # All recordings exercise the production lookup, without storing any in the tree.
    with (tmp_path / "headers").open("wb") as out:
        for name in ("00_TEAM", "10_PLAYER", "20_MAIN", "30_MAIN", "40_MAIN"):
            raw = member(pack, name+".acb")
            (tmp_path / (name+".awb")).write_bytes(raw[:256])
            acb = Utf(raw)
            row = acb.rows[0]
            assert len(raw) % 32 == acb.blobs % 32 == 0
            for field in acb.fields:
                value = row[field]
                if isinstance(value, tuple) and value[1]:
                    assert value[0] % 32 == 0
            if name.endswith("_MAIN"):
                assert row["SynthTable"] == (0, 0)
                assert raw[acb.blobs:acb.blobs + 32] == bytes(32)
            work, size = row["StreamAwbTocWork"]
            assert size == 2048 and row["StreamAwbAfs2Header"][0] == work + size + 32
            awb = member(pack, name+".awb")
            names = acb.child("CueNameTable").rows
            waves = acb.child("WaveformTable").rows
            cues = acb.child("CueTable").rows
            assert len(names) == len(waves) == len(cues)
            assert acb.blob(0, "StreamAwbAfs2Header") == awb[:20 + 6*len(names)] + bytes(2)
            if name.endswith("_MAIN"):
                main.update(row["CueName"] for row in names)
            for i, (payload, samples) in enumerate(audio(awb)):
                assert waves[i]["NumSamples"] == samples and waves[i]["Id"] == i
                assert cues[i]["ReferenceIndex"] == names[i]["CueIndex"] == i
                out.write(payload[:96])
    assert main == rc_labels(control) - {"", "B1_SILENT", "SILENT"}
    # Only metadata is read at boot. Use a sparse fixture to test corruption
    # without writing to either user file or creating another complete archive.
    local = tmp_path / "Commentary"
    local.mkdir()
    (local / control.name).write_bytes(control.read_bytes())
    with pack.open("rb") as src, (local / pack.name).open("wb") as dst:
        dst.write(src.read(5074944))
        src.seek(469960704)
        dst.seek(src.tell())
        dst.write(src.read())
    from test_gameplan_editor import function
    hooks = (ROOT / "source/ue4_hooks.c").read_text("utf8")
    run_c(tmp_path, r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "commentary_language.h"
#define debugPrintf(...) ((void)0)
#define fatal_error(...) assert(0)
static void *seen_source;
static const char *seen_path;
static char message[160];
static void scene_runtime_note(const char *area, const char *s) {
    assert(!strcmp(area, "commentary"));
    snprintf(message, sizeof(message), "%s", s);
}
static const char *pes_loose_cpk_path(const char *path) {
    return !strcmp(path, "/Expansion/dt530_mobile_eng_all.cpk")
        ? "./LooseCpk/dt530_mobile_eng_all.cpk" : NULL;
}
static int32_t sound_cri_bind_cpk_original(void *b, void *src, const char *path,
                                            void *w, int32_t n, uint32_t *id) {
    assert(b == (void *)1 && w == NULL && n == 0);
    seen_source = src;
    seen_path = path;
    *id = 87;
    return 0;
}
static int32_t sound_mount_data_original(void *data, uint32_t size, void *b, const char *path,
                                         uint16_t flags, uint16_t search, int16_t *id) {
    assert(data && size && b && path && !flags && !search);
    *id = 9;
    return 0;
}
''' + function(hooks, "pes_runtime_cri_bind_cpk") + "\n" + function(hooks, "pes_arabic_mount_data") + r'''
static void bind_test(const char *path, void *source, const char *expected, void *expected_source) {
    uint32_t id = 0;
    assert(!pes_runtime_cri_bind_cpk((void *)1, source, path, NULL, 0, &id));
    assert(id == 87 && seen_source == expected_source && !strcmp(seen_path, expected));
}
int main(void) {
    const char *id = "5751fb78acb52b65";
    const char *path = "../../../Download/dt510_mobile_eng_all.cpk";
    assert(!commentary_init("other", 1));
    assert(commentary_init(id, 0) && commentary_read_path(path) == path);
    const char *control = "/Expansion/dt530_mobile_eng_all.cpk";
    void *outer = (void *)2;
    bind_test(path, NULL, path, NULL);
    bind_test(control, outer, "./LooseCpk/dt530_mobile_eng_all.cpk", NULL);
    assert(commentary_init(id, 1) && commentary_arabic_active());
    bind_test(path, NULL, "./Commentary/Arabic.cpk", NULL);
    assert(strstr(message, "Arabic.cpk result=0"));
    bind_test(control, outer, "./Commentary/ArabicControl.cpk", NULL);
    assert(strstr(message, "ArabicControl.cpk result=0"));
    bind_test("Download\\DT510_MOBILE_ENG_ALL.CPK", outer, "./Commentary/Arabic.cpk", NULL);
    bind_test("dt530_mobile_ENG_all.cpk", NULL, "./Commentary/ArabicControl.cpk", NULL);
    bind_test("other.cpk", outer, "other.cpk", outer);
    const char *names[] = {"00_TEAM.awb", "10_PLAYER.awb", "20_MAIN.awb", "30_MAIN.awb", "40_MAIN.awb"};
    const unsigned sizes[] = {1609504,2892224,230208,126176,15200};
    const unsigned old[] = {4394368,6262016,207168,97664,18752};
    unsigned char prefix[256];
    for (unsigned i=0; i<5; ++i) {
        FILE *bank = fopen(names[i], "rb");
        assert(bank && fread(prefix, 1, 256, bank) == 256);
        fclose(bank);
        int16_t mount = -1;
        assert(!pes_arabic_mount_data(prefix, sizes[i], outer, names[i], 0, 0, &mount));
        assert(mount == 9 && strstr(message, "bank=Arabic ") && strstr(message, names[i]));
        assert(!strcmp(commentary_bank_language(names[i], prefix, old[i]), "unknown"));
        prefix[0] ^= 1;
        assert(!strcmp(commentary_bank_language(names[i], prefix, sizes[i]), "unknown"));
    }
    assert(!commentary_bank_language("menu.awb", prefix, 256));
    assert(!strcmp(commentary_read_path(path), "./Commentary/Arabic.cpk"));
    assert(!strcmp(commentary_read_path("./LooseCpk/dt530_mobile_eng_all.cpk"),
                   "./Commentary/ArabicControl.cpk"));
    const char *other = "Download/dt530_mobile_fra_all.cpk";
    assert(commentary_read_path(other) == other && !commentary_read_path(NULL));
    other = "Download/dt510_mobile_eng_all.cpk.bak";
    assert(commentary_read_path(other) == other);
    unsigned char bytes[96];
    FILE *f = fopen("headers", "rb");
    int count = 0;
    while (fread(bytes, 1, 96, f) == 96) {
        int split = count++ % 97;
        assert(commentary_plain_header(bytes, split, bytes+split, 96-split));
        assert(!commentary_plain_header(bytes, 95, NULL, 0));
        bytes[0] ^= 1;
        assert(!commentary_plain_header(bytes, 96, NULL, 0));
    }
    assert(count == 14370);
    fclose(f);
    assert(commentary_init(id, 0));
    bind_test(path, NULL, path, NULL);
    bind_test(control, outer, "./LooseCpk/dt530_mobile_eng_all.cpk", NULL);
    f = fopen("Commentary/Arabic.cpk", "r+b");
    fputc(0, f);
    fclose(f);
    assert(!commentary_init(id, 1) && !commentary_arabic_active());
    assert(commentary_read_path(path) == path);
}
''', [LANGUAGE])



def test_arabic_player_name_checks_full_storage_id_and_custom_sides(tmp_path):
    from test_gameplan_editor import function
    routine = function((ROOT / "source/ue4_hooks.c").read_text("utf8"), "pes_arabic_player_label")
    run_c(tmp_path, r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
static uint64_t story_profile_match_key;
static unsigned custom;
static int cyol_match_team(unsigned side) { return custom && !side; }
static const char *player_commentary_typed_original(const void *db, const uint32_t *side,
    const uint64_t *id, uint32_t type, uint32_t access) {
  (void)db; (void)side; (void)id; (void)type; (void)access;
  return "own name";
}
''' + routine + r'''
int main(void) {
  uint32_t home = 0, away = 1;
  uint64_t owner = ((uint64_t)4522 << 32) | 9, alias = ((uint64_t)528810 << 32) | 9;
  assert(pes_arabic_player_label(NULL, &home, &owner, 0, 0));
  assert(!pes_arabic_player_label(NULL, &home, &alias, 0, 0));
  assert(!pes_arabic_player_label(NULL, NULL, &owner, 0, 0));
  story_profile_match_key = owner;
  assert(!pes_arabic_player_label(NULL, &home, &owner, 0, 0));
  assert(pes_arabic_player_label(NULL, &away, &owner, 0, 0));
  story_profile_match_key = 0;
  custom = 1;
  assert(!pes_arabic_player_label(NULL, &home, &owner, 0, 0));
  assert(pes_arabic_player_label(NULL, &away, &owner, 0, 0));
}
''')


def test_static_pack_keeps_structural_match_checks_without_english_reload(tmp_path):
    from test_player_commentary_roster_runtime import compile_run
    compile_run(tmp_path, r'''
int main(void) {
    environment();
    player_commentary_static_bank = 1;
    assert(player_commentary_roster_play_gate());
    missing_match = 1;
    assert(!player_commentary_roster_play_gate());
    missing_match = 0;
    scope_bad = 1;
    assert(player_commentary_roster_play_gate());
    assert(!native_requests);
    cleanup();
}
''')



def test_original_banks_do_not_report_arabic(tmp_path):
    """The v180 device log had these five English sizes despite Arabic selection."""
    base = ROOT / "dist/pes21_nx/Download/dt510_mobile_eng_all.cpk"
    if not base.is_file():
        pytest.skip("original local English mobile pack required")
    checks = []
    for bank in ("00_TEAM", "10_PLAYER", "20_MAIN", "30_MAIN", "40_MAIN"):
        raw = member(base, bank+".acb")
        (tmp_path / bank).write_bytes(raw[:256])
        checks.append(f'check("{bank}", "{bank}.awb", {len(raw)}u);')
    run_c(tmp_path, r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "commentary_language.h"
static void check(const char *file, const char *name, unsigned size) {
    unsigned char bytes[256];
    FILE *f = fopen(file, "rb");
    assert(f && fread(bytes, 1, sizeof(bytes), f) == sizeof(bytes));
    fclose(f);
    assert(!strcmp(commentary_bank_language(name, bytes, size), "English"));
}
int main(void) {
''' + "\n".join(checks) + "\n}", [LANGUAGE])


def test_native_attach_uses_both_intercepted_cri_binds():
    """Both native paths must actually reach the wrapper PLT entry."""
    from test_referee_native_contract import RefereeNativeContractTests as Native
    Native.setUpClass()
    try:
        def calls(name):
            return Native.branches("_ZN3sys10FileBinder" + name, 0x94000000)

        attach = calls("14AttachSoundCpkEv")
        bind = Native.plts["criFsBinder_BindCpk"]
        assert bind == 0x3860390
        for path in ("11BindBaseCpkEPKc", "12BindDpDlcCpkEPKcS2_"):
            assert Native.plts["_ZN3sys10FileBinder" + path] in attach
            assert bind in calls(path)
    finally:
        Native.tearDownClass()
