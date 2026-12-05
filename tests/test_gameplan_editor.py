"""Run the production editor functions on the host with native-engine stubs."""

from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


def function(source, name):
    match = re.search(r"\b" + name + r"\([^;{}]*\)\s*\{", source)
    if match is None:
        raise AssertionError(f"Missing definition: {name}")
    start = source.rfind("\n", 0, match.start()) + 1
    end = source.index("\n}", match.end()) + 2
    return source[start:end]


def struct(source, name):
    return re.search(r"typedef struct \{[^}]*\} " + name + ";", source).group()


class GameplanEditorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("gcc") or shutil.which("clang")
        if not compiler:
            raise unittest.SkipTest("Host C compiler required")
        hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
        header = (ROOT / "source/ue4_hooks.h").read_text(encoding="utf-8")
        shim = (ROOT / "source/android_shim.c").read_text(encoding="utf-8")
        overlay = (ROOT / "source/overlay.c").read_text(encoding="utf-8")
        cls.temp = tempfile.TemporaryDirectory(prefix="pes-gameplan-tests-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.exe = Path(cls.temp.name) / "gameplan-test.exe"
        native_declarations = hooks[
            hooks.index("static void (*match_squad_data_set_formation)"):
            hooks.index("static uint32_t (*match_squad_data_get_team_power)")
        ]
        presets = '#include "gameplan_shapes.h"\n#include "gameplan_gesture.h"\n' + \
            'typedef FnxGameplanShape PrematchFormationPreset;\n' + \
            '#define prematch_formation_presets fnx_gameplan_shapes\n' + \
            '#define PREMATCH_FORMATION_PRESET_COUNT FNX_GAMEPLAN_SHAPE_COUNT\n#define PREMATCH_ACTIVE_PLAYER_COUNT 11u\n' + hooks[
            hooks.index("#define PREMATCH_ROLE_OPTION_COUNT"):
            hooks.index("static void prematch_gameplan_reset_side")
        ]
        definitions = "\n".join(
            line for line in (header + "\n" + hooks).splitlines()
            if re.match(r"#define (PES_PAUSE_INPUT_|PES_PREMATCH_|PES_GAMEPLAN_BUTTON_|"
                        r"PREMATCH_GAMEPLAN_(MAX_PLAYERS|NO_SELECTION))", line)
        )
        dispatcher = function(hooks, "main_menu_2p_prematch_hub_process_pending")
        tick_start = dispatcher.index("  if (!live_gameplan_window)") if "  if (!live_gameplan_window)" in dispatcher else dispatcher.index("  exhibition_gameplan_process_pending();")
        tick_end = dispatcher.index("  const uint32_t kit_action", tick_start)
        pad_tick = dispatcher[tick_start:tick_end].strip()
        source = "\n".join([
            "#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n"
            "#include <string.h>\n#include <math.h>\n#include <assert.h>\n"
            '#include "gameplan_preset.h"',
            '#define ML_CURRENT_PLAN_SLOT GAMEPLAN_PRESET_SLOTS\n'
            'static int ml_frontend_plan_editor(void) { return 0; }\n'
            'static int native_office_plan_editor(void) { return ml_frontend_plan_editor(); }\n'
            'static void *live_gameplan_window;\n'
            'static int prematch_gameplan_save_preset(uint32_t s, uint32_t slot) { (void)s; (void)slot; return 1; }',
            definitions,
            *[struct(hooks, name) for name in (
                "TmpdbFormationValue", "TmpdbMatchPlanSettingsValue",
                "PrematchGameplanPlayer", "PrematchGameplanSide")],
            presets, native_declarations,
            "static PrematchGameplanSide exhibition_gameplan_sides[2];\n"
            "static uint32_t exhibition_gameplan_custom_action[2];\n"
            "static uint32_t exhibition_gameplan_raw_buttons[2];\n"
            "static int32_t exhibition_gameplan_raw_axis_x[2], exhibition_gameplan_raw_axis_y[2];\n"
            "static uint64_t exhibition_gameplan_portrait_retry_tick[2];\n"
            "static uint64_t mock_now;\n"
            "static uint64_t armGetSystemTick(void) { return mock_now; }\n"
            "static uint64_t armTicksToNs(uint64_t t) { return t; }\n"
            "static int pes_controller_custom_prematch_gameplan_active(void) { return 1; }\n"
            "static int pes_controller_exhibition_single_controller_mode(void) { return 0; }\n"
            "static void prematch_gameplan_load_portraits(uint32_t s) { (void)s; }\n"
            "static void live_gameplan_poll_portraits(void) {}\n"
            "static void scene_runtime_note(const char *area,const char *note) {(void)area;(void)note;}\n"
            "static int pes_controller_gameplan_bench_locked(uint32_t side, uint32_t index) {return 0;}\n"
            "static int pes_controller_story_gameplan_locked(void) {return 0;}\n"
            "#define debugPrintf(...) ((void)0)",
            *[function(hooks, name) for name in (
                "main_menu_2p_team_selector_grade_half_steps",
                "prematch_gameplan_nth_player", "prematch_gameplan_nth_player_const",
                "prematch_gameplan_layout_lane", "prematch_gameplan_reset_side",
                "prematch_gameplan_build_formation_label", "prematch_gameplan_detect_preset")],
            (ROOT / "tests/gameplan_editor_stubs.inc").read_text(),
            *[function(hooks, name) for name in (
                "prematch_gameplan_save_and_refresh", "prematch_gameplan_store_formation",
                "prematch_gameplan_zone_role", "prematch_gameplan_reset_default", "prematch_gameplan_cycle_role",
                "prematch_gameplan_apply_preset", "prematch_gameplan_drag_field",
                "prematch_gameplan_finish_drag", "prematch_gameplan_swap_field",
                "prematch_gameplan_move_field", "prematch_gameplan_process_substitute",
                "prematch_gameplan_process_formation", "exhibition_gameplan_process_pending",
                "pes_controller_custom_prematch_gameplan_input",
                "pes_controller_custom_prematch_gameplan_formation_picker_active",
                "pes_controller_custom_prematch_gameplan_formation_row_count",
                "pes_controller_custom_prematch_gameplan_formation_scroll",
                "pes_controller_custom_prematch_gameplan_formation_option_active",
                "pes_controller_custom_prematch_gameplan_pad_event")],
            "static void production_pad_editor_tick(void) {\n" + pad_tick + "\n}",
            "typedef uint64_t u64;\n"
            "typedef struct { int32_t x, y; } HidAnalogStickState;\n"
            "#define JOYSTICK_MAX 32767\n"
            "enum { HidNpadButton_A=1, HidNpadButton_B=2, HidNpadButton_X=4,\n"
            "HidNpadButton_Y=8, HidNpadButton_Left=16, HidNpadButton_Up=32,\n"
            "HidNpadButton_Right=64, HidNpadButton_Down=128 };",
            re.search(r"typedef enum \{[^}]*\} ControllerProfile;", shim).group(),
            *[function(shim, name) for name in (
                "controller_profile_map_stick", "controller_profile_map_buttons",
                "controller_profile_menu_buttons", "normalize_stick")],
            "typedef float GLfloat;\nstatic int screen_width=1280, screen_height=720;\n"
            '#include "efootball_font_atlas.h"',
            *[function(overlay, name) for name in (
                "efootball_raster_level", "efootball_raster_height",
                "efootball_raster_width", "efootball_raster_advances",
                "measure_efootball_line_mode", "emit_efootball_line_mode",
                "measure_efootball_line", "emit_efootball_line",
                "emit_efootball_name_line", "gameplan_name_focus_seconds")],
            "static uint32_t kickoff_loading_armed, main_menu_2p_transition_kind, main_menu_2p_transition_active;\n"
            "enum { MAIN_MENU_2P_TRANSITION_NONE=0, MAIN_MENU_2P_TRANSITION_VS=2 };",
            '#include "custom_playlist.h"\n'
            'static unsigned playlist_stops;\n'
            'static uint64_t scene_runtime_ms(void) { return mock_now / 1000000u; }\n'
            'void custom_playlist_publish(int scene,uint64_t now) {\n'
            ' (void)now; assert(scene == CUSTOM_PLAYLIST_SCENE_OFF); ++playlist_stops;\n'
            '}',
            function(hooks, "kickoff_loading_reveal"),
            (ROOT / "tests/gameplan_editor_cases.inc").read_text(),
        ])
        cfile = Path(cls.temp.name) / "gameplan-test.c"
        cfile.write_text(source, encoding="utf-8")
        result = subprocess.run(
            [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror=incompatible-pointer-types",
             "-I", str(ROOT / "source"),
             str(cfile), "-lm", "-o", str(cls.exe)],
            capture_output=True, text=True,
        )
        if result.returncode:
            raise AssertionError(result.stdout + result.stderr)

    def run_case(self, case):
        result = subprocess.run([str(self.exe), case], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_tap_selects_without_leaving_field_and_swaps_starters(self):
        self.run_case("tap")

    def test_hold_moves_native_coordinates_and_preserves_other_tactics(self):
        self.run_case("drag")

    def test_live_hold_progresses_on_pad_frames_without_native_child_callbacks(self):
        self.run_case("live-frame-drag")

    def test_bench_selection_survives_held_A_on_field_target(self):
        self.run_case("bench-target-hold")

    def test_bench_hold_navigates_and_drops_on_field_without_coordinate_drag(self):
        self.run_case("bench-drag")

    def test_bench_hold_scrolls_all_29_reserves_and_preserves_field_selection(self):
        self.run_case("bench-scroll")

    def test_two_bench_rows_can_be_swapped_by_tap_or_scrolled_drag_before_match(self):
        self.run_case("bench-reorder")

    def test_dpad_drag_is_time_based_and_clamped(self):
        self.run_case("dpad")

    def test_latched_edges_survive_repeated_polls_and_page_entry(self):
        self.run_case("edges")

    def test_role_changes_field_player_only_and_keeps_one_goalkeeper(self):
        self.run_case("role")

    def test_all_presets_apply_and_cycle_with_correct_roles(self):
        self.run_case("presets")

    def test_horizontal_joycon_buttons_and_stick_use_same_editor_actions(self):
        self.run_case("profiles")

    def test_name_marquee_keeps_font_size_and_clips_inside_glyph_uvs(self):
        self.run_case("names")

    def test_club_stars_follow_visible_average_monotonically(self):
        self.run_case("ratings")

    def test_zone_roles_and_reset_default(self):
        self.run_case("zones")

    def test_compact_formation_scroll_and_active_selection(self):
        self.run_case("popup")

    def test_loading_reveal_is_one_shot_and_preserves_other_transitions(self):
        self.run_case("loading")

    def test_condition_toggle_is_per_side(self):
        self.run_case("condition")

    def test_user_id_underscore_has_visible_baseline_raster_and_advance(self):
        self.run_case("user-id")


if __name__ == "__main__":
    unittest.main()
