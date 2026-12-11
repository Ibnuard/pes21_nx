from pathlib import Path
import struct

from test_custom_playlist_native_v120 import run_c
from test_gameplan_editor import function

ROOT = Path(__file__).resolve().parents[1]


def test_previous_config_keeps_preferences_and_defaults_to_720p(tmp_path):
    (tmp_path / "pes21_nx.cfg").write_text(
        "screen_width 1024\nscreen_height 576\ncustom_playlist 1\n"
        "video_sharpness 999\nvideo_dof -1\nvideo_bloom 2\n"
    )
    run_c(tmp_path, r"""
#include <assert.h>
#include "config.h"
#include "display_resolution.h"
int main(void) {
  assert(!read_config(CONFIG_NAME));
  assert(screen_width == 1280 && screen_height == 720);
  assert(video_override(VIDEO_RESOLUTION) == DISPLAY_STANDARD);
  assert(config.custom_playlist && video_sharpness() == 0 && video_bloom() == 2);
  assert(video_override(VIDEO_DOF) == 0);
  assert(video_first_row(VIDEO_VISIBLE_ROWS - 1) == 0);
  assert(video_first_row(VIDEO_ROW_COUNT - 1) == VIDEO_ROW_COUNT - VIDEO_VISIBLE_ROWS);
  assert(video_save_override(VIDEO_FILTER, 5) < 0);
  assert(!video_save_override(VIDEO_FILTER, 4));
  assert(!video_save_override(VIDEO_PLAYER, 3));
  assert(video_player_detail() == 3 && video_texture_filter_at_boot() == 0);
  assert(!read_config(CONFIG_NAME));
  assert(video_texture_filter_at_boot() == 4 && video_player_detail() == 3);
  assert(video_bloom() == 2 && config.custom_playlist);
}
""", [ROOT / "source/config.c"])
    assert "screen_width 1280\nscreen_height 720" in (tmp_path / "pes21_nx.cfg").read_text()


def test_resolution_saves_independently_and_applies_at_boot(tmp_path):
    (tmp_path / "pes21_nx.cfg").write_text("video_resolution -1\nvideo_player 3\n")
    hooks = (ROOT / "source/ue4_hooks.c").read_text()
    navigation = "\n".join(function(hooks, name) for name in (
        "pes_controller_custom_video_settings_focus",
        "pes_controller_custom_video_settings_value",
        "main_menu_video_adjust",
    ))
    run_c(tmp_path, r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "display_resolution.h"

static uint32_t main_menu_video_settings_open = 1;
static uint32_t main_menu_video_focus_index = VIDEO_RESOLUTION;
static uint32_t main_menu_video_frame_rate = 1, main_menu_video_graphics = 2;
static void main_menu_video_apply(uint32_t row, uint32_t value) {
  assert(row == VIDEO_RESOLUTION);
  assert(!video_save_override(row, value));
}
""" + navigation + r"""
int main(void) {
  const int widths[] = {960, 1280, 1920};
  const int heights[] = {540, 720, 1080};
  const char *labels[] = {"LOW", "STANDARD", "HIGH"};
  assert(read_config("missing.cfg") < 0);
  assert(video_override(VIDEO_RESOLUTION) == DISPLAY_STANDARD);
  assert(!read_config(CONFIG_NAME));
  assert(screen_width == 1280 && screen_height == 720);
  assert(!strcmp(video_label(VIDEO_RESOLUTION), "RESOLUTION"));
  assert(video_save_override(VIDEO_RESOLUTION, DISPLAY_RESOLUTION_COUNT) < 0);
  const int navigation_directions[] = {-1, 1, 2};
  for (unsigned mode = 0; mode < DISPLAY_RESOLUTION_COUNT; ++mode) {
    const int old_width = screen_width, old_height = screen_height;
    unsigned old_revision = video_settings_revision();
    main_menu_video_adjust(navigation_directions[mode]);
    assert(!strcmp(pes_controller_custom_video_settings_value(VIDEO_RESOLUTION), labels[mode]));
    char hint[48];
    snprintf(hint, sizeof(hint), "%d X %d AFTER RESTART", widths[mode], heights[mode]);
    assert(!strcmp(video_restart_hint(VIDEO_RESOLUTION, mode), hint));
    assert(screen_width == old_width && screen_height == old_height);
    assert(video_settings_revision() == old_revision);
    assert(!read_config(CONFIG_NAME));
    assert(screen_width == widths[mode] && screen_height == heights[mode]);
    assert(video_player_detail() == 3);
  }
  main_menu_video_adjust(1);
  assert(video_override(VIDEO_RESOLUTION) == DISPLAY_HIGH);
  main_menu_video_adjust(2);
  assert(video_override(VIDEO_RESOLUTION) == DISPLAY_LOW);
  main_menu_video_adjust(-1);
  assert(video_override(VIDEO_RESOLUTION) == DISPLAY_LOW);
}
""", [ROOT / "source/config.c"])
    assert "screen_width 960\nscreen_height 540" in (tmp_path / "pes21_nx.cfg").read_text()


def test_native_display_return_sites():
    from test_referee_native_contract import RefereeNativeContractTests as native
    native.setUpClass()
    try:
        rect = native.symbols["_ZN14FAndroidWindow13GetScreenRectEv"][0]
        size = native.symbols["_ZN14FAndroidWindow20CalculateSurfaceSizeEPvRiS1_"][0]
        assert native.read(rect + 0x514, 16) == struct.pack(
            "<4I", 0x2a1403e1, 0xb3607ec1, 0xa9477bfd, 0xa9464ff4
        )
        assert native.word(rect + 0x53c) == 0xd65f03c0
        assert native.read(size + 0x36c, 28) == struct.pack(
            "<7I", 0x1ac90d08, 0x1b097d08, 0xb9000288, 0xb9400268,
            0x1ac90d08, 0x1b097d08, 0xb9000268,
        )
    finally:
        native.tearDownClass()
