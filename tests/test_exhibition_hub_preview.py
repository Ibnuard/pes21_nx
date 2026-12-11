"""Exercise the featured starter decision used by Exhibition."""
from pathlib import Path
import re
import shutil
import struct
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[1]


def test_switch_swap_uses_full_display_for_each_primary_frame(tmp_path):
    compiler = shutil.which("cc") or shutil.which("gcc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    overlay = (ROOT / "source" / "overlay.c").read_text(encoding="utf-8")
    swap = re.search(r"unsigned int eglSwapBuffersHook\(.*?\n\}", overlay, re.S).group()
    source = tmp_path / "present.c"
    source.write_text(r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "overlay.h"
typedef void *EGLDisplay;
typedef void *EGLSurface;
typedef int EGLBoolean;
typedef int EGLint;
typedef uint32_t u32;
typedef struct NWindow { u32 width, height; } NWindow;
enum { EGL_DRAW, EGL_WIDTH, EGL_HEIGHT };
#define R_SUCCEEDED(result) ((result) == 0)
static int screen_width = 1280, screen_height = 720;
static int rendered, swaps, logs;
static void *current;
static EGLSurface eglGetCurrentSurface(int target) { assert(target == EGL_DRAW); return current; }
static int nwindowGetDimensions(NWindow *w, u32 *width, u32 *height) {
    *width = w->width;
    *height = w->height;
    return 0;
}
static void overlay_render(void) { ++rendered; }
static EGLBoolean eglSwapBuffers(EGLDisplay display, EGLSurface surface) {
    assert(display && surface);
    ++swaps;
    return 1;
}
static EGLBoolean eglQuerySurface(EGLDisplay display, EGLSurface surface, EGLint attr, EGLint *value) {
    assert(display && surface);
    *value = attr == EGL_WIDTH ? 1280 : 720;
    return 1;
}
static void scene_runtime_note(const char *area, const char *message) {
    assert(area && message);
    ++logs;
}
''' + swap + r'''
int main(void) {
    NWindow window = {1280, 720};
    current = &window;
    assert(eglSwapBuffersHook(&window, current, &window));
    assert(eglSwapBuffersHook(&window, current, &window));
    assert(rendered == 2 && logs == 1 && swaps == 2);
    NWindow other = {1280, 720};
    assert(eglSwapBuffersHook(&window, &other, NULL));
    assert(rendered == 2 && logs == 1 && swaps == 3);
    current = &other;
    assert(eglSwapBuffersHook(&window, current, &other));
    assert(rendered == 3 && logs == 2 && swaps == 4);
}
''')
    exe = tmp_path / "present.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source"), str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=30)


def test_fitted_shoe_keeps_sock_overlap_and_brings_heel_under_ankle(monkeypatch):
    np = pytest.importorskip("numpy")
    pytest.importorskip("PIL")
    monkeypatch.syspath_prepend(str(ROOT / "tools"))
    from build_exhibition_hub_players import compact_boot_geometry, fit_sock_ankle

    stock = np.array([
        [.236, .097, .049, 1., 0., 0., .2, .5],
        [.183, .101, .110, 0., 1., 0., .3, .5],
        [.261, .025, .279, 0., 0., 1., .4, .5],
        [-.261, .025, .279, 0., 0., 1., .6, .5],
    ], dtype=np.float32)
    fitted = stock.copy()
    compact_boot_geometry(fitted)

    np.testing.assert_array_equal(fitted[0], stock[0])
    np.testing.assert_array_equal(fitted[2:, 1], stock[2:, 1])
    assert fitted[1, 2] < stock[1, 2]
    np.testing.assert_array_equal(fitted[:, 6:], stock[:, 6:])
    np.testing.assert_allclose(fitted[2:, 2], .18716, atol=1e-6)
    assert fitted[2, 0] == pytest.approx(-fitted[3, 0])
    assert abs(fitted[2, 0]) < abs(stock[2, 0])
    np.testing.assert_allclose(np.linalg.norm(fitted[:, 3:6], axis=1), 1., atol=1e-6)

    heel = np.array([[.246, .070, -.025, 0., 0., -1., .35, .6],
                     [-.246, .070, -.025, 0., 0., -1., .65, .6]], dtype=np.float32)
    compact_boot_geometry(heel)
    np.testing.assert_allclose(heel[:, 2], -.00372, atol=1e-6)
    assert abs(heel[0, 0]) < .246 and heel[0, 0] == pytest.approx(-heel[1, 0])
    np.testing.assert_allclose(heel[:, 1], .070)
    np.testing.assert_allclose(np.linalg.norm(heel[:, 3:6], axis=1), 1.)

    sock = np.array([[.185, .087, .110, 0., 0., 1., .1, .9],
                     [.181, .160, .072, 0., 1., 0., .1, 1.]], dtype=np.float32)
    rest = sock.copy()
    fit_sock_ankle(sock)
    assert sock[0, 2] < .09
    np.testing.assert_array_equal(sock[1], rest[1])
    np.testing.assert_array_equal(sock[:, 1], rest[:, 1])
    np.testing.assert_array_equal(sock[:, 6:], rest[:, 6:])


def test_keeps_a_started_player_and_replaces_a_benched_player(tmp_path):
    compiler = shutil.which("cc") or shutil.which("gcc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    source = tmp_path / "select.c"
    source.write_text(r'''
#include <assert.h>
#include "exhibition_hub_preview.h"
int main(void) {
  uint32_t starters[] = {0u, 12u, 19u, 27u};
  assert(exhibition_preview_pick(starters, 4, 0xfu, 0, 0) == 1);
  assert(exhibition_preview_pick(starters, 4, 0xfu, 0, UINT32_MAX) == 3);
  assert(exhibition_preview_pick(starters, 4, 1u << 2, 0, 0) == 2);
  assert(exhibition_preview_pick(starters, 4, 0x6u, 19, UINT32_MAX) == 2);
  starters[2] = 43u;
  assert(exhibition_preview_pick(starters, 4, 0xfu, 19, 0) == 1);
  assert(exhibition_preview_pick(starters, 4, 0, 0, 0) == 11);
  assert(exhibition_preview_pick(starters, 1, 0, 0, 0) == 11);
}
''')
    exe = tmp_path / "select.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source"), str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=30)


def test_model_bank_selects_side_pose_and_recognises_legacy_banks(tmp_path):
    compiler = shutil.which("cc") or shutil.which("gcc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    source = tmp_path / "pose.c"
    source.write_text("""
#include <assert.h>
#include <stdlib.h>
#include "exhibition_hub_preview.h"
int main(int argc, char **argv) {
  assert(argc == 5);
  assert(exhibition_preview_init() == atoi(argv[1]));
  assert(exhibition_preview_pose_count() == (unsigned)atoi(argv[2]));
  assert(exhibition_preview_idle_pose(0) == (unsigned)atoi(argv[3]));
  assert(exhibition_preview_idle_pose(1) == (unsigned)atoi(argv[4]));
}
""")
    exe = tmp_path / "pose.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "source"),
                    str(source), str(ROOT / "source/exhibition_hub_preview.c"), "-o", str(exe)], check=True)
    directory = tmp_path / "ExhibitionPreview"
    directory.mkdir()
    for ident, frames, result in [(169, 2, (1, 2, 0, 1)), (167, 32, (1, 64, 63, 63)),
                                  (163, 32, (1, 64, 31, 31)), (169, 32, (-1, 0, 0, 0))]:
        header = struct.pack("<8s2I", f"FNXMD{ident}".encode(), 2, frames)
        entries = struct.pack("<8I", 0, 48, 1, 1, 123, 49, 1, 1)
        (directory / "models.bin").write_bytes(header + entries + bytes(2))
        subprocess.run([str(exe), *map(str, result)], cwd=tmp_path, check=True, timeout=30)


def test_archive_models_override_loose_and_intro_matches_paired_pose(tmp_path, monkeypatch):
    compiler = shutil.which("cc") or shutil.which("gcc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    monkeypatch.syspath_prepend(str(ROOT / "tools"))
    from pack_runtime_assets import pack_entries

    banks = tmp_path / "ExhibitionPreview"
    banks.mkdir()
    (banks / "models.bin").write_bytes(b"stale loose model bank")
    entries = struct.pack("<8I", 0, 48, 1, 1, 123, 49, 1, 1)
    models = struct.pack("<8s2I", b"FNXMD169", 2, 2) + entries + bytes(2)
    # First float identifies the side and frame; remaining components are zero.
    frames = [struct.pack("<12f", side * 30 + i, *([0] * 11))
              for side in range(2) for i in range(25)]
    motion = struct.pack("<8s2I", b"FNXMO173", 1, 25) + b"".join(frames)
    pack_entries({"ExhibitionPreview/models.bin": models,
                  "ExhibitionPreview/motion.bin": motion,
                  "ExhibitionPreview/kits.bin": b"sample"}, tmp_path / "FootballNX.assets")
    source = tmp_path / "intro.c"
    source.write_text(r'''
#include <assert.h>
#include "exhibition_hub_preview.h"
int main(void) {
  assert(exhibition_preview_init() == 1);
  assert(exhibition_preview_entry(123)->offset == 49);
  float home[12] = {24}, away[12] = {54};
  assert(*exhibition_preview_intro(0, 1, home, 0) == 0);
  assert(*exhibition_preview_intro(1, 1, away, 600000000) == 42);
  assert(!exhibition_preview_intro(1, 1, away, 1200000000));
  assert(!exhibition_preview_intro(1, 1, home, 0));
  assert(!exhibition_preview_intro(1, 2, away, 0));
  NxAssetFile kit = nx_asset_open_production(EXHIBITION_PREVIEW_KITS, 20);
  assert(kit.file && kit.size == 6);
  char byte;
  assert(nx_asset_read_range(&kit, 5, &byte, 1) && byte == 'e');
  assert(!nx_asset_read_range(&kit, 6, &byte, 1));
  assert(!nx_asset_read_range(&kit, SIZE_MAX, &byte, 1));
  fclose(kit.file);
}
''')
    exe = tmp_path / "intro.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source"), str(source),
                    str(ROOT / "source/exhibition_hub_preview.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], cwd=tmp_path, check=True, timeout=30)


def test_gameplan_preview_matches_the_native_data_id_not_the_squad_key(tmp_path):
    compiler = shutil.which("cc") or shutil.which("gcc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    hooks = (ROOT / "source" / "ue4_hooks.c").read_text(encoding="utf-8")
    # Cover both the refresh that fills the cache and the hub path that reads it.
    assert "entry->preview_player_id = match_player_data_id(match_tmpdb_player_raw_data_id(player));" in hooks
    assert "players[count] = p->preview_player_id;" in hooks
    helpers = [re.search(rf"static uint32_t {name}\([^\n]*\) {{.*?\n}}", hooks, re.S).group()
               for name in ("match_player_data_id", "match_tmpdb_player_raw_data_id")]
    source = tmp_path / "player.c"
    source.write_text('''
#include <assert.h>
#include <string.h>
#include "exhibition_hub_preview.h"
static uint32_t (*match_player_id_without_data_flag)(uint32_t);
''' + "\n".join(helpers) + '''
int main(void) {
  unsigned char player[252] = {0};
  const uint32_t squad_key_word = 0x12001;
  const uint32_t native_ids[] = {162114u, 114566u, 59801u, 132192u};
  memcpy(player + 44, &squad_key_word, sizeof(squad_key_word));
  for (unsigned i = 0; i < sizeof(native_ids) / sizeof(native_ids[0]); ++i) {
    const uint32_t flagged = native_ids[i] | 0x10080000u;
    memcpy(player + 48, &flagged, sizeof(flagged));
    assert(match_player_data_id(match_tmpdb_player_raw_data_id(player)) == native_ids[i]);
  }
  assert(match_player_data_id(match_tmpdb_player_raw_data_id(NULL)) == 0);
}
''')
    exe = tmp_path / "player.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source"), str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=30)
