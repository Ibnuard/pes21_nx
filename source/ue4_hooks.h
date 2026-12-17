#ifndef __UE4_HOOKS_H__
#define __UE4_HOOKS_H__

#include "so_util.h"
void pes_mini_story_used_shirts(uint32_t team, uint8_t used[100]);
unsigned pes_mini_story_team_rating(uint32_t team);
uint32_t pes_controller_pause_settings_focus(void);
uint32_t pes_controller_pause_settings_count(void);
int pes_controller_pause_settings_editable(uint32_t index);
const char *pes_controller_pause_settings_title(void);
const char *pes_controller_pause_settings_label(uint32_t index);
const char *pes_controller_pause_settings_value(uint32_t index);

#define PES_MOBILE_CONTROL_UNKNOWN 0
#define PES_MOBILE_CONTROL_OFFENSE 1
#define PES_MOBILE_CONTROL_DEFENSE 2

#define PES_VIRTUAL_CURSOR_NONE 0
#define PES_VIRTUAL_CURSOR_GAMEPLAN 1
#define PES_VIRTUAL_CURSOR_PAUSE 2
#define PES_VIRTUAL_CURSOR_HALF_TIME 3
#define PES_VIRTUAL_CURSOR_FULL_TIME 4
#define PES_VIRTUAL_CURSOR_HALF_PREVIEW 5
#define PES_VIRTUAL_CURSOR_TUTORIAL 6
#define PES_VIRTUAL_CURSOR_SET_PIECE_TAKER 7

#define PES_SET_PIECE_SELECTOR_VISIBLE_ROWS 8u

#define PES_REPLAY_FEEDBACK_NONE 0
#define PES_REPLAY_FEEDBACK_SKIP 1
#define PES_REPLAY_FEEDBACK_GOAL_CELEBRATION 2
#define PES_REPLAY_FEEDBACK_B_SKIP 3
#define PES_REPLAY_FEEDBACK_A_SKIP 4

#define PES_SETPLAY_NONE 0u
#define PES_SETPLAY_GOAL_KICK 1u
#define PES_SETPLAY_CORNER 2u
#define PES_SETPLAY_FREE_KICK 3u
#define PES_SETPLAY_THROW_IN 4u
#define PES_SETPLAY_PENALTY 5u

#define PES_SETPLAY_OPTION_TEAM_UP (1u << 0)
#define PES_SETPLAY_OPTION_CAMERA (1u << 1)
#define PES_SETPLAY_OPTION_KICKER (1u << 2)
#define PES_SETPLAY_OPTION_SHORT_CORNER (1u << 3)

// Native ButtonSetplay action identifiers. These are the values stored in
// ButtonSetplay's own action vector, so callers can request an action without
// depending on screen coordinates or the current resolution.
#define PES_SETPLAY_BUTTON_SET_PIECE_TAKER 1u
#define PES_SETPLAY_BUTTON_SELECT_THROWER 2u
#define PES_SETPLAY_BUTTON_SHORT_CORNER 3u
#define PES_SETPLAY_BUTTON_POSITION_SHIFT 4u
#define PES_SETPLAY_BUTTON_SWITCH_VIEW 7u

#define PES_CONTROLLER_SURFACE_NONE 0u
#define PES_CONTROLLER_SURFACE_REPLAY 1u
#define PES_CONTROLLER_SURFACE_GOAL_DEMO 2u
#define PES_CONTROLLER_SURFACE_CINEMATIC 3u

#define PES_GOAL_DEMO_ACTION_NONE 0u
#define PES_GOAL_DEMO_ACTION_SKIP 1u
#define PES_GOAL_DEMO_ACTION_CELEBRATE 2u
#define PES_CONTROLLER_SURFACE_SETPLAY 4u

#define PES_PENALTY_NONE 0u
#define PES_PENALTY_KICKER 1u
#define PES_PENALTY_GOALKEEPER 2u

typedef struct {
  uint32_t generation;
  uint32_t surface;
  uint32_t setplay_context;
  uint32_t setplay_options;
  uint32_t setplay_button_mask;
  uint32_t goal_player;
  uint32_t goal_helper_visible;
  uint32_t replay_feedback;
} PesControllerSnapshot;

