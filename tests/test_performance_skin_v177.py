"""Small synthetic fixtures for paired skin changes and idle-path work."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import zlib

import numpy as np
from PIL import Image
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from sync_exhibition_skin import sync_bank
import realface_neck_review as neck


def bank(rows):
    directory = bytearray(struct.pack("<8sII", b"FNXMD169", len(rows), 2))
    payload = bytearray()
    for player, raw in rows:
        data = zlib.compress(raw)
        directory.extend(struct.pack("<4I", player, 16+16*len(rows)+len(payload), len(data), len(raw)))
        payload.extend(data)
    return bytes(directory + payload)


def test_model_pair_rewrites_only_matching_palette_and_offsets():
    rows = [(0, bytes(24)), (8, struct.pack("<I", 3)+bytes(64)), (10, bytes(16))]
    data = bank(rows)
    result, applied = sync_bank(data, {8: (3, 5), 11: (1, 4)})
    assert applied == {8}
    for i, (player, raw) in enumerate(rows):
        key, offset, size, length = struct.unpack_from("<4I", result, 16+16*i)
        assert key == player and length == len(raw)
        expected = struct.pack("<I", 5)+raw[4:] if key == 8 else raw
        assert zlib.decompress(result[offset:offset+size]) == expected
    with pytest.raises(ValueError):
        sync_bank(data, {8: (4, 5)})
    for invalid in (data[:-1], data+b"a", bank(rows + [rows[-1]])):
        with pytest.raises(ValueError):
            sync_bank(invalid, {})


def test_neck_review_requires_two_mips_and_three_opaque_regions(monkeypatch):
    points = []
    for z in (151., 155.):
        for y in (-8., -4., 1.):
            points.extend([(3., y, z), (4., y+.1, z), (5., y, z+.1)])
    geometry = (np.array(points), np.zeros((18, 2)), np.arange(18).reshape(-1, 3))
    monkeypatch.setattr(neck, "mesh_arrays", lambda *_: geometry)
    palette = {i: [20*i, 16*i, 15*i] for i in range(1, 7)}
    class Texture:
        mips = [Image.new("RGBA", (16, 16), (*palette[5], 255)) for _ in range(2)]
        def decode(self, i):
            return self.mips[i]
    texture = Texture()
    def review():
        return neck.review_neck(b"", 6, texture, palette, 1, 5)[0]
    assert review() == "confirmed"
    texture.mips[1].putpixel((0, 0), (*palette[1], 255))
    assert review() == "disagreement"
    texture.mips[1].putpixel((0, 0), (*palette[5], 0))
    assert review() == "insufficient_samples"
    texture.mips.pop()
    assert review() == "missing_mip"


def compile_run(tmp_path, source, *extra):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    path, exe = tmp_path / "test.c", tmp_path / "test.exe"
    path.write_text(source, encoding="utf-8")
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT/"source"),
                    str(path), "-o", str(exe), *extra], check=True)
    subprocess.run([str(exe)], cwd=tmp_path, check=True)


def test_story_palette_uses_preview_tint(tmp_path):
    compile_run(tmp_path, r'''
#include <assert.h>
#include "story_body_palette.h"
int main(void) {
  assert(!story_body_palette(0));
  assert(story_body_palette(0x808080)==1);
  assert(story_body_palette(0x605f65)==4);
  assert(story_body_palette(0x373435)==6);
}
''')


def test_hub_caches_two_valid_palettes_and_releases_them_on_exit(tmp_path):
    source = (ROOT/"source/exhibition_hub_render.inc").read_text(encoding="utf-8")
    start = source.index("typedef struct { uint32_t key, offset, size; } HubKitEntry;")
    end = source.index("static int hub_model_block", start)
    compile_run(tmp_path, r'''
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
enum { HUB_BODY_W=1, HUB_BODY_H=2, HUB_KIT_H=1, EXHIBITION_PREVIEW_KITS=0, Z_OK=0 };
typedef struct { FILE *file; size_t size; } NxAssetFile;
static const uint32_t entries[]={1,52,1, 2,53,1, 3,54,1};
static unsigned reads, opens, bad;
static NxAssetFile nx_asset_open_production(int id, size_t cap) {
  assert(id==0 && cap>=55); opens++;
  return (NxAssetFile){tmpfile(),55};
}
static int nx_asset_read_range(const NxAssetFile *f, size_t pos, void *dst, size_t size) {
  assert(f->file && pos+size<=55);
  if(pos==0) { assert(size==12); memcpy(dst,"FNXKIT02\3\0\0\0",12); }
  else if(pos==12) { assert(size==36); memcpy(dst,entries,36); }
  else { reads++; assert(size==1); *(uint8_t*)dst=pos-51; }
  return 1;
}
static int uncompress(uint8_t *dst, unsigned long *len, const uint8_t *src, unsigned long n) {
  assert(n==1 && *len==4); memset(dst,*src,4); return bad ? -1 : 0;
}
''' + source[start:end] + r'''
int main(void) {
  uint8_t bytes[4];
  for(int cycle=1;cycle<=2;cycle++) {
    reads=0;
    assert(hub_model_kit(1,bytes,4) && hub_model_kit(2,bytes,4));
    memset(bytes,0,4);
    assert(hub_model_kit(1,bytes,4) && bytes[0]==1 && bytes[3]==1);
    assert(hub_model_kit(2,bytes,4) && bytes[0]==2 && reads==2);
    bad=1;
    assert(!hub_model_kit(3,bytes,4) && reads==3);
    bad=0;
    assert(hub_model_kit(3,bytes,4) && bytes[2]==3 && reads==4);
    assert(hub_model_kit(2,bytes,4) && reads==4);
    assert(hub_model_kit(1,bytes,4) && reads==5);
    assert(opens==(unsigned)cycle);
    hub_banks_close();
    assert(!hub_banks.skin[0] && !hub_banks.skin[1] && !hub_banks.skin_key[0]);
  }
}
''')


def test_manager_inactive_skips_snapshot_and_drains_before_sleep(tmp_path):
    hooks = (ROOT/"source/ue4_hooks.c").read_text(encoding="utf-8")
    start = hooks.index("    static int manager_pending;")
    end = hooks.index("  if (__atomic_load_n(&portrait_request_kinds", start)
    compile_run(tmp_path, r'''
#include <assert.h>
#include "manager_league_audio_policy.h"
enum { COMPETITION_FRONTEND_MANAGER_DUMMY=1 };
static int active, mla_watch_active, snapshots, pumps, playlist, court, publishes;
static ManagerLeagueAudioPolicy mla_policy;
static uint64_t scene_runtime_ms(void) {return 1;}
static int competition_frontend_state(void) {return active;}
static void manager_client_audio_frame(ManagerLeagueAudioFrame *f,uint64_t t) {
  assert(t==1); snapshots++; f->visible_watch=1;
}
static int custom_playlist_scene_mode(unsigned visible) {return visible;}
static void custom_playlist_native_tick(int mode,uint64_t t) {assert(mode==active && t==1); playlist++;}
static void mini_soccer_audio_scene_tick(uint64_t t) {assert(t==1);court++;}
void manager_league_audio_publish(const ManagerLeagueAudioFrame *f) {
  assert(f->visible_watch==(unsigned)active);publishes++;
}
static void manager_league_audio_native_pump(uint64_t t) {
  assert(t==1);pumps++;
  if(pumps!=2)mla_watch_active=active;
}
static void tick(void) {
''' + hooks[start:end] + r'''
int main(void) {
  for(int i=0;i<1000;i++)tick();
  assert(!snapshots && !pumps);
  active=1;tick();active=0;tick();tick();tick();
  assert(snapshots==1 && pumps==3 && publishes==3 && playlist==1004 && court==1004);
}
''')


def test_archive_pair_refuses_unverified_models_or_manifest(tmp_path):
    import hashlib
    from pack_runtime_assets import pack_entries, read_archive
    from sync_exhibition_skin import paired_assets
    key = "exhibitionpreview/models.bin"
    archive, out = tmp_path/"old.assets", tmp_path/"new.assets"
    cfg = b"cpk_sha256=" + b"b"*64 + b"\nmanifest_sha256=" + b"c"*64 + b"\n"
    model = bank([(0, bytes(8)), (8, struct.pack("<I", 6)+bytes(16))])
    contents = {key: model, "runtime/trophy.cfg": cfg}
    sha = pack_entries(contents, archive)["sha256"]
    manifest = tmp_path/"manifest.txt"
    manifest.write_bytes(b"PESNX_LOOSE_CPK_V2 test 0\n"
                         b"dt200_mobile_all.cpk 1 " + b"a"*64 + b"\n"
                         b"dt220_mobile_all.cpk 1 " + b"b"*64 + b"\n")
    report = dict(source_build="test", cpk_sha256="a"*64, physique_and_identity_unchanged=True,
                  players=[dict(base_id=5, native_player_id=8, fingerprint="matched",
                                skin_before=7, skin_after=4)])
    with pytest.raises(ValueError):
        paired_assets(archive, out, report, manifest, "0"*64)
    with pytest.raises(ValueError):
        paired_assets(archive, out, dict(report, source_build="other"), manifest, sha)
    assert not out.exists()
    assert paired_assets(archive, out, report, manifest, sha)["updated_models"] == [8]
    assert hashlib.sha256(manifest.read_bytes()).hexdigest().encode() in read_archive(out)[1]["runtime/trophy.cfg"]
    assert read_archive(archive)[1] == contents