// Custom presentation data sourced from the native NamePlateInfo state. The
// native ModelStaminaGauge renderer remains hidden because its Switch draw
// path is not reliable; only the authoritative percentage and player identity
// are forwarded to the overlay.
#define PES_STAMINA_BAR_CAPACITY 2u
typedef struct {
  float x;
  float y;
  float width;
  float height;
  float power;
  uint32_t rgba;
  uint32_t player_no;
  uint32_t side;
  uint32_t portrait_id;
  uint32_t badge;
  uint32_t shirt_number;
  char name[48];
} PesStaminaBarSnapshot;
int pes_controller_match_hud_inplay(void);
int pes_controller_nameplate_ready(void);
void pes_controller_referee_performance_note(void);
uint32_t pes_controller_match_hud_session(void);
#ifdef DEBUG_LOG
void pes_controller_hud_diagnostic(uint32_t overlay_blockers, uint32_t cards,
                                   uint32_t draws, float alpha0, float alpha1);
#endif

// Captured immediately after the custom pause page applies Game Speed. This
// lets the overlay distinguish a UI-only value from the registry/runtime FPS
// actually consumed by the match loop.
typedef struct {
  uint32_t tmpdb_value;
  uint32_t registry_value;
  uint32_t target_fps;
  uint32_t runtime_fps_milli;
  uint32_t apply_count;
} PesGameSpeedDebug;

#define PES_PAUSE_INPUT_UP 1u
#define PES_PAUSE_INPUT_DOWN 2u
#define PES_PAUSE_INPUT_DECIDE 3u
#define PES_PAUSE_INPUT_BACK 4u
#define PES_PAUSE_INPUT_LEFT 5u
#define PES_PAUSE_INPUT_RIGHT 6u
#define PES_PAUSE_INPUT_ROLE 7u
#define PES_PAUSE_INPUT_CONDITION 8u

void install_ue4_hooks(so_module *module);
uint32_t pes_controller_stamina_bars(PesStaminaBarSnapshot *bars,
                                     uint32_t capacity);
void pes_controller_pressure_note(void);
uint64_t pes_controller_portrait_take_ready(uint32_t side);
void pes_controller_hud_request_portrait(uint32_t side, uint32_t portrait_id);
int pes_controller_game_speed_debug(PesGameSpeedDebug *snapshot);
void pes_controller_friend_press_update(int held, uint64_t now_ms);
void ue4_hooks_post_finalize(so_module *module);
void cobra_pad_set_input(uint32_t buttons, int32_t up, int32_t down,
                         int32_t left, int32_t right, int connected);
void cobra_pad_set_native_input(uint32_t buttons,
                                int32_t left_up, int32_t left_down,
                                int32_t left_left, int32_t left_right,
                                int32_t right_up, int32_t right_down,
                                int32_t right_left, int32_t right_right,
                                int connected);
void cobra_pad_set_native_input_for_port(
    uint32_t port, uint32_t buttons,
    int32_t left_up, int32_t left_down,
    int32_t left_left, int32_t left_right,
    int32_t right_up, int32_t right_down,
    int32_t right_left, int32_t right_right,
    int connected);
void cobra_pad_clear_native_inputs(void);
int cobra_pad_prime_native_port(uint32_t port);
void pes_controller_native_hid_connection_update(uint32_t connected_mask);
uint32_t pes_controller_native_hid_connected_mask(void);
int pes_controller_native_pad_lab_active(void);
int pes_controller_native_pad_lab_two_player(void);
uint32_t pes_controller_native_pad_lab_status(void);
uint32_t pes_controller_native_pad_lab_setplay_context(void);
int pes_controller_native_pad_lab_trajectory_enabled(void);

#define PES_NATIVE_LAB_ROUTE_MOBILE_KICK_BRIDGE (1u << 0)
#define PES_NATIVE_LAB_ROUTE_SHORT_PASS (1u << 1)
#define PES_NATIVE_LAB_ROUTE_LONG_PASS (1u << 2)
#define PES_NATIVE_LAB_ROUTE_SHOOT (1u << 3)
#define PES_NATIVE_LAB_ROUTE_GOALKICK_SUPPORT (1u << 4)
#define PES_NATIVE_LAB_ROUTE_CAMERA_STICK (1u << 5)
#define PES_NATIVE_LAB_ROUTE_CORNER_TACTICS (1u << 6)
#define PES_NATIVE_LAB_ROUTE_FREEKICK_TACTICS (1u << 7)
#define PES_NATIVE_LAB_ROUTE_SETPLAY_GUIDE (1u << 8)
#define PES_NATIVE_LAB_ROUTE_THROWIN_AIM (1u << 9)

#define PES_NATIVE_LAB_STOCK_MOBILE_KICK (1u << 0)
#define PES_NATIVE_LAB_STOCK_MOBILE_CAMERA (1u << 1)
#define PES_NATIVE_LAB_STOCK_GOALKICK_SUPPORT (1u << 2)
#define PES_NATIVE_LAB_STOCK_SHORT_CORNER (1u << 3)
#define PES_NATIVE_LAB_STOCK_CORNER_TACTICS (1u << 4)
#define PES_NATIVE_LAB_STOCK_FREEKICK_TACTICS (1u << 5)
#define PES_NATIVE_LAB_STOCK_FREEKICK_POSITION (1u << 6)

#define PES_NATIVE_LAB_EVENT_NONE 0u
#define PES_NATIVE_LAB_EVENT_AIM 1u
#define PES_NATIVE_LAB_EVENT_SHORT_PRESS 2u
#define PES_NATIVE_LAB_EVENT_SHORT_RELEASE 3u
#define PES_NATIVE_LAB_EVENT_LONG_PRESS 4u
#define PES_NATIVE_LAB_EVENT_LONG_RELEASE 5u
#define PES_NATIVE_LAB_EVENT_SHOOT_PRESS 6u
#define PES_NATIVE_LAB_EVENT_SHOOT_RELEASE 7u
#define PES_NATIVE_LAB_EVENT_SUPPORT_RELEASE 8u

typedef struct {
  uint32_t status;
  uint32_t context;
  uint32_t stock_mask;
  uint32_t route_mask;
  uint32_t buttons;
  uint32_t native_keys;
  uint32_t native_power_milli;
  uint32_t native_right_power_milli;
  uint32_t last_event;
  uint32_t last_command;
  int32_t axis_x;
  int32_t axis_y;
  int32_t right_axis_x;
  int32_t right_axis_y;
  uint32_t connected;
  uint32_t connected_mask;
  uint32_t native_sample_mask;
  uint32_t owner_mask;
  uint32_t route_player_mask;
  uint32_t cursor_slots;
  uint32_t input_unit_mask;
  uint32_t accessor_bind_mask;
  uint32_t prime_mask;
  uint32_t setplay_pad;
  uint32_t buttons_p2;
  uint32_t native_keys_p2;
  uint32_t native_power_milli_p2;
  uint32_t native_right_power_milli_p2;
  uint32_t last_event_p2;
  uint32_t last_command_p2;
  int32_t axis_x_p2;
  int32_t axis_y_p2;
  int32_t right_axis_x_p2;
  int32_t right_axis_y_p2;
  uint32_t trajectory_enabled;
  uint32_t gauge_owner_pad;
  uint32_t gauge_power_milli;
  uint32_t gauge_active_mask;
  uint32_t gauge_power_milli_p2;
  uint32_t gauge_anchor_valid_mask;
  int32_t gauge_anchor_x_milli;
  int32_t gauge_anchor_y_milli;
  int32_t gauge_anchor_x_milli_p2;
  int32_t gauge_anchor_y_milli_p2;
} PesNativePadLabDebug;

void pes_controller_native_pad_lab_debug_input(uint32_t port,
                                               uint32_t buttons,
                                               int32_t axis_x,
                                               int32_t axis_y,
                                               int32_t right_axis_x,
                                               int32_t right_axis_y,
                                               int connected);
// Input axes are already rotated for the active horizontal Joy-Con profile.
void pes_controller_native_pad_lab_route_camera_stick(
    uint32_t port, int single_horizontal, int connected, uint32_t *buttons,
    int32_t *x, int32_t *y, int32_t *right_x, int32_t *right_y);
void pes_controller_native_pad_lab_debug_snapshot(
    PesNativePadLabDebug *snapshot);
void pes_controller_native_pad_lab_publish_setplay_context(uint32_t context);
uint32_t pes_mobile_control_context(int *mode);
int pes_mobile_control_active_mode(void);
int pes_controller_replay_active(void);
int pes_controller_replay_goal_active(void);
int pes_controller_goal_demo_active(void);
int pes_controller_goal_demo_player_goal(void);
void pes_controller_goal_demo_request(uint32_t action);
void pes_controller_goal_demo_consume(void);
void pes_controller_cinematic_update(int gameplay_active, int control_mode,
                                     int excluded, uint64_t now_ms);
int pes_controller_cinematic_skip_active(void);
#define PES_CEREMONY_INPUT_NONE 0u
#define PES_CEREMONY_INPUT_LOADING 1u
#define PES_CEREMONY_INPUT_PLAYING 2u
uint32_t pes_controller_ceremony_input_state(void);
int pes_controller_inmatch_tutorial_active(void);
void pes_controller_inmatch_tutorial_play_request(void);
uint32_t pes_controller_penalty_role(void);
uint32_t pes_controller_penalty_role_for_pad(uint32_t pad);
void pes_controller_penalty_touch_owner_set(uint32_t pad, uint32_t role);
int pes_controller_native_penalty_ready(uint32_t pad, uint32_t role);
void pes_controller_surface_snapshot(PesControllerSnapshot *snapshot);
// Read the controller surface last published by the 60 Hz input thread.
// Render code must use this cached form so it does not repeat native lifecycle
// expiry checks and atomic publication work on every eglSwap.
void pes_controller_surface_cached_snapshot(PesControllerSnapshot *snapshot);
void pes_controller_demo_skip_request(void);
void pes_controller_setplay_request(uint32_t button_type,
                                    uint32_t generation);
void pes_controller_setplay_request_for_pad(uint32_t button_type,
                                            uint32_t generation,
                                            uint32_t pad);
// Queue the stock match pause event from a local controller. The request is
// consumed on PauseButton's UE4 update thread so TaskManager is never touched
// from the HID polling thread. The requesting pad remains the owner of the
// pause cursor until the Pause window is destroyed.
void pes_controller_pause_request(void);
void pes_controller_pause_request_for_pad(uint32_t pad);
uint32_t pes_controller_pause_owner_pad(void);
void pes_controller_replay_feedback_set(uint32_t feedback);
uint32_t pes_controller_replay_feedback(void);
uint32_t pes_controller_setplay_context(void);
uint32_t pes_controller_setplay_options(void);
int pes_controller_free_kick_offside(void);
int pes_controller_set_piece_selector_active(void);
uint32_t pes_controller_set_piece_selector_owner_pad(void);
uint32_t pes_controller_set_piece_selector_focus(void);
uint32_t pes_controller_set_piece_selector_count(void);
const char *pes_controller_set_piece_selector_title(void);
const char *pes_controller_set_piece_selector_name(void);
const char *pes_controller_set_piece_selector_foot(void);
const char *pes_controller_set_piece_selector_name_at(uint32_t index);
const char *pes_controller_set_piece_selector_foot_at(uint32_t index);
const char *pes_controller_set_piece_selector_position_at(uint32_t index);
int pes_controller_set_piece_selector_current_at(uint32_t index);
uint32_t pes_controller_set_piece_selector_ability_at(uint32_t index);
uint32_t pes_controller_set_piece_selector_portrait_at(uint32_t index);
void pes_controller_editor_request_portrait(uint32_t side, uint32_t slot, uint32_t id);
void pes_controller_set_piece_selector_move(int direction);
void pes_controller_set_piece_selector_input(uint32_t action);
void pes_controller_pause_back_request(void);
int pes_controller_custom_pause_active(void);
int pes_controller_pause_skin_active(void);
uint32_t pes_controller_pause_skin_focus(void);
int pes_controller_pause_top_menu_confirm_active(void);
uint32_t pes_controller_pause_top_menu_confirm_focus(void);
void pes_controller_custom_pause_input(uint32_t action);
int pes_controller_pause_camera_active(void);
void pes_controller_pause_camera_input(uint32_t action);
int pes_controller_gameplan_pause_route(void);
void pes_controller_result_input(uint32_t action);
void pes_controller_fix_demo_skip_request(void);
int pes_controller_fix_demo_skip_active(void);
int pes_controller_custom_postmatch_active(void);
int pes_controller_result_top_menu_confirm_active(void);
uint32_t pes_controller_result_top_menu_confirm_focus(void);
void pes_controller_custom_postmatch_input(uint32_t action);
// Half/full time result surfaces. 0 = none, 1 = half stats, 2 = half menu,
// 3 = full stats, 4 = full menu. Cards are resolved from the match state.
#define PES_MATCH_RESULT_SURFACE_NONE 0u
#define PES_MATCH_RESULT_SURFACE_HALF_STATS 1u
#define PES_MATCH_RESULT_SURFACE_HALF_MENU 2u
#define PES_MATCH_RESULT_SURFACE_FULL_STATS 3u
#define PES_MATCH_RESULT_SURFACE_FULL_MENU 4u
uint32_t pes_controller_match_result_skin(void);
uint32_t pes_controller_match_result_card_count(void);
const char *pes_controller_match_result_card_label(uint32_t index);
uint32_t pes_controller_match_result_focus(void);
const char *pes_controller_match_result_heading(void);
uint32_t pes_controller_match_result_transition(void);
uint32_t pes_controller_match_result_handoff(void);
#define PES_PREMATCH_GAMEPLAN_PAGE_ROOT 0u
#define PES_PREMATCH_GAMEPLAN_PAGE_SUBSTITUTE 1u
#define PES_PREMATCH_GAMEPLAN_PAGE_FORMATION 2u
#define PES_PREMATCH_GAMEPLAN_PAGE_PRESET 3u
#define PES_PREMATCH_GAMEPLAN_PAGE_POSITIONS 4u
#define PES_PREMATCH_GAMEPLAN_PAGE_TACTIC 5u
#define PES_PREMATCH_GAMEPLAN_ACTION_COUNT 4u
#define PES_PREMATCH_FORMATION_ROW_COUNT 4u
uint32_t pes_controller_custom_prematch_gameplan_formation_picker_active(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_formation_row_count(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_formation_scroll(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_formation_option_active(uint32_t pad, uint32_t row);
#define PES_PREMATCH_GAMEPLAN_POSITION_COUNT 9u
#define PES_PREMATCH_GAMEPLAN_AREA_FIELD 0u
#define PES_PREMATCH_GAMEPLAN_AREA_BENCH 1u
#define PES_GAMEPLAN_PORTRAIT_STORY UINT32_MAX
int pes_controller_custom_prematch_gameplan_active(void);
int pes_controller_story_gameplan_locked(void);
int pes_controller_story_pause_settings_locked(void);
struct MiniStoryPlayer;
int pes_controller_story_gameplan_profile(struct MiniStoryPlayer *player);
int pes_controller_story_spectating(void);
void pes_controller_story_replay_skip_request(void);
void pes_controller_custom_prematch_gameplan_input(uint32_t pad,
                                                    uint32_t action);
// Raw menu samples are kept separate from one-shot navigation actions so a
// held A can become a drag gesture without losing the release edge.
#define PES_GAMEPLAN_BUTTON_UP (1u << 0)
#define PES_GAMEPLAN_BUTTON_DOWN (1u << 1)
#define PES_GAMEPLAN_BUTTON_LEFT (1u << 2)
#define PES_GAMEPLAN_BUTTON_RIGHT (1u << 3)
#define PES_GAMEPLAN_BUTTON_A (1u << 4)
#define PES_GAMEPLAN_BUTTON_B (1u << 5)
#define PES_GAMEPLAN_BUTTON_Y (1u << 6)
#define PES_GAMEPLAN_BUTTON_CONNECTED (1u << 7)
void pes_controller_custom_prematch_gameplan_pad_event(
    uint32_t pad, uint32_t buttons, uint32_t previous_buttons,
    float axis_x, float axis_y);
uint32_t pes_controller_custom_prematch_gameplan_page(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_root_focus(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_field_count(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_bench_count(uint32_t pad);
const char *pes_controller_custom_prematch_gameplan_player_name(
    uint32_t pad, uint32_t starting, uint32_t index);
const char *pes_controller_custom_prematch_gameplan_player_role(
    uint32_t pad, uint32_t starting, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_player_condition(
    uint32_t pad, uint32_t starting, uint32_t index);
int pes_controller_custom_prematch_gameplan_condition_mode(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_player_overall(
    uint32_t pad, uint32_t starting, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_player_portrait_id(
    uint32_t pad, uint32_t starting, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_player_preferred_foot(
    uint32_t pad, uint32_t starting, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_player_shot_power(
    uint32_t pad, uint32_t starting, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_player_pitch_x(
    uint32_t pad, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_player_pitch_y(
    uint32_t pad, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_substitute_area(
    uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_substitute_focus(
    uint32_t pad, uint32_t area);
uint32_t pes_controller_custom_prematch_gameplan_drag_state(uint32_t pad);
int pes_controller_custom_prematch_gameplan_substitute_selected(
    uint32_t pad, uint32_t area, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_formation_focus(
    uint32_t pad);
const char *pes_controller_custom_prematch_gameplan_formation_value(
    uint32_t pad, uint32_t row);
const char *pes_controller_custom_prematch_gameplan_formation_label(
    uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_team_power(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_team_spirit(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_preset_step(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_preset_target_slot(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_preset_focus(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_preset_action(uint32_t pad);
int pes_controller_custom_prematch_gameplan_preset_exists(uint32_t pad,
                                                          uint32_t slot);
const char *pes_controller_custom_prematch_gameplan_preset_status(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_position_focus(
    uint32_t pad);
const char *pes_controller_custom_prematch_gameplan_position_label(
    uint32_t row);
const char *pes_controller_custom_prematch_gameplan_position_value(
    uint32_t pad, uint32_t row);
uint32_t pes_controller_custom_prematch_gameplan_position_portrait_id(uint32_t pad, uint32_t row);
const char *pes_controller_custom_prematch_gameplan_position_role(uint32_t pad, uint32_t row);
int pes_controller_custom_prematch_gameplan_position_picker_active(
    uint32_t pad);
int pes_controller_custom_prematch_gameplan_waiting(uint32_t pad);
uint32_t pes_controller_custom_prematch_gameplan_position_picker_focus(
    uint32_t pad);
int pes_controller_custom_prematch_gameplan_position_picker_assigned(
    uint32_t pad, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_position_picker_count(
    uint32_t pad);
const char *pes_controller_custom_prematch_gameplan_position_picker_name(
    uint32_t pad, uint32_t index);
const char *pes_controller_custom_prematch_gameplan_position_picker_role(
    uint32_t pad, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_position_picker_overall(
    uint32_t pad, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_position_picker_portrait_id(
    uint32_t pad, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_position_picker_preferred_foot(
    uint32_t pad, uint32_t index);
uint32_t pes_controller_custom_prematch_gameplan_position_picker_shot_power(
    uint32_t pad, uint32_t index);
typedef struct {
  uint32_t portrait_id;
  uint32_t byte_count;
  unsigned char bytes[];
} PesPrematchGameplanPortraitPng;
PesPrematchGameplanPortraitPng *
pes_controller_custom_prematch_gameplan_take_portrait_png(uint32_t pad,
                                                           uint32_t index);
void pes_controller_league_request_scorer_portrait(uint32_t slot,
                                                   uint32_t portrait_id);
int pes_controller_menu_active(void);
int pes_controller_gameplan_cursor_active(void);
int pes_controller_virtual_cursor_context(void);
int pes_controller_gameplan_cursor_position(float *normalized_x,
                                             float *normalized_y);
void pes_controller_gameplan_cursor_set(float normalized_x,
                                         float normalized_y);
void pes_controller_result_cursor_clear(void);
uintptr_t pes_match_replay_check_skip_entry(void *replay,
                                            const void *context);
uintptr_t pes_match_goal_demo_update_entry(void *goal_demo,
                                           const void *registry,
                                           void *screen_info,
                                           const void *context);
uintptr_t pes_match_pause_update_entry(void *window, uint32_t pad_status);
uintptr_t pes_match_result_full_entry(void *result, const char *name,
                                      uint32_t modal);
uintptr_t pes_match_result_half_entry(void *result, const char *name,
                                      uint32_t modal);
int pes_main_menu_controller_active(void);
uint32_t pes_main_menu_focus_index(void);
void pes_main_menu_pad_event(uint32_t buttons, uint32_t previous_buttons);
/* Same normalized screen-space axes as Exhibition: negative Y points up. */
void pes_main_menu_pad_axes(float x, float y);
#define PES_2P_TEAM_SELECTOR_PHASE_CLOSED 0u
#define PES_2P_TEAM_SELECTOR_PHASE_LEAGUE 1u
#define PES_2P_TEAM_SELECTOR_PHASE_TEAM 2u
int pes_controller_2p_team_selector_active(void);
int pes_controller_2p_team_selector_exhibition_mode(void);
uint32_t pes_controller_2p_team_selector_active_side(void);
int pes_controller_exhibition_single_controller_mode(void);
uint32_t pes_controller_2p_team_selector_phase(uint32_t pad);
uint32_t pes_controller_2p_team_selector_focus(uint32_t pad);
uint32_t pes_controller_2p_team_selector_scroll(uint32_t pad);
uint32_t pes_controller_2p_team_selector_visible_count(uint32_t pad);
const char *pes_controller_2p_team_selector_title(uint32_t pad);
const char *pes_controller_2p_team_selector_label(uint32_t pad,
                                                  uint32_t index);
uint32_t pes_controller_2p_team_selector_badge(uint32_t pad,
                                                uint32_t index);
uint32_t pes_controller_2p_team_selector_selected_team(uint32_t pad);
int pes_controller_2p_team_selector_confirmed(uint32_t pad);
int pes_controller_2p_team_selector_team_stats(uint32_t pad,
                                               uint32_t *forward,
                                               uint32_t *midfield,
                                               uint32_t *defence,
                                               uint32_t *grade_half_steps);
void pes_controller_2p_team_selector_pad_event(uint32_t pad,
                                               uint32_t buttons,
                                               uint32_t previous_buttons);

#define PES_2P_PREMATCH_HUB_BUTTON_COUNT 5u
uint32_t pes_controller_2p_prematch_hub_button_count(void);
#define PES_2P_PREMATCH_HUB_PAGE_MAIN 0u
#define PES_2P_PREMATCH_HUB_PAGE_KITS 1u
#define PES_2P_PREMATCH_HUB_PAGE_STADIUM 2u
int pes_controller_2p_prematch_hub_active(void);
int pes_controller_exhibition_hub_preview(void);
uint64_t pes_controller_exhibition_hub_preview_key(uint32_t side, uint32_t *line);
int pes_controller_2p_transition_active(void);
uint32_t pes_controller_pause_transition(void);
int pes_controller_gameplan_bench_locked(uint32_t pad, uint32_t index);
#define PES_2P_TRANSITION_NONE 0u
#define PES_2P_TRANSITION_LOADING 1u
#define PES_2P_TRANSITION_VS 2u
uint32_t pes_controller_2p_transition_kind(void);
uint32_t pes_controller_2p_prematch_hub_focus(void);
uint32_t pes_controller_2p_prematch_hub_page(void);
uint32_t pes_controller_2p_prematch_hub_page_focus(void);
int pes_controller_2p_prematch_kit_editing(void);
const char *pes_controller_2p_prematch_hub_team_name(uint32_t side);
uint32_t pes_controller_2p_prematch_hub_badge(uint32_t side);
uint32_t pes_controller_2p_prematch_hub_lineup_count(uint32_t side);
const char *pes_controller_2p_prematch_hub_lineup_name(uint32_t side,
                                                       uint32_t index);
uint32_t pes_controller_2p_prematch_hub_kit_count(uint32_t side);
uint32_t pes_controller_2p_prematch_hub_kit_index(uint32_t side);
uint32_t pes_controller_2p_prematch_hub_kit_number(uint32_t side);
typedef struct {
  uint32_t uniform_id;
  uint32_t byte_count;
  unsigned char bytes[];
} PesUniformPreviewPng;
PesUniformPreviewPng *pes_controller_2p_take_uniform_preview_png(
    uint32_t side);
int pes_controller_2p_native_uniform_preview_active(void);
uint32_t pes_controller_2p_prematch_hub_stadium_index(void);
uint32_t pes_controller_stadium_catalog_count(void);
const char *pes_controller_stadium_catalog_label(uint32_t index);
uint32_t pes_controller_stadium_canary_active(void);
uint32_t pes_controller_stadium_is_day(void);
uint32_t pes_controller_night_lighting_balance_enabled(void);
uint32_t pes_controller_stadium_weather(void);
uint32_t pes_controller_stadium_time_preference(void);
uint32_t pes_controller_stadium_weather_preference(void);
uint32_t pes_controller_stadium_season_preference(void);
uint32_t pes_controller_cloud_shadow_step(void);
uint32_t pes_controller_stadium_season(void);
uint32_t pes_controller_stadium_turf_length(void);
uint32_t pes_controller_stadium_pitch_condition(void);
uint32_t pes_controller_roof_shadow_enabled(void);
uint32_t pes_controller_day_stadium_lite_enabled(void);
int32_t pes_controller_stadium_shadow_cascades(void);
#ifdef PERF_TRACE
uint64_t pes_controller_stadium_perf_key(void);
#endif
void pes_controller_2p_prematch_hub_pad_event(uint32_t pad,
                                               uint32_t buttons,
                                               uint32_t previous_buttons);
void pes_exhibition_search_pad_event(uint32_t buttons,
                                     uint32_t previous_buttons);
int pes_controller_menu_touch_target(float *normalized_x,
                                     float *normalized_y);
int pes_controller_menu_back_target(float *normalized_x,
                                    float *normalized_y);
void pes_controller_menu_back_pressed(void);
void pes_controller_title_ready(void *window);
int pes_controller_selector_rect(float *x, float *y, float *width,
                                 float *height);
int pes_controller_selector_custom_style(void);
int pes_controller_custom_team_popup_active(void);
uint32_t pes_controller_custom_team_popup_scroll(void);
uint32_t pes_controller_custom_team_popup_focus(void);
uint32_t pes_controller_custom_team_popup_visible_count(void);
const char *pes_controller_custom_team_popup_label(uint32_t index);
const char *pes_controller_custom_team_popup_icon(uint32_t index);
uint32_t pes_controller_custom_team_popup_badge(uint32_t index);
const char *pes_controller_custom_team_popup_title(void);
uint32_t pes_controller_custom_team_popup_page(void);
uint32_t pes_controller_custom_team_popup_page_count(void);
int pes_controller_custom_cpu_popup_active(void);
uint32_t pes_controller_custom_cpu_popup_focus(void);
uint32_t pes_controller_custom_cpu_popup_value(void);
uint32_t pes_controller_custom_cpu_popup_count(void);
const char *pes_controller_custom_cpu_popup_label(uint32_t index);
int pes_controller_custom_match_settings_active(void);
#define PES_MATCH_SETTINGS_COUNT 9u
#define PES_MATCH_SETTINGS_ROW_Y 0.165f
#define PES_MATCH_SETTINGS_ROW_STEP 0.075f
// The prematch hub has a taller header than the native settings popup.
#define PES_HUB_MATCH_SETTINGS_ROW_Y 0.195f
#define PES_HUB_MATCH_SETTINGS_ROW_STEP 0.075f
uint32_t pes_controller_custom_match_settings_focus(void);
uint32_t pes_controller_custom_match_settings_count(void);
const char *pes_controller_custom_match_settings_label(uint32_t index);
const char *pes_controller_custom_match_settings_value(uint32_t index);
int pes_controller_custom_video_settings_active(void);
uint32_t pes_controller_custom_video_settings_count(void);
uint32_t pes_controller_custom_video_settings_focus(void);
const char *pes_controller_custom_video_settings_label(uint32_t index);
const char *pes_controller_custom_video_settings_value(uint32_t index);
int pes_controller_custom_info_popup_active(void);
int pes_controller_mini_soccer_rules_active(void);
int pes_controller_pause_stat(uint32_t side, uint32_t row, uint32_t *value);
int pes_controller_pause_score(uint32_t side, uint32_t *value);
int pes_controller_live_gameplan_active(void);
const char *pes_controller_custom_info_popup_title(void);
uint32_t pes_controller_custom_info_popup_line_count(void);
const char *pes_controller_custom_info_popup_line(uint32_t index);
int pes_controller_start_prompt(float *normalized_x, float *normalized_y);
int pes_controller_startup_transition_active(void);
int pes_controller_menu_scroll_request(void);
void pes_controller_menu_tap(float normalized_x, float normalized_y);
int pes_controller_menu_physical_tap(float normalized_x,
                                     float normalized_y);
void pes_controller_menu_physical_swipe(float start_x, float start_y,
                                         float end_x, float end_y);
void pes_exhibition_matchmaking_tap(float normalized_x, float normalized_y);
uintptr_t pes_exhibition_strategy_created_entry(void *strategy_flow,
                                                void *squad_edit);

#endif
