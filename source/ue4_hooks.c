#include "match_preferences.h"
#include "loading_popup.h"
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "aaudio_shim.h"
#include "config.h"
#include "custom_playlist.h"
#include "competition_frontend.h"
#include "mini_soccer.h"
#include "scoreboard_aggregate_policy.h"
#include "prematch_kit_navigation.h"
#include "master_league_frontend.h"
#include "manager_league_dummy.h"
#include "manager_league_client.h"
#include "manager_dev_shortcut.h"
#include "main_menu_layout.h"
#include "exhibition_team_catalog.h"
#include "exhibition_match_identity.h"
#include "exhibition_selection_groups.h"
#include "result_exit_confirm.h"
#include "gameplan_preset.h"
#include "gameplan_native_settings.h"
#include "manager_league_plan.h"
#include "experimental_inter_miami.h"
#include "match_visual_policy.h"
#include "error.h"
#include "so_util.h"
#include "ue4_hooks.h"
#include "corner_tactics.h"
#include "util.h"
#include "loose_cpk.h"
#include "match_environment.h"
#include "stadium_roof_policy.h"
#include "perf_match.h"
#include "near_camera_trace.h"
#include "perf_trace.h"
#include "stadium_view_policy.h"
#include "stadium_v2_camera.h"
#include "experimental_features.h"
#include "scene_runtime_log.h"
#include "stadium_shadow_budget.h"
#include "team_commentary_policy.h"
#include "player_commentary_policy.h"
#include "trophy_audio_policy.h"
#include "runtime_assets.h"
#include "manager_league_audio_runtime.inc"
#include "custom_playlist_native.inc"
#if PES_MINI_SOCCER_EXPERIMENT
static void mini_soccer_players_prepare_match(void);
static int mini_soccer_players_setup_failed(void);
int mini_soccer_pitch_runtime_status(void);
void mini_soccer_pitch_reset_scene(void);
static void mini_soccer_check_setup(void) {
  if (mini_soccer_active() &&
      (mini_soccer_players_setup_failed() || mini_soccer_pitch_runtime_status() < 0))
    fatal_error("MINI SOCCER SETUP FAILED\n\n"
        "The experimental match could not prepare its players or pitch.\n"
        "The match has been stopped. Ordinary modes remain available after restart.\n"
        "See scene-runtime.log for the failed setup check.");
}
#endif
#ifdef DEBUG_LOG
#include "stadium_diagnostic_policy.h"
#endif

#define OBJECT_INITIALIZER_STATE_SLOTS 32
#define OBJECT_INITIALIZER_MAX_ITEMS (1 << 20)

#ifndef PES_NX_VERSION
#define PES_NX_VERSION "0.0.0"
#endif

#ifndef PES_PESDB_RUNTIME_ROSTERS
#define PES_PESDB_RUNTIME_ROSTERS 0
#endif

#ifndef PES_PESDB_AUTHORITATIVE_OVR
#define PES_PESDB_AUTHORITATIVE_OVR 0
#endif

#ifndef PES_PLAYER_MIGRATION_CANARY
#define PES_PLAYER_MIGRATION_CANARY 0
#endif
#ifndef PES_LOOSE_CPK_FULL
#define PES_LOOSE_CPK_FULL 0
#endif
#if PES_LOOSE_CPK_FULL && !PES_PLAYER_MIGRATION_CANARY
#error "Full loose CPK requires the matching player-migration build ID"
#endif

typedef struct {
  void *data;
  int32_t num;
  int32_t max;
} Ue4Array;

typedef struct {
  Ue4Array *array;
  void *data;
  int32_t max;
  uint32_t growths;
} ObjectInitializerArrayState;

// math::Vector3 is a three-float homogeneous aggregate on this AArch64 build.
// Keep the by-value type exact for ModelBase::ProjectPos3DToScreen's ABI.
typedef struct {
  float x;
  float y;
  float z;
} Match2DVector3;

// These native values are returned by value on AArch64. Keeping their exact
// sizes makes the compiler emit the hidden x8 result pointer expected by UE4.
typedef struct {
  uint64_t words[18];
} TmpdbFormationValue;

typedef struct {
  uint8_t bytes[52];
  /* GetMatchPlanSettings clears its native return buffer through byte 55.
   * Only bytes 0..51 are persisted; keep the native trailing storage here. */
  uint8_t native_padding[4];
} TmpdbMatchPlanSettingsValue;

// GetStadiumInitParam returns this POD snapshot through AArch64's x8 result.
typedef struct {
  uint64_t words[21];
} TmpdbStadiumInitParamValue;
_Static_assert(sizeof(TmpdbStadiumInitParamValue) == 0xa8,
               "tmpdb::Stadium InitParam ABI changed");

_Static_assert(sizeof(TmpdbFormationValue) == 144,
               "tmpdb::Formation ABI changed");
_Static_assert(sizeof(TmpdbMatchPlanSettingsValue) == 56,
               "tmpdb::MatchPlanSettings ABI changed");

static ObjectInitializerArrayState object_initializer_states[
    OBJECT_INITIALIZER_STATE_SLOTS];
static void *(*ue4_fmemory_malloc)(uint64_t size, uint32_t alignment);

static void **stadium_console_manager;
static void *(*stadium_find_cvar)(void *, const uint16_t *);
static int (*stadium_cvar_int)(void *);
static uint32_t (*stadium_cvar_flags)(void *);
static void (*stadium_cvar_set)(void *, const uint16_t *, uint32_t);
static uintptr_t stadium_int_cvar_vtable;
static _Alignas(4) uint32_t stadium_shadow_budget_requested;
/* Updated by the existing game-thread CVar check. No render-thread query. */
static _Alignas(4) uint32_t stadium_shadow_observed = UINT32_MAX;
static void stadium_shadow_budget_tick(void);

static StadiumRoofProxies stadium_roof_proxies;
static uintptr_t stadium_roof_proxy_vtable;
static uintptr_t stadium_player_proxy_vtable;
static void *(*stadium_mesh_create_original)(void *component);
static void (*stadium_mesh_destroy_original)(void *proxy);
static void (*stadium_mesh_delete_original)(void *proxy);
static void (*stadium_mesh_path)(const void *object, const void *stop, Ue4Array *out);
static void (*stadium_string_free)(void *data);
uintptr_t stadium_shadow_filter_resume;
extern void pes_stadium_shadow_filter_original(void *packet, const void *bounds,
                                               uint64_t flags, void *scene_info,
                                               const void *proxy);

static void *pes_stadium_mesh_create(void *component) {
  void *proxy = stadium_mesh_create_original(component);
  if (!proxy) return proxy;
  stadium_roof_forget(&stadium_roof_proxies, (uintptr_t)proxy);
  void *mesh = NULL;
  memcpy(&mesh, (const unsigned char *)component + 0x5b0, sizeof(mesh));
  Ue4Array path = {0};
  if (mesh) stadium_mesh_path(mesh, NULL, &path);
  const uint32_t id = path.num <= path.max
                          ? stadium_roof_mesh_id(path.data, path.num) : 0;
  if (path.data) stadium_string_free(path.data);
  if (id) {
    const int tracked = stadium_roof_remember(&stadium_roof_proxies, (uintptr_t)proxy);
    debugPrintf("roof-caster-v4: create mesh=%u proxy=%p tracked=%d day=%u roof=%u\n",
                id, proxy, tracked, pes_controller_stadium_is_day(),
                pes_controller_roof_shadow_enabled());
    (void)tracked;
  }
  return proxy;
}

static void pes_stadium_mesh_destroy(void *proxy) {
  stadium_roof_forget(&stadium_roof_proxies, (uintptr_t)proxy);
  stadium_mesh_destroy_original(proxy);
}

static void pes_stadium_mesh_delete(void *proxy) {
  stadium_roof_forget(&stadium_roof_proxies, (uintptr_t)proxy);
  stadium_mesh_delete_original(proxy);
}

static void pes_stadium_shadow_filter(void *packet, const void *bounds,
                                      uint64_t flags, void *scene_info,
                                      const void *proxy) {
  uintptr_t vtable = 0;
  if (proxy) memcpy(&vtable, proxy, sizeof(vtable));
  const uint32_t tracked = vtable == stadium_roof_proxy_vtable &&
      stadium_roof_contains(&stadium_roof_proxies, (uintptr_t)proxy);
  // High Day's authored roof proxy is evaluated by the receivers directly.
  // Native low-quality ShadowBoard remains the player contact shadow.
  const uint32_t player = stadium_player_proxy_vtable &&
      vtable == stadium_player_proxy_vtable;
  const uint32_t disabled = pes_controller_stadium_is_day() &&
      (player || (tracked && (pes_controller_day_stadium_lite_enabled() ||
                             !pes_controller_roof_shadow_enabled())));
#ifdef PERF_TRACE
  if (tracked) perf_match_roof(disabled);
#endif
#ifdef DEBUG_LOG
  static __thread StadiumDiagnosticGate gate;
  static __thread uint64_t calls, suppressed;
  if (tracked) {
    ++calls;
    suppressed += disabled;
    const uint64_t now = armTicksToNs(armGetSystemTick());
    if (stadium_diagnostic_due(&gate, now, 1, disabled, 2000000000ULL))
      debugPrintf("roof-caster-v4: filter proxy=%p disabled=%u "
                  "calls=%llu suppressed=%llu\n", proxy, disabled,
                  (unsigned long long)calls, (unsigned long long)suppressed);
  }
#endif
  // Filter before insertion into directional whole-scene shadow subjects.
  // IsShadowCast alone is insufficient: this renderer inlines the flag tests.
  if (!disabled)
    pes_stadium_shadow_filter_original(packet, bounds, flags, scene_info, proxy);
}

static _Alignas(8) uint64_t cobra_pad_input;
static _Alignas(4) uint32_t main_menu_screen_axes;
static _Alignas(4) uint32_t cobra_pad_right_input;
static _Alignas(4) uint32_t cobra_pad_connected;
static _Alignas(8) uint64_t cobra_pad_input_p2;
static _Alignas(4) uint32_t cobra_pad_right_input_p2;
static _Alignas(4) uint32_t cobra_pad_connected_p2;
static void *(*cobra_pad_get_pad)(uint32_t pad_no);
static void native_pad_lab_reset(void);
static void native_pad_lab_enable_exhibition(void);
static uintptr_t cobra_pad_update_resume;
static uintptr_t mobile_screen_tap_entry_resume;
static uintptr_t exhibition_flow_create_resume;
static uintptr_t exhibition_tutorial_main_resume;
static uintptr_t exhibition_strategy_main_resume;
static uintptr_t exhibition_strategy_created_resume;
static uintptr_t exhibition_training_touch_resume;
static uintptr_t exhibition_training_list_resume;
static uintptr_t exhibition_training_child_resume;
static uintptr_t exhibition_training_footer_resume;
static uintptr_t exhibition_filter_teams_resume;
static uintptr_t exhibition_string_get_resume;
static uintptr_t exhibition_search_post_resume;
static uintptr_t exhibition_search_user_name_resume;
static uintptr_t exhibition_search_task_ready_resume;
static uintptr_t match_replay_check_skip_resume;
static uintptr_t match_goal_demo_update_resume;
uintptr_t match_goal_demo_init_resume;
uintptr_t match_pause_update_resume;
static uintptr_t match_pause_d1_resume;
static uintptr_t match_pause_d0_resume;
uintptr_t pes_match_pause_destructor_slot;
uintptr_t pes_match_squad_edit_update_resume;
uintptr_t pes_match_team_stats_update_resume;
uintptr_t pes_match_team_stats_debug_aging_get_state;
static uintptr_t match_result_full_resume;
static uintptr_t match_result_half_resume;
static uintptr_t match_result_half_update_resume;
static uintptr_t match_tutorial_guide_update_resume;
static uintptr_t match_flow_check_skip_fix_demo_resume;
static uintptr_t exhibition_match_setup_data_resume;
static uintptr_t ue4_tickrate_resume;
uintptr_t pes_virtual_pad_update_resume;
uintptr_t pes_main_menu_graphics_d1_resume;
uintptr_t pes_main_menu_graphics_d0_resume;
uintptr_t pes_match_cursor_info_from_tmpdb_resume;
uintptr_t pes_main_menu_graphics_destructor_page;
uintptr_t pes_main_menu_graphics_d0_page;
static void **exhibition_flow_listener_instance;
static void (*exhibition_flow_direct_set)(void *transition,
                                           const char *flow_name);
static void *(*exhibition_matchplan_get_instance)(void);
static void *(*exhibition_matchplan_create_instance)(void);
static void (*exhibition_matchplan_setup_team)(void *data,
                                                const uint32_t *team_id,
                                                uint32_t home_away);
static void (*exhibition_matchplan_setup_tmpdb)(void *data);
static void (*exhibition_matchplan_common_init)(void *common);
static void (*exhibition_matchplan_additional_construct)(void *additional);
static void (*exhibition_squad_edit_begin_mode)(uint32_t mode, uint32_t side);
static void (*exhibition_matchplan_update_tmpdb)(void *data);
static void (*exhibition_matchplan_set_pad_port)(void *data,
                                                 uint32_t home_away,
                                                 uint32_t pad_port);
static uint32_t (*exhibition_matchplan_get_pad_port)(const void *data,
                                                     uint32_t home_away);
static void (*exhibition_set_team)(const uint32_t *team_id,
                                   uint32_t home_away,
                                   uint32_t preserve_player_data);
static void (*exhibition_check_uniform)(const uint32_t *home_team_id,
                                        const uint32_t *away_team_id,
                                        uint32_t unused);
static void *(*exhibition_commonwork_get_team)(const void *common_work,
                                               const uint32_t *team_id);
static uint32_t (*exhibition_get_valid_uniform_regulation)(
    const uint32_t *team_id);
static uint32_t (*exhibition_uniform_get_index)(const void *uniform,
                                                uint32_t regulation,
                                                uint32_t type,
                                                uint32_t kind);
static uint32_t (*exhibition_match_get_uni_id)(const void *match,
                                               uint32_t home_away);
static void (*exhibition_match_set_uni_id)(void *match,
                                            uint32_t home_away,
                                            uint32_t uniform_id);
static const uint32_t *(*exhibition_match_get_extra_uniform_list)(
    void *match, const uint32_t *home_away, const uint32_t *index);
static void *(*exhibition_tmpdb_manager_get_instance)(void);
static void *(*exhibition_tmpdb_match_get_team)(void *match,
                                                 const uint32_t *home_away);
static void (*exhibition_tmpdb_match_set_user_id)(void *match,
                                                   uint32_t home_away,
                                                   uint32_t user_id);
static void *(*exhibition_online_parameter_get_instance)(void);
static uint32_t (*exhibition_parameter_common_get_user_id)(void *common);
static uint32_t (*exhibition_get_match_my_side)(void);
static void *(*exhibition_commonwork_update_team)(void *common_work,
                                                   const uint32_t *team_id);
static void *(*exhibition_commonwork_update_coach)(void *common_work,
                                                 const uint64_t *coach_id);
static void *(*exhibition_commonwork_update_player)(void *common_work,
                                                     uint64_t player_id);
static uint64_t (*exhibition_get_player_id_by_unique_id)(
    const uint32_t *unique_id);
static void *(*exhibition_squad_edit_get_squad_data)(void *squad_edit,
                                                      uint32_t home_away);
static void (*exhibition_squad_edit_set_my_side)(void *squad_edit,
                                                  const uint32_t *home_away);
static uint32_t (*exhibition_squad_edit_get_my_side)(
    const void *squad_edit);
static uint32_t (*exhibition_squad_data_get_player_count)(void *squad_data);
static void *(*exhibition_squad_data_get_player_by_index)(
    void *squad_data, const uint32_t *index);
static void (*exhibition_squad_edit_update_player)(
    void *squad_edit, const void *player_id, const void *player,
    uint32_t parameter_type);
static uint32_t (*exhibition_get_player_overall)(
    const void *player, const uint32_t *position, uint32_t condition);
static uint32_t (*exhibition_get_position_overall)(
    const uint32_t *team_id, uint32_t broad_role);
static float (*exhibition_overall_to_grade)(uint32_t overall);
static void (*exhibition_set_test_match_team_id)(uint32_t team_id);
static void (*exhibition_set_test_match_cpu_level)(uint32_t level);
static uint32_t (*exhibition_get_test_match_cpu_level)(void);
static uint32_t (*exhibition_match_get_match_level)(const void *match);
static void (*exhibition_match_set_match_level)(void *match, uint32_t level);
static uint32_t (*exhibition_match_get_time_zone)(const void *match);
static TmpdbStadiumInitParamValue (*exhibition_match_get_stadium_init)(const void *match);
static void (*exhibition_match_set_stadium_init)(void *match, const TmpdbStadiumInitParamValue *value);
static void (*exhibition_match_set_time_zone)(void *match,
                                               uint32_t time_zone);
static uint32_t (*exhibition_match_get_match_time)(const void *match);
static void (*exhibition_match_set_match_time)(void *match,
                                                uint32_t minutes);
static uint32_t (*exhibition_match_is_ex)(const void *match);
static void (*exhibition_match_set_ex)(void *match, uint32_t enabled);
static uint32_t (*exhibition_match_is_pk)(const void *match);
static void (*exhibition_match_set_pk)(void *match, uint32_t enabled);
static void (*exhibition_match_set_leg_type)(void *match,
                                            const uint32_t *leg_type);
static void (*exhibition_match_set_first_leg_score)(void *match,
                                                     uint32_t home_away,
                                                     uint8_t goals);
static void (*exhibition_match_set_away_goal)(void *match, uint32_t enabled);
static void (*exhibition_match_set_ex_away_goal)(void *match,
                                                 uint32_t enabled);
static void (*exhibition_match_set_weather)(void *match, uint32_t weather);
static void (*exhibition_match_set_season)(void *match, uint32_t season);
static void (*exhibition_match_set_turf_length)(void *match, uint32_t turf_length);
static void (*exhibition_match_set_pitch_condition)(void *match, uint32_t pitch_condition);
static void (*exhibition_match_set_ball_id)(void *match, uint16_t ball_id);
static void (*exhibition_match_set_injury)(void *match, const uint8_t *injury);
static void (*exhibition_match_set_max_substitutions)(void *match, uint8_t max_subs);
static void (*exhibition_match_set_max_extra_substitutions)(void *match, uint8_t max_extra);
static void (*exhibition_match_set_condition_setting)(void *match,
                                                       uint32_t home_away,
                                                       uint32_t setting);
static void (*exhibition_setup_random_condition)(const uint32_t *team_id,
                                                 uint32_t setting,
                                                 uint32_t boosted,
                                                 uint32_t force_normal);
static void (*exhibition_competition_set_var)(void *competition, uint32_t var_enabled);
static void *(*exhibition_commonwork_get_competition)(void *common_work, uint16_t id);
static void (*match_pause_pad_event_back)(void *window);
static int (*matchplan_squad_load)(void);
static int (*matchplan_squad_save)(void);
static uint32_t (*matchplan_common_get_member_id)(const void *common,
                                                  uint32_t order_no);
static uint32_t (*matchplan_common_get_player_num)(const void *common);
static void (*matchplan_common_set_member_id)(void *common,
                                               uint32_t order, uint32_t member);
static void (*matchplan_common_set_match_order)(void *common);
static uint32_t (*exhibition_common_get_crypt_key)(void);
static void *(*match_squad_data_copy_assign)(void *destination,
                                             const void *source);
static void *(*match_squad_data_get_tmpdb_player)(void *squad_data,
                                                   const void *player_id);
static const char *(*match_tmpdb_player_get_name)(const void *player);
static uint32_t (*match_tmpdb_player_get_data)(const void *player,
                                                uint32_t key,
                                                uint32_t *value);
static uint32_t (*match_tmpdb_get_analyze_parameter)(const void *player,
                                                      uint32_t kind);
static uint32_t (*match_player_id_without_data_flag)(uint32_t player_id);
static const void *(*match_global_registry_get_team_ai_info)(
    const void *registry, uint32_t side);
static uint32_t (*match_team_parameter_get_role)(
    const void *team_parameter, uint32_t order_no, uint32_t formation_type,
    uint32_t tactics_plan_kind);

static uint32_t exhibition_player_overall(const void *player,
                                          const uint32_t *position,
                                          uint32_t condition);
static int exhibition_pesdb_team_rating(uint32_t team_id, uint32_t *forward,
                                        uint32_t *midfield,
                                        uint32_t *defence);
static uint32_t (*match_squad_data_get_order_no)(void *squad_data,
                                                 const void *player_id);
static uint32_t (*match_squad_data_get_member_id)(void *squad_data,
                                                   const void *player_id);
static uint32_t (*match_squad_data_is_starting)(void *squad_data,
                                                const void *player_id);
static void (*match_swap_member_info_construct)(void *info,
                                                 uint32_t order_no,
                                                 uint32_t member_id,
                                                 const void *player_id);
static void (*match_replace_squad_player)(void *squad_data,
                                          const void *first,
                                          const void *second);
static uint32_t (*match_squad_data_get_tactics)(void *squad_data);
static void (*match_squad_data_set_tactics)(void *squad_data,
                                             uint32_t tactics);
static void (*match_squad_data_set_formation)(
    void *squad_data, uint32_t tactics, const void *formation);
static void *(*match_formation_copy_assign)(void *destination, const void *source);
static TmpdbFormationValue (*match_squad_data_get_formation)(
    const void *squad_data, uint32_t tactics);
static const uint8_t *(*match_formation_get_position)(
    const void *formation, uint32_t order_no, uint32_t phase);
static uint32_t (*match_formation_get_role)(const void *formation,
                                             uint32_t order_no,
                                             uint32_t phase);
static uint32_t (*match_squad_data_get_player_role_position)(
    const void *squad_data, uint32_t member_id, const void *player_id,
    const uint32_t *tactics);
// The native setter omits PlayerId; its fourth argument is the tactics pointer.
static void (*match_squad_data_set_player_role_position)(
    void *squad_data, uint32_t role, uint32_t member_id,
    const uint32_t *tactics);
static void (*match_formation_set_position)(void *formation, uint32_t order_no,
                                            const void *position,
                                            uint32_t phase);
static void (*match_formation_set_role)(void *formation, uint32_t order_no,
                                        uint32_t role, uint32_t phase);
static uint32_t (*match_squad_data_get_team_power)(
    const void *squad_data);
static float (*match_squad_data_calc_chemistry)(
    const void *squad_data, const uint32_t *tactics);
static void (*match_squad_data_copy_construct)(void *destination,
                                                const void *source);
static void (*match_squad_data_destruct)(void *squad_data);
static TmpdbMatchPlanSettingsValue (*match_squad_data_get_settings)(
    const void *squad_data);
static void (*match_squad_data_set_settings)(
    void *squad_data, const TmpdbMatchPlanSettingsValue *settings);
static void (*match_squad_data_set_captain)(void *squad_data,
                                             uint32_t member_id);
static void (*match_squad_data_set_piece_taker)(void *squad_data,
                                                 uint32_t kind,
                                                 uint32_t member_id);
static void (*match_squad_data_set_attacker)(void *squad_data,
                                              uint32_t slot,
                                              uint32_t member_id);
static void (*match_pause_camera_footer)(void *window, uint32_t footer_key);
static uint32_t (*match_pause_camera_update_original)(void *window,
                                                       uint32_t pad_status);
static void (*match_result_exec_event_decide)(void *window,
                                               const void *event_name);
static void (*match_result_footer_touch)(void *window, uint32_t footer_key);
static void (*match_stats_footer_touch)(void *window, uint32_t footer_key);
static int (*match_stats_init_original)(void *window);
static void (*match_half_exec_event_decide)(void *window, const void *name);
static void (*match_result_control_wait)(void *window, int waiting);
static uint32_t match_result_extra_time_started;
static void (*match_result_update_original)(void *window);
static void **match_listener_instance;
#ifdef DEBUG_LOG
// Read-only Cup ceremony probe. The mobile target's Cup scene database is
// absent, so this records the real ending-demo IDs instead of forcing one.
static void (*cup_3d_probe_ending_original)(void *listener,
                                            const void *context);
static void *(*cup_3d_probe_create_original)(uint32_t scene_id,
                                              uint32_t side);
static void *(*cup_3d_probe_result_create_original)(uint32_t scene_id,
                                                     uint32_t side);
static uint32_t cup_3d_probe_ending_calls;
static uint32_t cup_3d_probe_create_calls;
static uint32_t cup_3d_probe_result_create_calls;
static uint32_t cup_3d_probe_demo_edges;
static __thread uint32_t cup_3d_probe_in_ending;
#endif
static const float *(*match_ball_info_get_trans)(const void *ball_info);
static uint32_t (*match_goal_demo_get_goal_side)(const void *registry);
static uint32_t (*match_goal_demo_is_cpu_goal)(void *goal_demo,
                                               const void *registry);
static void *(*match_global_registry_get_instance)(void);
static const void *(*match_global_registry_get_player_move)(
    const void *registry, uint32_t player_no);
static uint32_t (*match_cursor_is_user_control_team)(
    const void *cursor_info, uint32_t home_away, uint32_t cursor_change_type);
static uint32_t (*match_goalkick_main_original)(void *unit,
                                                const void *input,
                                                uint32_t kind);
static uint32_t (*match_corner_main_original)(void *unit,
                                              const void *input,
                                              uint32_t kind);
static uint32_t (*match_freekick_main_original)(void *unit,
                                                 const void *input,
                                                 uint32_t kind);
static uint32_t (*match_freekick_is_disp_original)(const void *unit);
static uint32_t (*match_kicker_select_main_original)(void *unit,
                                                     const void *input,
                                                     uint32_t kind);
static uint32_t (*match_kicker_select_is_disp_enable)(const void *input);
static uint32_t (*match_goal_demo_pad_main_original)(void *unit,
                                                     const void *input,
                                                     uint32_t kind);
static void (*match_goal_button_update_original)(void *window);
static uint32_t (*match_goal_button_need_disp_original)(void *window);
static uint32_t (*match_scoreboard_need_disp_original)(void *screen);
static void (*match_pause_button_update_original)(void *window);
static void *(*match_task_manager_get_instance)(void);
static void (*match_task_manager_push_msg_event)(void *manager,
                                                  uint32_t message,
                                                  const void *payload);
static uint32_t match_pause_request_pending;
static uint32_t match_pause_owner_pad = UINT32_MAX;
static uint32_t (*match_penalty_kicker_main_original)(void *unit,
                                                       const void *input,
                                                       uint32_t kind);
static uint32_t (*match_penalty_goalkeeper_main_original)(void *unit,
                                                           const void *input,
                                                           uint32_t kind);
static uint32_t (*match_penalty_goalkeeper_move_main_original)(
    void *unit, const void *input, uint32_t kind);
static void (*match_inmatch_tutorial_update_original)(void *window);
static void (*match_inmatch_tutorial_footer_touch)(void *window,
                                                    uint32_t footer_key);
static uint32_t (*match_inmatch_tutorial_is_explaining)(const void *window);
static uint32_t (*match_window_get_pad_key_active)(const void *window,
                                                   uint32_t key);
static uint32_t (*match_replay_mode_init_original)(void *replay,
                                                   const void *context);
static uint32_t (*match_replay_mode_main_original)(void *replay,
                                                   const void *context);
static uint32_t (*match_replay_mode_end_original)(void *replay,
                                                  const void *context);
static inline void referee_probe_replay_enter(void *replay);
static inline void referee_probe_replay_end(void *replay);
static uint32_t (*match_demo_skip_main_original)(void *unit,
                                                 const void *input,
                                                 uint32_t kind);
static uint32_t (*match_outofplay_skip_main_original)(void *unit,
                                                      const void *input,
                                                      uint32_t kind);
static uint32_t (*match_button_setplay_need_disp_original)(void *window);
static void (*match_button_setplay_update_original)(void *window);
static void (*match_button_setplay_touch_sub_original)(
    void *window, const void *touch_info);
static void (*match_action_button_pad_event_touch)(void *window,
                                                   const void *touch_info);
static float (*match_action_button_get_disable_timer)(void *window,
                                                       uint32_t button_type);
static uint32_t (*match_setplay_camera_main_original)(
    void *unit, const void *input, uint32_t kind);
static void *(*match_global_registry_get_order_info)(const void *registry,
                                                     uint32_t side);
static uint32_t (*match_order_info_get_member_id)(const void *order_info,
                                                   uint32_t order_no);
static const void *(*match_tmpdb_match_get_player)(
    const void *match, const uint32_t *side, const uint32_t *member_id);
static void (*match_window_set_se)(void *window, uint32_t sound_id);
static void (*match_fix_demo_skip)(void);
static void *(*exhibition_match_setting_create_child)(
    const void *name, const uint8_t *enabled);
static uint32_t (*exhibition_is_test_match_original)(void);
static void *(*exhibition_status_get_instance)(void);
static void (*exhibition_status_set_game_mode)(void *status, uint32_t mode);
static void (*exhibition_set_pad_key_kind)(void *window, uint32_t key,
                                           uint32_t enabled);
static void (*exhibition_set_pad_key_string)(void *window, uint32_t key,
                                             uint32_t string_id);
static void (*exhibition_set_pad_key_active)(void *window, uint32_t key,
                                             uint32_t enabled);
static void (*exhibition_search_update_disp)(void *window);
static void (*exhibition_search_update_team_info)(void *window,
                                                   const uint32_t *side);
static void *(*exhibition_window_get_window)(void *window);
static int32_t (*match_node_set_alpha)(void *node, float alpha);
static void *(*match_setplay_get_root)(void *window);
static void (*match_visual_model_action_original)(void *manager);
static void (*match_visual_model_set_disp)(void *model, uint32_t visible);
static uint32_t (*match_cursor_name_get_position_original)(
    void *model, uint32_t index, Match2DVector3 *position);
static void (*match_model_project_pos_3d_to_screen)(
    void *model, Match2DVector3 position, float *screen_x, float *screen_y);
static float (*match_projection_display_width)(void);
static float (*match_projection_display_height)(void);
static uint32_t (*match_utility_info_is_inplay_time)(const void *info);
static uint32_t (*match_hud_uniform_number)(const void *player_id,
                                           const uint32_t *team_id);
static uint32_t (*match_hud_resolve_shirt_number)(uint32_t team_id,
                                                  uint32_t unique_id);
static const void *(*match_hud_get_player_info)(const void *registry, uint32_t player_no);
static uint32_t (*match_hud_get_stamina_percentage)(const void *player);
static void *(*exhibition_holder_get_duplicate)(void *holder,
                                                 uint32_t index);
static void (*exhibition_node_set_visible)(void *node, uint32_t visible,
                                            uint32_t flags);
static void (*exhibition_text_set_string)(void *text, const void *string);
static void (*exhibition_emblem_set_team)(void *emblem,
                                          const uint32_t *team_id,
                                          uint32_t use_nation,
                                          uint32_t symbol_type,
                                          uint32_t unused,
                                          uint32_t symbol_color);
static void (*exhibition_search_footer_original)(void *window, uint32_t key);
static void (*exhibition_search_touch_original)(void *window,
                                                 const void *touch_info);
static void *(*exhibition_team_select_create_child)(const void *name,
                                                     uint32_t unused,
                                                     void *parent,
                                                     uint32_t team_id,
                                                     uint32_t a,
                                                     uint32_t b,
                                                     uint32_t c);
static void (*exhibition_task_add_unit)(void *parent, void *child);
static void *(*exhibition_match_select_uniform_create)(
    const void *name, const uint8_t *modal, uint32_t match_mode);
static void (*exhibition_match_select_uniform_set_id)(
    void *window, uint32_t home_away, const uint32_t *uniform_id);
static void (*exhibition_match_select_uniform_touch)(
    void *window, const void *touch_info);
static void (*exhibition_uniform_view_footer_touch)(void *window,
                                                     uint32_t footer_key);
static uint32_t (*exhibition_window_get_page_no_by_name)(
    const void *window, const char *page_name);
static void (*exhibition_window_set_scroll_page_top_index)(
    void *window, uint32_t page_no, uint32_t index);
static void *(*exhibition_sys_file_create)(const char *path, int mode);
static uint32_t (*exhibition_sys_file_sync_read)(void *file);
static int (*exhibition_sys_file_exists)(const char *path);
static void (*exhibition_sys_file_read_start)(void *file);
static int (*exhibition_sys_file_busy)(void *file);
static int (*exhibition_sys_file_error)(void *file);
static void (*exhibition_sys_file_error_stop)(void *file, int stop);
static void (*exhibition_sys_file_post_wait)(void *file, int wait);
static void *(*exhibition_sys_file_get_body)(void *file);
static size_t (*exhibition_sys_file_get_size)(void *file);
static void (*exhibition_sys_file_release)(void *file);
static void (*exhibition_setup_usable_teams)(void);
static void (*exhibition_team_select_set_usable)(void *selector,
                                                  uint32_t enabled);
static void (*exhibition_training_footer_original)(void *window,
                                                    uint32_t key);
static uint32_t (*exhibition_strategy_update_original)(void *window,
                                                        uint32_t pad_status);
static void (*exhibition_strategy_footer_original)(void *window,
                                                    uint32_t key);
static const void *(*exhibition_user_info_get_name)(void *user_info);
static void *(*exhibition_parameter_get_instance)(uint32_t create);
static void (*exhibition_parameter_myclub_create_work)(void *myclub);
static void (*main_menu_choice_set_active)(void *choice, uint32_t active,
                                           uint32_t reaction,
                                           uint32_t flags);
static void *(*main_menu_graphics_create)(const void *name,
                                          const uint8_t *modal);
static uint32_t (*main_menu_save_graphics_quality)(uint32_t quality);
static uint32_t (*main_menu_get_graphics_quality)(void);
static uint32_t (*main_menu_save_frame_rate)(uint32_t mode);
static void (*main_menu_set_frame_rate_mode)(uint32_t mode);
static uint32_t (*main_menu_get_frame_rate_mode)(void);
static void *(*main_menu_get_ue_bridge)(void);
static uintptr_t main_menu_selected_resume;
static void *main_menu_tiles[4];
static void *main_menu_match_page;
static uint32_t main_menu_focus_index;
static uint32_t main_menu_focus_direction;
static uint64_t main_menu_focus_started_ms;
static uint64_t main_menu_focus_repeat_ms;
static int main_menu_focus_painted;
static const char *main_menu_titles[4] = {
    "Match", "Credits", "Modes", "Settings"};
static const char *main_menu_descriptions[4] = {
    "Exhibition and 2P", "Credits and support", "Cup, League, Master League",
    "Graphics and FPS"};

static uint32_t main_menu_native_to_visual(uint32_t native_index) {
  return nx_menu_visual(native_index);
}

static uint32_t main_menu_visual_to_native(uint32_t visual_index) {
  return nx_menu_native(visual_index);
}
static uint32_t (*mobile_is_mode_offense)(const void *control_mode);
static uint32_t (*mobile_is_mode_defense)(const void *control_mode);
static void (*virtual_pad_set_color)(void *movie_clip, float red, float green,
                                     float blue, float alpha);
static _Alignas(4) uint32_t mobile_control_mode;
static _Alignas(4) uint32_t mobile_control_generation;
static _Alignas(8) uint64_t mobile_control_seen_tick;
static uint64_t cobra_pad_last_applied = UINT64_MAX;
static unsigned int cobra_pad_apply_log_count;
static unsigned int cursor_pad_log_count;
static unsigned int real_pad_log_count;
static unsigned int mobile_context_log_count;
static unsigned int exhibition_flow_log_count;
static void *(*sound_file_binder_get_instance)(void);
static int32_t (*sound_file_binder_attach_sound_cpk)(void *binder);
static uint32_t (*sound_file_binder_is_ready)(void *binder);
static _Alignas(4) uint32_t commentary_sound_cpk_state;

// The mobile binary hardcodes the commentary ACB namespace as cpk_snd/xxx,
// while its AWB path can inherit an unsupported sound-language sentinel. This
// port currently ships the English dt510/dt530 pack, so keep loading and match
// settings on English.
static uint32_t pes_sound_language_english(void) {
  return 0;
}

static const char *pes_sound_language_name_english(uint32_t language) {
  (void)language;
  return "eng";
}

static void pes_attach_commentary_sound_cpk(void) {
  if (commentary_sound_cpk_state != 0)
    return;

  commentary_sound_cpk_state = 1;
  void *binder = sound_file_binder_get_instance();
  if (!binder) {
    commentary_sound_cpk_state = 0;
    return;
  }

  sound_file_binder_attach_sound_cpk(binder);
  for (uint32_t attempt = 0; attempt < 5000; attempt++) {
    if (sound_file_binder_is_ready(binder)) {
      // Advance the game's attach state once more for its error/version checks.
      sound_file_binder_attach_sound_cpk(binder);
      commentary_sound_cpk_state = 2;
#ifdef DEBUG_LOG
      debugPrintf("sound: AttachSoundCpk binder ready after %u attempts\n",
                  attempt + 1);
#endif
      return;
    }
    svcSleepThread(1000000LL);
  }

  commentary_sound_cpk_state = 0;
#ifdef DEBUG_LOG
  debugPrintf("sound: AttachSoundCpk timed out\n");
#endif
}

static int32_t pes_sound_language_string3_english(char *language,
                                                   uint32_t uppercase) {
  if (!language)
    return -1;

  if (!uppercase)
    pes_attach_commentary_sound_cpk();

  language[0] = uppercase ? 'E' : 'e';
  language[1] = uppercase ? 'N' : 'n';
  language[2] = uppercase ? 'G' : 'g';
  language[3] = '\0';
#ifdef DEBUG_LOG
  debugPrintf("sound: forced sound language=%s uppercase=%u\n", language,
              uppercase);
#endif
  return 0;
}

static int32_t (*sound_cri_bind_cpk_original)(void *, void *, const char *,
                                            void *, int32_t, uint32_t *);

static int32_t pes_runtime_cri_bind_cpk(
    void *binder, void *source_binder, const char *path, void *work,
    int32_t work_size, uint32_t *bind_id) {
  const char *loose = source_binder ? pes_loose_cpk_path(path) : NULL;
  const int32_t result = sound_cri_bind_cpk_original(
      binder, loose ? NULL : source_binder, loose ? loose : path,
      work, work_size, bind_id);
  if (loose) {
    debugPrintf("loose-cpk: bind %s -> %s result=%d bind=%u\n",
                path, loose, result, bind_id ? *bind_id : 0);
    if (result != 0)
      fatal_error("Loose CPK mount failed: %s (%d)", loose, result);
  }
  return result;
}

static uint32_t pes_use_commentary_enabled(void) {
  return 1;
}

static uint32_t team_commentary_indonesia_slot;
static uint32_t player_commentary_enabled;
static void (*sound_team_name_label_original)(
    const void *, char *, const uint32_t *, const uint32_t *, const uint32_t *,
    uint32_t, uint32_t, const uint32_t *, const uint32_t *);
static int32_t (*sound_mount_data_original)(void *acb_data, uint32_t acb_size,
    void *binder, const char *awb_path, uint16_t mount_flags,
    uint16_t search_flags, int16_t *mount_id);
static int32_t (*sound_unmount_data_original)(int16_t mount_id);
static int32_t (*sound_hca_decode_header_original)(void *, const void *, int64_t,
    const void *, int64_t, int64_t *);
static int32_t (*sound_hca_set_decryption_table)(void *, const void *, int64_t);

/* Only the commentary label ID changes. The native team/roster ID remains
 * 1164. Missing context-specific Indonesia cues use the native missing-label
 * path, never a fallback to an Israel recording. Edited name IDs are separate. */
static void pes_sound_team_name_label(
    const void *creator, char *label, const uint32_t *capacity,
    const uint32_t *side, const uint32_t *team_id, uint32_t licensed,
    uint32_t edited, const uint32_t *type, const uint32_t *variation) {
  const uint32_t name_id = team_id
      ? team_commentary_name_id(*team_id, team_commentary_indonesia_slot, edited)
      : 0u;
  sound_team_name_label_original(creator, label, capacity, side,
      team_id && name_id != *team_id ? &name_id : team_id,
      licensed, edited, type, variation);
}

/* CRI keeps writable work areas inside a mounted ACB. Each mount owns a fresh
 * replacement until the native unmount succeeds, including overlapping loads. */
typedef struct {
  const PcBankCatalog *catalog;
  uint64_t generation;
  PcBankResult bank;
  PcLookupSnapshot lookup;
} PlayerCommentaryMountedPolicy;

typedef struct {
  void *data;
  int16_t id;
  uint32_t state; /* 0=free, 1=reserved, 2=mounted */
  PlayerCommentaryMountedPolicy roster;
} TeamCommentaryMount;
static TeamCommentaryMount team_commentary_mounts[4];
static TeamCommentaryMount player_commentary_mounts[4];
/* Metadata is fixed-size and owned by the same slot as the writable ACB.
 * Never hold this lock across a native call, allocation, I/O or decoder call. */
static unsigned char player_commentary_policy_lock;
static void player_commentary_policy_enter(void) {
  while (__atomic_test_and_set(&player_commentary_policy_lock, __ATOMIC_ACQUIRE)) {}
}
static void player_commentary_policy_leave(void) {
  __atomic_clear(&player_commentary_policy_lock, __ATOMIC_RELEASE);
}
static void *(*player_commentary_roster_clone_for_mount)(
    const void *, uint32_t, PlayerCommentaryMountedPolicy *, uint32_t *, void **);
static void (*player_commentary_roster_mount_observe)(void *, int16_t, unsigned);
static void player_commentary_roster_retire(TeamCommentaryMount *slot) {
  player_commentary_policy_enter();
  memset(&slot->roster, 0, sizeof(slot->roster));
  player_commentary_policy_leave();
}
static int player_commentary_roster_header_mounted(
    const void *first, int64_t first_size, const void *second, int64_t second_size) {
  if (first_size < 0 || second_size < 0) return 0;
  const uint32_t n = first ? (first_size < 96 ? (uint32_t)first_size : 96u) : 0;
  if (n < 96u && (!second || second_size < (int64_t)(96u - n))) return 0;
  unsigned char header[96];
  if (n) memcpy(header, first, n);
  if (n < 96u) memcpy(header + n, second, 96u - n);
  const uint64_t hash = team_commentary_hash(header, sizeof(header));
  int recognized = 0;
  player_commentary_policy_enter();
  for (unsigned i = 0; i < 4 && !recognized; ++i) {
    const TeamCommentaryMount *slot = &player_commentary_mounts[i];
    if (__atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) != 2u ||
        slot->roster.lookup.accepted != PC_LOOKUP_ACCEPTED ||
        slot->roster.bank.header_count > PC_BANK_MAX_HEADERS) continue;
    for (uint32_t j = 0; j < slot->roster.bank.header_count; ++j)
      if (slot->roster.bank.headers[j] == hash) { recognized = 1; break; }
  }
  player_commentary_policy_leave();
  return recognized;
}

/* The native HCA codec installs its global cipher before each DecodeHeader,
 * even for ciph=0. DecodeHeader does not clear a custom table in that case.
 * Clear only this voice's table for the two recognized plaintext recordings
 * while our optional bank is mounted. Never change the global cipher. */
static int32_t pes_sound_decode_hca_header(void *decoder,
    const void *first, int64_t first_size, const void *second,
    int64_t second_size, int64_t *consumed) {
  if (decoder) {
    if (trophy_audio_plain_hca_header(first, first_size, second, second_size) ||
        (first_size>=0 && second_size>=0 && first_size<=UINT32_MAX && second_size<=UINT32_MAX &&
         manager_league_audio_plain_hca_header(first,(uint32_t)first_size,second,(uint32_t)second_size)))
      sound_hca_set_decryption_table(decoder, NULL, 0);
    const int team_header = team_commentary_indonesia_slot &&
        team_commentary_plain_hca_header(first, first_size, second, second_size);
    const int roster_header = player_commentary_enabled &&
        player_commentary_roster_header_mounted(first, first_size, second, second_size);
    const int player_header = player_commentary_enabled &&
        player_commentary_plain_hca_header(first, first_size, second, second_size);
    for (unsigned i = 0; i < 4; ++i) {
      if (roster_header || (team_header && __atomic_load_n(&team_commentary_mounts[i].state,
                                          __ATOMIC_ACQUIRE) == 2u) ||
          (player_header && __atomic_load_n(&player_commentary_mounts[i].state,
                                            __ATOMIC_ACQUIRE) == 2u)) {
        sound_hca_set_decryption_table(decoder, NULL, 0);
        break;
      }
    }
  }
  return sound_hca_decode_header_original(decoder, first, first_size,
                                           second, second_size, consumed);
}

static int32_t pes_sound_mount_data(
    void *acb_data, uint32_t acb_size, void *binder, const char *awb_path,
    uint16_t mount_flags, uint16_t search_flags, int16_t *mount_id) {
  void *const original_data = acb_data;
  const uint32_t original_size = acb_size;
  TeamCommentaryMount *slot = NULL;
  int roster_accepted = 0;
  void *roster_lease = NULL;
  const int player_bank = player_commentary_enabled &&
      player_commentary_is_bank(awb_path);
  TeamCommentaryMount *pool = player_bank ? player_commentary_mounts :
                                          team_commentary_mounts;
  if (mount_id && (player_bank || (team_commentary_indonesia_slot &&
                                  team_commentary_is_team_bank(awb_path)))) {
    for (unsigned i = 0; i < 4; ++i) {
      uint32_t expected = 0;
      if (__atomic_compare_exchange_n(&pool[i].state,
              &expected, 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        slot = &pool[i];
        break;
      }
    }
    if (slot) {
      uint32_t patched_size = 0;
      player_commentary_roster_retire(slot);
      slot->data = player_bank && player_commentary_roster_clone_for_mount ?
          player_commentary_roster_clone_for_mount(acb_data, acb_size,
              &slot->roster, &patched_size, &roster_lease) : NULL;
      if (!slot->data)
        slot->data = player_bank ? player_commentary_load_delta(acb_data, acb_size,
                                                               &patched_size) :
          team_commentary_load_delta(acb_data, acb_size,
                                     "Commentary/indonesia.nxcp", &patched_size);
      if (slot->data) {
        acb_data = slot->data;
        acb_size = patched_size;
      } else {
        __atomic_store_n(&slot->state, 0u, __ATOMIC_RELEASE);
        slot = NULL;
      }
    }
  }
  int32_t result = sound_mount_data_original(acb_data, acb_size, binder,
      awb_path, mount_flags, search_flags, mount_id);
  if (slot) {
    if (!result) {
      slot->id = *mount_id;
      player_commentary_policy_enter();
      if (slot->roster.generation)
        roster_accepted = pc_lookup_accept(&slot->roster.lookup, slot->roster.catalog,
            &slot->roster.bank, slot->roster.generation, slot->id, PC_LOOKUP_BANK_KIND);
      __atomic_store_n(&slot->state, 2u, __ATOMIC_RELEASE);
      player_commentary_policy_leave();
    } else {
      free(slot->data);
      slot->data = NULL;
      player_commentary_roster_retire(slot);
      __atomic_store_n(&slot->state, 0u, __ATOMIC_RELEASE);
      /* An unavailable optional patch must not disable the original bank. */
      result = sound_mount_data_original(original_data, original_size, binder,
          awb_path, mount_flags, search_flags, mount_id);
      acb_data = original_data;
      acb_size = original_size;
      slot = NULL;
    }
  }
  if (player_bank)
    scene_runtime_note("player commentary", slot ?
        (roster_accepted ?
          "selected-roster bank mounted; generation and own-name policy attached" :
          "v53 Yamal/Raphinha bank mounted; audited FL26 plaintext voices") :
        "v53 original retained; optional delta absent, rejected or mount unavailable");
  /* Report only the final native result; the lease keeps preparation alive
   * through mount/fallback. A normal mount outside our reload has no lease. */
  if (player_bank && player_commentary_roster_mount_observe)
    player_commentary_roster_mount_observe(roster_lease,
        !result && mount_id ? *mount_id : -1,
        result ? 3u : slot && roster_accepted ?
          0u : slot ? 1u : 2u); /* selected / v53 / original / failed */
#ifdef DEBUG_LOG
  debugPrintf("sound: MountData result=%d mount=%d acb=%p/%u awb=%s patched=%u players=%d\n",
      result, mount_id ? *mount_id : -1, acb_data, acb_size,
      awb_path ? awb_path : "(null)", slot != NULL, player_bank);
#endif
  return result;
}

static int32_t pes_sound_unmount_data(int16_t mount_id) {
  TeamCommentaryMount *owned = NULL;
  /* Reserve the owner before native unmount makes the ID reusable. A new
   * simultaneous mount with that ID must keep its own allocation. */
  for (unsigned i = 0; i < 8; ++i) {
    TeamCommentaryMount *slot = i < 4 ? &team_commentary_mounts[i] :
                                      &player_commentary_mounts[i - 4];
    if (__atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) != 2u ||
        slot->id != mount_id)
      continue;
    uint32_t expected = 2u;
    if (__atomic_compare_exchange_n(&slot->state, &expected, 1u, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      owned = slot;
      break;
    }
  }
  const int32_t result = sound_unmount_data_original(mount_id);
  if (owned) {
    if (!result) {
      free(owned->data);
      owned->data = NULL;
      player_commentary_roster_retire(owned);
      __atomic_store_n(&owned->state, 0u, __ATOMIC_RELEASE);
    } else {
      __atomic_store_n(&owned->state, 2u, __ATOMIC_RELEASE);
    }
  }
  return result;
}

#ifdef DEBUG_LOG
static int32_t (*sound_cinf_play_original)(const void *play_info,
                                           uint64_t *handle);
static int32_t (*sound_music_set_event_original)(int32_t event_id);
static int32_t (*sound_file_is_exist_original)(const char *path);
static int32_t (*sound_set_game_option_volume_original)(uint32_t type,
                                                        float volume);
static int32_t (*sound_set_category_volume_original)(const char *category,
                                                     float volume);
static float (*sound_get_category_volume)(const char *category);
static float (*sound_get_category_total_volume)(const char *category);
static unsigned int sound_play_log_count;

static int32_t pes_sound_cinf_play_diagnostic(const void *play_info,
                                              uint64_t *handle) {
  uint64_t words[4] = {0, 0, 0, 0};
  if (play_info)
    memcpy(words, play_info, sizeof(words));
  const int32_t result = sound_cinf_play_original(play_info, handle);
  if (sound_play_log_count++ < 128) {
    debugPrintf("sound: CInfBase::Play result=%d handle=%p/0x%llx "
                "info=%p words=%016llx,%016llx,%016llx,%016llx\n",
                result, handle,
                (unsigned long long)(handle ? *handle : 0), play_info,
                (unsigned long long)words[0],
                (unsigned long long)words[1],
                (unsigned long long)words[2],
                (unsigned long long)words[3]);
  }
  return result;
}

static int32_t pes_sound_music_set_event_diagnostic(int32_t event_id) {
  const int32_t result = sound_music_set_event_original(event_id);
  debugPrintf("sound: MusicManager::SetEventId id=%d result=%d\n",
              event_id, result);
  return result;
}

static int32_t pes_sound_file_is_exist_diagnostic(const char *path) {
  const int32_t result = sound_file_is_exist_original(path);
  if (path && (strstr(path, ".acf") || strstr(path, ".acb") ||
               strstr(path, ".awb") || strstr(path, "sound/"))) {
    debugPrintf("sound: File::IsExist path=%s result=%d\n", path, result);
  }
  return result;
}

static int32_t pes_sound_set_game_option_volume_diagnostic(uint32_t type,
                                                           float volume) {
  const int32_t result =
      sound_set_game_option_volume_original(type, volume);
  debugPrintf("sound: SetGameOptionVolume type=%u volume=%f result=%d\n",
              type, volume, result);
  if (type == 2) {
    static const char *const default_categories[] = {
        "DefVol_Menu_SFX", "DefVol_Menu_Music", "DefVol_Commentary",
        "DefVol_Chant",
    };
    for (unsigned int index = 0;
         index < sizeof(default_categories) / sizeof(default_categories[0]);
         index++) {
      float category_volume = -1.0f;
      float total_volume = -1.0f;
      category_volume =
          sound_get_category_volume(default_categories[index]);
      total_volume =
          sound_get_category_total_volume(default_categories[index]);
      debugPrintf("sound: default category=%s volume=%f total=%f\n",
                  default_categories[index], category_volume, total_volume);
    }
  }
  return result;
}

static int32_t pes_sound_set_category_volume_diagnostic(
    const char *category, float volume) {
  const int32_t result =
      sound_set_category_volume_original(category, volume);
  float category_volume = -1.0f;
  float total_volume = -1.0f;
  if (category) {
    category_volume = sound_get_category_volume(category);
    total_volume = sound_get_category_total_volume(category);
  }
  debugPrintf("sound: SetCategoryVolume category=%s volume=%f result=%d "
              "read=%f total=%f\n",
              category ? category : "(null)", volume, result,
              category_volume, total_volume);
  return result;
}

static int32_t pes_sound_cri_bind_cpk_diagnostic(
    void *binder, void *source_binder, const char *path, void *work,
    int32_t work_size, uint32_t *bind_id) {
  const int32_t result = pes_runtime_cri_bind_cpk(
      binder, source_binder, path, work, work_size, bind_id);
  debugPrintf("sound: criFsBinder_BindCpk path=%s result=%d bind=%u "
              "binder=%p source=%p work=%p/%d\n",
              path ? path : "(null)", result, bind_id ? *bind_id : 0,
              binder, source_binder, work, work_size);
  return result;
}
#endif
static _Alignas(4) uint32_t exhibition_requested;
// Armed only from the main-menu 2P tile. This is a real two-controller lab:
// Switch HID No1 owns HOME and No2 owns AWAY. Normal Exhibition remains on
// the proven synthetic-touch route and keeps its CPU opponent.
static _Alignas(4) uint32_t native_gamepad_lab_active;
static _Alignas(4) uint32_t native_gamepad_lab_autostart;
static _Alignas(4) uint32_t native_gamepad_lab_two_player;
static _Alignas(4) uint32_t native_hid_connected_mask;
// A running 2P lab cannot continue with a missing No1/No2 slot.  The input
// poller publishes the loss and the game-thread Pad::Update hook opens the
// native Controller Support applet on the next frame.
static _Alignas(4) uint32_t native_two_player_recovery_pending;
static _Alignas(4) uint32_t exhibition_strategy_pending;
static _Alignas(4) uint32_t exhibition_session_active;
static _Alignas(4) uint32_t exhibition_team_select_active;
static _Alignas(4) uint32_t exhibition_select_side;
static _Alignas(4) uint32_t exhibition_strategy_action;
static _Alignas(4) uint32_t exhibition_plan_ready;
static uint32_t master_league_plan_restore_pending;
/* Session-only local rematch state. No native squad/player pointers survive
 * stadium teardown, and no user preset slot is overwritten. */
static GameplanPreset local_rematch_plan[2];
static uint32_t local_rematch_valid, local_rematch_two_player, local_rematch_session;
static uint32_t local_rematch_request, local_rematch_menu_ready;
static uint32_t local_rematch_booting;
static _Alignas(4) uint32_t local_rematch_handoff_cover;
static _Alignas(4) uint32_t exhibition_hub_squad_state;
static uint32_t local_rematch_wait_noted;
static uint32_t local_rematch_transition_abi_ok;
enum { LOCAL_REMATCH_PLAY = 1, LOCAL_REMATCH_SELECT = 2 };
static void local_rematch_capture(void);
static _Alignas(4) uint32_t exhibition_return_to_selector;
static _Alignas(4) uint32_t exhibition_gameplan_custom_active;
static void *live_gameplan_window;
static uint32_t live_gameplan_open_requested;
static uint32_t live_match_single_controller;
static void *(*live_squad_player_get_player)(void *, uint32_t);
static _Alignas(8) uint64_t pause_open_cover_tick;
static _Alignas(8) uint64_t pause_editor_transition_tick;
static _Alignas(8) uint64_t pause_resume_transition_tick;
static _Alignas(8) uint64_t pause_top_menu_transition_tick;
static uint64_t live_substitution_locked[2];
static _Alignas(4) uint32_t live_gameplan_returning_to_pause;
static const void *(*pause_stats_team)(const void *, uint32_t);
static uint32_t (*pause_stats_data)(const void *, uint32_t, uint32_t);
static uint32_t (*pause_score_get)(const void *, uint32_t);
static const void *(*pause_stats_player)(const void *, uint32_t, uint32_t);
static uint32_t (*pause_player_data)(const void *, uint32_t, uint32_t);
#define PAUSE_SCORER_MEMBERS 40u
static _Alignas(4) uint32_t pause_player_goals[2][PAUSE_SCORER_MEMBERS];
static _Alignas(4) uint32_t pause_player_snapshot_score[2];
static _Alignas(8) uint64_t pause_player_goals_seen;
static _Alignas(4) uint32_t pause_scores[2];
static _Alignas(4) uint32_t pause_penalty_scores[2];
static float (*pause_stats_control)(const void *, uint32_t, uint32_t);
static _Alignas(4) uint32_t pause_stats_values[2][8];
static _Alignas(8) uint64_t pause_stats_seen;
static _Alignas(4) uint32_t pause_stats_busy;
#ifdef DEBUG_LOG
static uint32_t match_result_current_phase(void);
#endif

// Both original GetMatchStats overloads are exactly four instructions: return
// RecordInfo + 0x750cc. Snapshot only while native owns that RecordInfo; never
// retain an engine pointer across registry unlocks or read it from the renderer.
static void *pause_record_get_stats(void *record) {
  void *stats = (unsigned char *)record + 0x750cc;
  uint64_t now = armGetSystemTick();
  uint64_t seen = __atomic_load_n(&pause_stats_seen, __ATOMIC_ACQUIRE);
  if (pause_stats_team && pause_stats_data && pause_stats_control &&
      (!seen || armTicksToNs(now - seen) > 500000000ULL) &&
      !__atomic_exchange_n(&pause_stats_busy, 1, __ATOMIC_ACQ_REL)) {
#ifdef DEBUG_LOG
    static uint32_t last_phase=UINT32_MAX;
    const uint32_t phase=match_result_current_phase();
    const int trace=ml_frontend_match_active() && phase!=last_phase;
    last_phase=phase;
    if(trace)debugPrintf("ml-v5-diag: stats snapshot begin phase=%u record=%p\n",phase,record);
#endif
    static const uint32_t kinds[8] = {0, 6, 0x37, 0x3f, 0x3d, 0x16, 0x32, 0x85};
    for (uint32_t side = 0; side < 2; ++side) {
      const void *team = pause_stats_team(stats, side);
#ifdef DEBUG_LOG
      if(trace)debugPrintf("ml-v5-diag: stats side=%u team=%p before scores/control\n",side,team);
#endif
      if (!team) continue;
      if (pause_score_get) __atomic_store_n(&pause_scores[side], pause_score_get(team, 5), __ATOMIC_RELAXED);
      // Native TimeUpDemo uses HalfKind 4 as the shootout tiebreaker;
      // HalfKind 5 is the regulation + extra-time total, excluding penalties.
      if (pause_score_get && (competition_frontend_cup_match_active() ||
                             competition_frontend_league_match_active()))
        __atomic_store_n(&pause_penalty_scores[side], pause_score_get(team, 4), __ATOMIC_RELAXED);
      float control = pause_stats_control(stats, side, 5);
      uint32_t percent = isfinite(control) && control >= 0 && control <= 1
                             ? (uint32_t)(control * 100.0f + 0.5f) : 0;
      __atomic_store_n(&pause_stats_values[side][0], percent, __ATOMIC_RELAXED);
      for (uint32_t row = 1; row < 8; ++row)
        __atomic_store_n(&pause_stats_values[side][row],
            pause_stats_data(team, kinds[row], 5), __ATOMIC_RELAXED);
    }
    if (competition_frontend_league_match_active() &&
        pause_stats_player && pause_player_data) {
      const uint32_t current[2] = {
          __atomic_load_n(&pause_scores[0], __ATOMIC_RELAXED),
          __atomic_load_n(&pause_scores[1], __ATOMIC_RELAXED)};
      if (current[0] != pause_player_snapshot_score[0] ||
          current[1] != pause_player_snapshot_score[1]) {
        for (uint32_t side = 0; side < 2u; side++) {
          for (uint32_t member = 0; member < PAUSE_SCORER_MEMBERS; member++) {
            const void *player = pause_stats_player(stats, side, member);
            const uint32_t goals = player ? pause_player_data(player, 0u, 5u)
                                          : 0u;
            __atomic_store_n(&pause_player_goals[side][member],
                             goals <= 99u ? goals : 0u, __ATOMIC_RELAXED);
          }
          pause_player_snapshot_score[side] = current[side];
        }
        __atomic_store_n(&pause_player_goals_seen, now, __ATOMIC_RELEASE);
      }
    }
    __atomic_store_n(&pause_stats_seen, now, __ATOMIC_RELEASE);
#ifdef DEBUG_LOG
    if(trace)debugPrintf("ml-v5-diag: stats snapshot complete phase=%u score=%u-%u\n",phase,pause_scores[0],pause_scores[1]);
#endif
    __atomic_store_n(&pause_stats_busy, 0, __ATOMIC_RELEASE);
  }
  return stats;
}

int pes_controller_pause_stat(uint32_t side, uint32_t row, uint32_t *value) {
  if (side > 1 || row > 7 || !value ||
      !__atomic_load_n(&pause_stats_seen, __ATOMIC_ACQUIRE)) return 0;
  *value = __atomic_load_n(&pause_stats_values[side][row], __ATOMIC_RELAXED);
  return 1;
}
int pes_controller_live_gameplan_active(void) {
  return live_gameplan_window != NULL;
}
int pes_controller_pause_score(uint32_t side, uint32_t *value) {
  if (side > 1 || !value || !__atomic_load_n(&pause_stats_seen, __ATOMIC_ACQUIRE)) return 0;
  *value = __atomic_load_n(&pause_scores[side], __ATOMIC_RELAXED);
  return 1;
}
static void (*live_gameplan_footer)(void *, uint32_t);
static int (*live_squad_can_reserve)(void *, uint32_t, uint32_t);
static int (*live_squad_reserve)(void *, uint32_t, uint32_t);
static uint32_t (*live_squad_reserved_member)(const void *, uint32_t);
// Audited ChangeReservedInfo: in, out, reason, alreadyChanged (four bytes).
static const uint8_t *(*live_squad_reservation_info)(const void *, uint32_t);
static void (*live_squad_cancel_reservation)(void *, uint32_t);
#define EXHIBITION_PRE_STRATEGY_SQUAD_SNAPSHOT_BYTES 2048u
// Stock Strategy reconstructs HOME while entering its editor. Keep deep-copy
// snapshots of both custom squads so that reconstruction cannot erase hub edits.
static _Alignas(16) unsigned char exhibition_pre_strategy_squad_snapshot
    [2][EXHIBITION_PRE_STRATEGY_SQUAD_SNAPSHOT_BYTES];
static _Alignas(4) uint32_t exhibition_pre_strategy_squad_snapshot_valid[2];
#define PREMATCH_GAMEPLAN_MAX_PLAYERS 40u
#define PREMATCH_GAMEPLAN_NO_SELECTION UINT32_MAX
// Match MemberId is stable across order/formation/substitution changes. Keep
// authentic identity separately from the disposable SquadEdit UI and its
// NORMAL/INCREASED Player copies, which the stock Pause child rebuilds.
typedef struct {
  uint64_t common_player_id;
  char name[48];
  uint32_t hud_shirt_number;
} LiveGameplanIdentity;
static LiveGameplanIdentity live_gameplan_identity[2][PREMATCH_GAMEPLAN_MAX_PLAYERS];
static uint32_t live_gameplan_identity_count[2];
static uint32_t live_gameplan_identity_team[2];
typedef struct {
  unsigned char player_id[16];
  char name[48];
  uint32_t order_no;
  uint32_t member_id;
  uint32_t overall;
  uint32_t portrait_id;
  uint32_t shot_power;
  uint8_t preferred_foot;
  uint8_t starting;
  uint8_t role;
  uint8_t condition;
  uint8_t pitch_x;
  uint8_t pitch_y;
} PrematchGameplanPlayer;

typedef struct {
  void *squad_data;
  PrematchGameplanPlayer players[PREMATCH_GAMEPLAN_MAX_PLAYERS];
  uint32_t player_count;
  uint32_t field_count;
  uint32_t bench_count;
  uint32_t page;
  uint32_t root_focus;
  uint32_t substitute_area;
  uint32_t field_focus;
  uint32_t bench_focus;
  uint32_t bench_repeat_direction;
  uint64_t bench_repeat_at_ns;
  uint32_t selected_area;
  uint32_t selected_index;
  uint32_t formation_focus;
  uint32_t tactics;
  uint32_t formation_preset;
  uint32_t formation_picker_open;
  uint32_t formation_picker_focus;
  uint32_t default_formation_valid;
  TmpdbFormationValue default_formation[2];
  uint32_t custom_shape[2];
  uint32_t auto_substitute;
  uint32_t auto_offside;
  uint32_t team_power;
  uint32_t team_spirit;
  uint32_t preset_step;
  uint32_t preset_action;
  uint32_t preset_focus;
  uint32_t preset_target_slot;
  uint8_t preset_exists[GAMEPLAN_PRESET_SLOTS];
  char preset_status[48];
  uint32_t condition_mode;
  uint32_t position_focus;
  uint32_t position_picker_open;
  uint32_t position_picker_focus;
  uint32_t position_dragging;
  uint32_t position_drag_index;
  uint32_t position_drag_dirty;
  float position_drag_x;
  float position_drag_y;
  uint64_t position_drag_tick;
  uint64_t position_drag_update_tick;
  uint32_t waiting;
  TmpdbMatchPlanSettingsValue settings;
  char formation_label[16];
} PrematchGameplanSide;

static PrematchGameplanSide exhibition_gameplan_sides[2];
static _Alignas(4) uint32_t exhibition_gameplan_custom_action[2];
static _Alignas(4) uint32_t exhibition_gameplan_raw_buttons[2];
static _Alignas(4) int32_t exhibition_gameplan_raw_axis_x[2];
static _Alignas(4) int32_t exhibition_gameplan_raw_axis_y[2];
#define PREMATCH_GAMEPLAN_PORTRAIT_MAX_BYTES (1024u * 1024u)
static _Alignas(8) uintptr_t
    exhibition_gameplan_portrait_pending[2][PREMATCH_GAMEPLAN_MAX_PLAYERS];
static uint32_t
    exhibition_gameplan_portrait_ids[2][PREMATCH_GAMEPLAN_MAX_PLAYERS];
static _Alignas(8) uint64_t exhibition_gameplan_portrait_retry_tick[2];
#define EXHIBITION_UNIFORM_CHOICE_MAX 9u
static uint32_t exhibition_uniform_choices[2][EXHIBITION_UNIFORM_CHOICE_MAX];
static uint32_t exhibition_uniform_choice_count[2];
static uint32_t exhibition_uniform_choice_index[2];
// A native checkUniform pass runs while Strategy is reconstructed. Preserve
// the user's explicit kit choices across that pass.
static _Alignas(4) uint32_t exhibition_selected_uniform_id[2];
static _Alignas(4) uint32_t exhibition_selected_uniform_valid[2];
static _Alignas(4) uint32_t virtual_cursor_context;
static _Alignas(4) uint32_t exhibition_gameplan_cursor_x = 32768;
static _Alignas(4) uint32_t exhibition_gameplan_cursor_y = 32768;
static _Alignas(4) uint32_t exhibition_searching_active;
static _Alignas(4) uint32_t exhibition_search_refresh_pending;
static _Alignas(4) uint32_t exhibition_search_initial_refresh_ticks;
static _Alignas(4) uint32_t exhibition_search_touch_pending;
static _Alignas(4) uint32_t exhibition_team_picker_open;
static _Alignas(4) uint32_t exhibition_cpu_level_popup_open;
static _Alignas(4) uint32_t exhibition_settings_popup_open;
static _Alignas(4) uint32_t exhibition_cpu_level_value = 2;
// UI defaults to Random. This concrete bootstrap value is replaced once
// per pre-match session before native match settings are applied.
static _Alignas(4) uint32_t exhibition_settings_time_zone = 1u;
static _Alignas(4) uint32_t exhibition_time_preference=NX_TIME_RANDOM;
static _Alignas(4) uint32_t exhibition_weather_preference=NX_WEATHER_RANDOM;
static _Alignas(4) uint32_t exhibition_season_preference=NX_SEASON_RANDOM;
static _Alignas(4) uint32_t exhibition_environment_resolved;
static _Alignas(4) uint32_t exhibition_environment_generation=1u;
#ifdef PERF_TRACE
static _Alignas(4) uint32_t stadium_perf_match_id;
static _Alignas(4) uint32_t stadium_perf_camera_type;
static _Alignas(8) uint64_t stadium_perf_camera_tick;
#endif
static _Alignas(4) uint32_t exhibition_settings_match_time = 10;
static _Alignas(4) uint32_t exhibition_settings_extra_time;
static _Alignas(4) uint32_t exhibition_settings_penalties;
static _Alignas(4) uint32_t exhibition_settings_substitutions = 5u;
static _Alignas(4) uint32_t exhibition_settings_injuries = 1u;
static _Alignas(4) uint32_t exhibition_settings_ball_index;
static _Alignas(4) uint32_t exhibition_settings_var = 1u;
// Native ConditionSettingType: 2 = NORMAL for everyone; 5 = RANDOM.
static _Alignas(4) uint32_t exhibition_settings_player_condition = 5u;
static uint32_t exhibition_condition_team_ids[2];
static uint32_t exhibition_condition_applied_mode;
static uint32_t exhibition_condition_initialized;
static _Alignas(4) uint32_t exhibition_settings_weather;
static _Alignas(4) uint32_t exhibition_settings_season;
static _Alignas(4) uint32_t exhibition_settings_turf_length = 1u;
static _Alignas(4) uint32_t exhibition_settings_pitch_condition = 1u;

uint32_t pes_controller_stadium_time_preference(void){return __atomic_load_n(&exhibition_time_preference,__ATOMIC_ACQUIRE);}
uint32_t pes_controller_stadium_weather_preference(void){return __atomic_load_n(&exhibition_weather_preference,__ATOMIC_ACQUIRE);}
uint32_t pes_controller_stadium_season_preference(void){return __atomic_load_n(&exhibition_season_preference,__ATOMIC_ACQUIRE);}
static void exhibition_resolve_environment(void) {
  const uint32_t generation=__atomic_load_n(&exhibition_environment_generation,__ATOMIC_ACQUIRE);
  if(__atomic_load_n(&exhibition_environment_resolved,__ATOMIC_ACQUIRE)==generation)return;
  uint64_t ticks=armGetSystemTick();uint32_t seed=(uint32_t)ticks^(uint32_t)(ticks>>32);
  __atomic_store_n(&exhibition_settings_time_zone,nx_preference_resolve(pes_controller_stadium_time_preference(),2,&seed),__ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_weather,nx_preference_resolve(pes_controller_stadium_weather_preference(),3,&seed),__ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_season,nx_preference_resolve(pes_controller_stadium_season_preference(),2,&seed),__ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_environment_resolved,generation,__ATOMIC_RELEASE);
}

uint32_t pes_controller_stadium_weather(void) {
  return __atomic_load_n(&exhibition_settings_weather, __ATOMIC_ACQUIRE);
}
uint32_t pes_controller_stadium_season(void) {
  return __atomic_load_n(&exhibition_settings_season, __ATOMIC_ACQUIRE);
}
uint32_t pes_controller_stadium_turf_length(void) {
  return __atomic_load_n(&exhibition_settings_turf_length, __ATOMIC_ACQUIRE);
}
uint32_t pes_controller_stadium_pitch_condition(void) {
  return __atomic_load_n(&exhibition_settings_pitch_condition, __ATOMIC_ACQUIRE);
}
static _Alignas(4) uint32_t exhibition_match_settings_armed;
// Match Settings is shared by the matchmaking page and the custom prematch
// hub. The hub replaces the native TIME row with COM LEVEL.
static _Alignas(4) uint32_t exhibition_settings_hub_mode;
static void *exhibition_settings_match;
// A settings child can open another list without closing menuMatchSetting.
// Keep that child separate so the controller focus follows the visible list.
static _Alignas(4) uint32_t exhibition_nested_popup_open;
static _Alignas(4) uint32_t exhibition_nested_popup_kind;
// Keep the nested selector alive until the native child has processed B.
// Clearing it on the synthetic touch release makes the overlay jump back to
// Match Settings one frame too early.
static _Alignas(4) uint32_t exhibition_nested_back_pending;
static _Alignas(8) uint64_t exhibition_nested_back_started_ms;
static _Alignas(4) uint32_t main_menu_controller_active;
// Two-player team selection is a frontend-only surface.  It deliberately
// lives beside the compact Match menu state instead of reusing the Exhibition
// matchmaking popup, because each local pad needs an independent focus,
// league/team phase, and confirm flag.
static _Alignas(4) uint32_t main_menu_2p_team_selector_active;
// Exhibition reuses the two-panel selector with one physical controller:
// HOME is confirmed first, then the same cursor moves to COM/AWAY.
static _Alignas(4) uint32_t main_menu_2p_team_selector_exhibition_mode;
static _Alignas(4) uint32_t main_menu_2p_team_selector_active_side;
static _Alignas(4) uint32_t main_menu_2p_team_selector_phase[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_focus[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_scroll[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_league[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_team[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_confirmed[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_input_armed[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_start_pending;
// Closing the custom selector changes the UE4 flow and must run on the game
// thread, never directly from android_input_poll's HID thread.
static _Alignas(4) uint32_t main_menu_2p_team_selector_close_pending;
// Once both local players confirm their teams, TutorialMatch is used only as
// a data bootstrap.  The resulting tmpdb squads then stay behind this custom
// pre-match hub until Game Plan or Kick Off explicitly leaves it.
static _Alignas(4) uint32_t main_menu_2p_prematch_hub_active;
static _Alignas(4) uint32_t main_menu_2p_prematch_hub_focus;
static _Alignas(4) uint32_t main_menu_2p_prematch_hub_page;
static _Alignas(4) uint32_t main_menu_2p_prematch_hub_page_focus;
static _Alignas(4) uint32_t main_menu_2p_prematch_kit_editing;
static _Alignas(4) uint32_t main_menu_2p_prematch_stadium_index;
static _Alignas(4) uint32_t main_menu_2p_prematch_hub_input_armed[2];
static _Alignas(4) uint32_t main_menu_2p_prematch_hub_input_pending;
static _Alignas(4) uint32_t main_menu_2p_prematch_kit_input_pending;
static _Alignas(4) uint32_t main_menu_2p_native_uniform_close_pending;
static _Alignas(8) uintptr_t main_menu_2p_native_uniform_window;
static _Alignas(4) uint32_t main_menu_2p_native_uniform_closing;
static _Alignas(4) uint32_t main_menu_2p_native_uniform_sync_delay;
static _Alignas(4) uint32_t main_menu_2p_native_uniform_init_complete;
static _Alignas(4) uint32_t main_menu_2p_native_uniform_init_ticks;
static _Alignas(8) uintptr_t main_menu_2p_uniform_preview_pending[2];
static _Alignas(4) uint32_t main_menu_2p_prematch_bootstrap_mode;
static _Alignas(4) uint32_t main_menu_2p_prematch_return_pending;
static _Alignas(4) uint32_t main_menu_2p_selector_postbootstrap_host;
// Cover both flow hand-offs with our background. TutorialMatch needs a few
// frames to construct/destroy its native page; without this guard the stock
// menu flashes between the selector and hub (and on the trip back to tiles).
static _Alignas(4) uint32_t main_menu_2p_transition_active;
// 1 covers ordinary frontend hand-offs; 2 is reserved for Kick Off's VS card.
static _Alignas(4) uint32_t main_menu_2p_transition_kind;
static _Alignas(4) uint32_t kickoff_loading_armed;
static _Alignas(4) uint32_t main_menu_restore_focus_pending;
#define MAIN_MENU_2P_PREMATCH_LINEUP_COUNT 11u
static char main_menu_2p_prematch_lineup[2]
                                             [MAIN_MENU_2P_PREMATCH_LINEUP_COUNT]
                                             [48];
static _Alignas(4) uint32_t main_menu_2p_prematch_lineup_count[2];
// Ratings are evaluated on Cobra's game thread because the native tmpdb
// helpers walk CommonWork. The render thread only consumes this published
// cache, so moving quickly through the carousel never races the database.
static _Alignas(4) uint32_t main_menu_2p_team_selector_rating_team[2] = {
    UINT32_MAX, UINT32_MAX};
static _Alignas(4) uint32_t main_menu_2p_team_selector_rating_forward[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_rating_midfield[2];
static _Alignas(4) uint32_t main_menu_2p_team_selector_rating_defence[2];
static _Alignas(4) uint32_t
    main_menu_2p_team_selector_rating_grade_half_steps[2];
static _Alignas(4) uint32_t main_menu_graphics_active;
static _Alignas(4) uint32_t main_menu_video_settings_open;
static _Alignas(4) uint32_t main_menu_info_popup;
static _Alignas(4) uint32_t main_menu_video_graphics = 1;
// Native FRAME_RATE_MODE values are 0 = 60 fps and 1 = 30 fps.
static _Alignas(4) uint32_t main_menu_video_frame_rate;
static uint32_t main_menu_video_apply_held;
static uint32_t main_menu_video_focus_index;
static uint32_t main_menu_video_focus_direction;
static uint64_t main_menu_video_focus_started_ms;
static uint64_t main_menu_video_focus_repeat_ms;
static _Alignas(8) uint64_t main_menu_video_opened_ms;
static _Alignas(4) uint32_t startup_prompt_active;
static _Alignas(4) uint32_t startup_transition_active;
static void *exhibition_search_window;
static uint32_t exhibition_search_focus_index;
static uint32_t exhibition_search_focus_direction;
static uint64_t exhibition_search_focus_started_ms;
static uint64_t exhibition_search_focus_repeat_ms;
static uint32_t exhibition_popup_focus_index;
static uint32_t exhibition_popup_focus_direction;
static uint64_t exhibition_popup_focus_started_ms;
static uint64_t exhibition_popup_focus_repeat_ms;
static _Alignas(8) uint64_t exhibition_custom_popup_opened_ms;
static _Alignas(4) int32_t exhibition_popup_scroll_request;
// Switch-style team browser. Phase 1 selects a category; phase 2 selects a
// team. Both use a paginated 2x4 grid and never depend on native list pixels.
static _Alignas(4) uint32_t exhibition_custom_team_popup;
static _Alignas(4) uint32_t exhibition_team_scroll_offset;
static _Alignas(4) uint32_t exhibition_team_category_index;
#define EXHIBITION_TEAM_GRID_PAGE_SIZE 8u
#define EXHIBITION_INITIAL_REFRESH_TICKS 180u
#define EXHIBITION_FALLBACK_HOME_TEAM 100u
#define EXHIBITION_FALLBACK_AWAY_TEAM 101u
static _Alignas(4) uint32_t exhibition_home_team_id;
static _Alignas(4) uint32_t exhibition_away_team_id;
static _Alignas(8) uint64_t match_replay_seen_tick;
static _Alignas(8) uintptr_t match_replay_owner;
static _Alignas(4) uint32_t match_replay_goal_active;
static _Alignas(4) uint32_t match_replay_feedback_value;
static _Alignas(8) uint64_t match_replay_feedback_tick;
static _Alignas(8) uint64_t match_goal_demo_seen_tick;
static _Alignas(8) uint64_t match_goal_demo_pad_seen_tick;
static _Alignas(4) uint32_t match_goal_demo_player_goal;
static _Alignas(4) uint32_t match_goal_demo_owner_known;
static _Alignas(4) uint32_t match_goal_demo_own_goal;
static _Alignas(8) uint64_t match_goal_demo_own_goal_tick;
static _Alignas(4) uint32_t match_goal_demo_helper_consumed;
static _Alignas(4) uint32_t match_goal_demo_action_request;
static _Alignas(4) uint32_t match_goal_button_visible;
static _Alignas(8) uint64_t match_goal_button_visible_tick;
static _Alignas(4) uint32_t match_scoreboard_visible;
static _Alignas(8) uint64_t match_scoreboard_visible_tick;
// Generic cinematic detector.  Replay/GoalDemo transition hooks are kept
// disabled because their object layouts differ between mobile builds; this
// state is inferred from the safe mobile-control heartbeat instead.
static _Alignas(8) uintptr_t match_demo_skip_owner;
static _Alignas(8) uint64_t match_demo_skip_seen_tick;
static _Alignas(8) uintptr_t match_outofplay_skip_owner;
static _Alignas(8) uint64_t match_outofplay_skip_seen_tick;
static _Alignas(8) uintptr_t match_demo_skip_request_owner;
static _Alignas(8) uint64_t match_demo_skip_request_tick;
static _Alignas(8) uint64_t match_pause_seen_tick;
static _Alignas(4) uint32_t match_pause_back_requested;
static _Alignas(4) uint32_t match_pause_custom_active;
static _Alignas(4) uint32_t match_pause_custom_focus;
static _Alignas(4) uint32_t match_pause_skin_ready;
// Top Menu is confirmed locally so the stock confirmation dialog never
// flashes through the custom pause skin.  0 = confirm, 1 = cancel.
static _Alignas(4) uint32_t match_pause_top_menu_confirm;
static _Alignas(4) uint32_t match_pause_top_menu_confirm_focus;
static uint32_t (*pause_header_init_original)(void *);
static uint32_t (*pause_guide_update_original)(void *, uint32_t);
static int (*pause_node_get_position)(void *, float *);
static int (*pause_node_set_position)(void *, const float *);
static void *(*pause_duplicate_by_name)(void *, const char *);
static void (*match_pause_choice_touch)(void *, const void *);
static _Alignas(4) uint32_t match_pause_custom_action;
static _Alignas(4) uint32_t match_pause_custom_page;
static _Alignas(4) uint32_t match_gameplan_starter_index;
static _Alignas(4) uint32_t match_gameplan_bench_index;
static _Alignas(4) uint32_t match_gameplan_focus;
static _Alignas(4) uint32_t match_gameplan_tactics;
static void *match_gameplan_squad_data;
#define MATCH_GAMEPLAN_MAX_PLAYERS 40u
typedef struct {
  unsigned char player_id[16];
  char name[48];
  uint8_t starting;
} MatchGameplanPlayer;
static MatchGameplanPlayer match_gameplan_players[MATCH_GAMEPLAN_MAX_PLAYERS];
static uint32_t match_gameplan_player_count;
static uint32_t match_gameplan_starter_count;
static uint32_t match_gameplan_bench_count;
static _Alignas(8) uint64_t match_pause_camera_seen_tick;
static _Alignas(4) uint32_t match_pause_camera_action;
static void *match_pause_camera_window;
static uint32_t pause_settings_focus;
enum {
  PAUSE_SETTINGS_PAGE_GENERAL = 0,
  PAUSE_SETTINGS_PAGE_CAMERA = 1,
};
static _Alignas(4) uint32_t pause_settings_page = PAUSE_SETTINGS_PAGE_GENERAL;
static uint32_t pause_settings_radar = 0;
static uint32_t pause_settings_chant = 1, pause_settings_commentary = 1;
static _Alignas(4) uint32_t pause_camera_saved_valid;
static unsigned char pause_camera_saved_settings[15];
static _Alignas(4) uint32_t pause_camera_dynamic_wide_custom;
static uint32_t pause_camera_saved_dynamic_wide_custom;
static _Alignas(4) uint32_t pause_camera_stadium_v2;
static uint32_t pause_camera_saved_stadium_v2;
static _Alignas(4) uint32_t pause_camera_revision;
static void pause_settings_prepare_match_camera(void);
static void (*pause_settings_volume)(uint32_t kind, float volume);
static int mini_soccer_presentation_sync(uint32_t chant_enabled);
static uint32_t (*pause_radar_update_original)(void *radar);
static void *pause_radar_initialized_object;
static void (*match_pause_camera_update_registry)(void *window,
                                                  uint32_t save);
static void (*pause_match_listener_set_camera_from_tmpdb)(void *listener,
                                                          uint32_t save);
static void (*pause_set_tmpdb_camera_original)(void *registry_camera,
                                               const void *tmpdb_camera,
                                               void *resident_work);
static void (*match_inplay_camera_update_original)(void *camera,
                                                   void *parameter);
static void (*pause_tmpdb_support_set_cursor_target)(void *settings,
                                                     uint32_t value);
static void (*pause_registry_game_speed_set)(void *settings, uint8_t value);
static uint32_t (*pause_registry_game_speed_get_fps)(const void *settings);
static float (*pause_basic_status_get_pes_module_thread_fps)(void);
static void (*pause_registry_system_set_no_replay)(void *settings,
                                                   uint32_t value);
static uint32_t (*pause_registry_system_is_no_replay_original)(void *settings);
static _Alignas(4) uint32_t pause_settings_show_replay = 1;
static _Alignas(4) uint32_t pause_settings_show_nameplate = 1;
static _Alignas(4) uint32_t pause_game_speed_debug_tmpdb = 2;
static _Alignas(4) uint32_t pause_game_speed_debug_registry = 2;
static _Alignas(4) uint32_t pause_game_speed_debug_target_fps;
static _Alignas(4) uint32_t pause_game_speed_debug_runtime_fps_milli;
static _Alignas(4) uint32_t pause_game_speed_debug_apply_count;
static _Alignas(4) uint32_t match_stamina_active_mask;
static _Alignas(4) uint32_t match_stamina_power_milli[2];
static _Alignas(4) uint32_t match_stamina_player_no[2];
static _Alignas(4) int32_t match_stamina_anchor_x_milli[2];
static _Alignas(4) int32_t match_stamina_anchor_y_milli[2];
static _Alignas(8) uint64_t match_stamina_info_seen_tick[2];
static _Alignas(8) uint64_t match_stamina_anchor_seen_tick[2];
static _Alignas(8) uint64_t match_hud_inplay_tick;
static _Alignas(4) uint32_t match_hud_session_serial;
static _Alignas(4) uint32_t match_hud_play_started;
static _Alignas(8) uint64_t match_hud_play_started_tick;
static uintptr_t match_hud_ball_owner;
static float match_hud_ball_anchor_x;
static float match_hud_ball_anchor_z;
static uint32_t match_hud_ball_anchor_valid;
static int match_hud_player_info(PesStaminaBarSnapshot *bar);
static void live_gameplan_poll_portraits(void);
typedef struct {
  uint32_t team;
  uint32_t player_no;
  uint32_t portrait_id;
  uint32_t badge;
  uint32_t shirt_number;
  uint64_t seen_tick;
  char name[48];
} MatchHudIdentityCache;
static MatchHudIdentityCache match_hud_identity_cache[2];
#ifdef DEBUG_LOG
static uint32_t hud_diag_publish[6];
static uint32_t hud_diag_identity_ok, hud_diag_identity_fail;
#define HUD_DIAG_EVENT(n) __atomic_fetch_add(&hud_diag_publish[n], 1u, __ATOMIC_RELAXED)
#else
#define HUD_DIAG_EVENT(n) ((void)0)
#endif

static void match_hud_reset_ball_motion(void) {
  match_hud_ball_owner = 0;
  match_hud_ball_anchor_x = 0.0f;
  match_hud_ball_anchor_z = 0.0f;
  match_hud_ball_anchor_valid = 0u;
  __atomic_store_n(&match_hud_play_started, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&match_hud_play_started_tick, 0, __ATOMIC_RELEASE);
}

static void match_hud_observe_ball_motion(const void *registry) {
  if (__atomic_load_n(&match_hud_play_started, __ATOMIC_ACQUIRE) ||
      !registry || !match_ball_info_get_trans)
    return;
  const void *ball_info = NULL;
  memcpy(&ball_info, (const char *)registry + 0x90, sizeof(ball_info));
  const float *ball = ball_info ? match_ball_info_get_trans(ball_info) : NULL;
  if (!ball || !isfinite(ball[0]) || !isfinite(ball[2]))
    return;
  if (match_hud_ball_owner != (uintptr_t)ball_info ||
      !match_hud_ball_anchor_valid) {
    match_hud_ball_owner = (uintptr_t)ball_info;
    match_hud_ball_anchor_x = ball[0];
    match_hud_ball_anchor_z = ball[2];
    match_hud_ball_anchor_valid = 1u;
    return;
  }
  // Half a world unit is above the stationary-ball noise already validated
  // by the Stadium camera gate, yet is reached immediately by a real touch.
  const float moved = hypotf(ball[0] - match_hud_ball_anchor_x,
                             ball[2] - match_hud_ball_anchor_z);
  if (isfinite(moved) && moved > 0.5f) {
    __atomic_store_n(&match_hud_play_started, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&match_hud_play_started_tick, armGetSystemTick(), __ATOMIC_RELEASE);
  }
}

static void match_stamina_clear_side(uint32_t side) {
  if (side >= 2u)
    return;
  __atomic_fetch_and(&match_stamina_active_mask, ~(1u << side),
                     __ATOMIC_RELEASE);
  __atomic_store_n(&match_stamina_info_seen_tick[side], 0,
                   __ATOMIC_RELEASE);
}

static void match_stamina_hold_side(uint32_t side) {
  if (side >= 2u ||
      !(__atomic_load_n(&match_stamina_active_mask, __ATOMIC_ACQUIRE) &
        (1u << side)))
    return;
  // Cursor hand-off briefly exposes neither the old nor new PlayerNo. Keep
  // the last complete publication fresh until the replacement is complete.
  __atomic_store_n(&match_stamina_info_seen_tick[side], armGetSystemTick(),
                   __ATOMIC_RELEASE);
}

static void match_stamina_publish_from_model(void *model, uint32_t index) {
  HUD_DIAG_EVENT(0);
  if (!model || index >= 2u || !match_utility_info_is_inplay_time) {
    HUD_DIAG_EVENT(1);
    __atomic_store_n(&match_hud_inplay_tick, 0, __ATOMIC_RELEASE);
    match_stamina_clear_side(index);
    return;
  }

  const void *info = NULL;
  memcpy(&info, (const char *)model + 0x18, sizeof(info));
  // Native gauge visibility is not a match-lifecycle signal. In particular,
  // Info +0x1a30 has no verified scene-cover semantics; copying that gate can
  // silence the replacement HUD as well. Use in-play plus the explicit
  // replay/pause/loading owners in pes_controller_match_hud_inplay instead.
  if (!info || !match_utility_info_is_inplay_time(info)) {
    HUD_DIAG_EVENT(2);
    __atomic_store_n(&match_hud_inplay_tick, 0, __ATOMIC_RELEASE);
    match_stamina_clear_side(index);
    return;
  }

  __atomic_store_n(&match_hud_inplay_tick, armGetSystemTick(), __ATOMIC_RELEASE);

  const void *registry = match_global_registry_get_instance
      ? match_global_registry_get_instance() : NULL;
  match_hud_observe_ball_motion(registry);

  // Manager::UpdateNamePlateInfo maintains one 0x20-byte record per side.
  // Use this record for identity, not its above-head gauge visibility. The
  // fixed card must survive native cursor/gauge display changes during play.
  const char *record = (const char *)info + index * 0x20u;
  uint32_t team = 0;
  uint32_t player_no = 0;
  memcpy(&team, record + 0x18c, sizeof(team));
  memcpy(&player_no, record + 0x190, sizeof(player_no));
  if (team != index || player_no > 21u || player_no / 11u != index) {
    // ModelCursorName slots 2/3 use the per-side NPC record. Exhibition's
    // COM side has no controller gauge, but still owns an opponent nameplate.
    const char *npc = (const char *)info + index * 0x20u;
    memcpy(&team, npc + 0x48c, sizeof(team));
    memcpy(&player_no, npc + 0x490, sizeof(player_no));
    if (team != index || player_no > 21u || player_no / 11u != index) {
      HUD_DIAG_EVENT(3);
      match_stamina_hold_side(index);
      return;
    }
  }

  // Stamina simulation stays enabled natively even when GetDisp returns zero.
  // Read the live player value directly rather than a presentation-only copy.
  const void *player = registry && match_hud_get_player_info
      ? match_hud_get_player_info(registry, player_no) : NULL;
  if (!player || !match_hud_get_stamina_percentage) {
    HUD_DIAG_EVENT(4);
    match_stamina_hold_side(index);
    return;
  }
  const uint32_t percentage = match_hud_get_stamina_percentage(player);
  HUD_DIAG_EVENT(5);

  const uint32_t clamped = percentage > 100u ? 100u : percentage;
  __atomic_store_n(&match_stamina_power_milli[index], clamped * 10u,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_stamina_player_no[index], player_no,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_stamina_info_seen_tick[index], armGetSystemTick(),
                   __ATOMIC_RELEASE);
  __atomic_fetch_or(&match_stamina_active_mask, 1u << index,
                    __ATOMIC_RELEASE);
}

static uint32_t pause_stamina_disp(void *model, uint32_t index) {
  // Presentation only: disabled gauge drawing is not a reliable update clock.
  // CursorName publishes the shared live Info for the replacement cards.
  (void)model;
  (void)index;
  return 0u;
}

int pes_controller_nameplate_ready(void) {
  if (!pes_controller_match_hud_inplay()) return 0;
  const uint64_t seen=__atomic_load_n(&match_scoreboard_visible_tick,__ATOMIC_ACQUIRE);
  const uint64_t now=armGetSystemTick();
  return seen && now>=seen && armTicksToNs(now-seen)<=80000000ULL &&
      __atomic_load_n(&match_scoreboard_visible,__ATOMIC_ACQUIRE);
}

uint32_t pes_controller_stamina_bars(PesStaminaBarSnapshot *bars,
                                     uint32_t capacity) {
  if (!bars || !capacity || !pes_controller_nameplate_ready() ||
      pes_mobile_control_active_mode() == PES_MOBILE_CONTROL_UNKNOWN)
    return 0u;

  // Cache only complete snapshots. During a cursor hand-off the native
  // PlayerNo can become visible one frame before its tmpdb identity; keep the
  // previous complete card until the replacement is ready instead of
  // dropping and rebuilding the whole plate.
  static PesStaminaBarSnapshot presented[2];
  static uint32_t presented_mask;
  static uint32_t presented_session = UINT32_MAX;
  const uint32_t session = pes_controller_match_hud_session();
  if (presented_session != session) {
    presented_session = session;
    presented_mask = 0u;
    memset(presented, 0, sizeof(presented));
  }
  if (!__atomic_load_n(&pause_settings_show_nameplate, __ATOMIC_ACQUIRE))
    return 0u;
  PesControllerSnapshot surface = {0};
  pes_controller_surface_cached_snapshot(&surface);
  if (surface.surface != PES_CONTROLLER_SURFACE_NONE ||
      pes_controller_replay_active() || pes_controller_goal_demo_active() ||
      pes_controller_cinematic_skip_active() ||
      pes_controller_pause_skin_active() || pes_controller_pause_transition() ||
      pes_controller_match_result_skin() ||
      pes_controller_match_result_transition() ||
      pes_controller_virtual_cursor_context() != PES_VIRTUAL_CURSOR_NONE) {
    return 0u;
  }

  const uint32_t active_mask = __atomic_load_n(
      &match_stamina_active_mask, __ATOMIC_ACQUIRE);
  uint32_t count = 0;
  for (uint32_t side = 0; side < 2u && count < capacity; ++side) {
    if (!(active_mask & (1u << side)))
      continue;
    const uint64_t info_seen = __atomic_load_n(
        &match_stamina_info_seen_tick[side], __ATOMIC_ACQUIRE);
    // Sample the clock AFTER the producer timestamp. Otherwise an update
    // between the reads underflows unsigned subtraction and looks stale.
    const uint64_t now = armGetSystemTick();
    if (!info_seen || armTicksToNs(now - info_seen) > 80000000ULL)
      continue;

    PesStaminaBarSnapshot *bar = &bars[count];
    memset(bar, 0, sizeof(*bar));
    bar->x = (float)__atomic_load_n(
                 &match_stamina_anchor_x_milli[side], __ATOMIC_ACQUIRE) /
             1000.0f;
    bar->y = (float)__atomic_load_n(
                 &match_stamina_anchor_y_milli[side], __ATOMIC_ACQUIRE) /
             1000.0f;
    bar->width = 0.106f * (float)screen_width;
    bar->height = 0.0075f * (float)screen_height;
    bar->power = (float)__atomic_load_n(
                     &match_stamina_power_milli[side], __ATOMIC_ACQUIRE) /
                 1000.0f;
    bar->rgba = side == 0u ? 0x14d9b6ffu : 0x38bdf8ffu;
    bar->player_no = __atomic_load_n(
        &match_stamina_player_no[side], __ATOMIC_ACQUIRE);
    bar->side = side;
    if (!match_hud_player_info(bar)) {
#ifdef DEBUG_LOG
      ++hud_diag_identity_fail;
#endif
      if (!(presented_mask & (1u << side)))
        continue;
      *bar = presented[side];
    } else {
#ifdef DEBUG_LOG
      ++hud_diag_identity_ok;
#endif
      presented[side] = *bar;
      presented_mask |= 1u << side;
    }
    ++count;
  }
  return count;
}

int pes_controller_match_hud_inplay(void) {
  const uint64_t seen = __atomic_load_n(&match_hud_inplay_tick, __ATOMIC_ACQUIRE);
  PesControllerSnapshot surface = {0};
  pes_controller_surface_cached_snapshot(&surface);
  return seen && armTicksToNs(armGetSystemTick() - seen) <= 80000000ULL &&
      surface.surface == PES_CONTROLLER_SURFACE_NONE &&
      pes_mobile_control_active_mode() != PES_MOBILE_CONTROL_UNKNOWN &&
      !pes_controller_replay_active() && !pes_controller_goal_demo_active() &&
      !pes_controller_cinematic_skip_active() &&
      !pes_controller_fix_demo_skip_active() &&
      !pes_controller_pause_skin_active() && !pes_controller_pause_transition() &&
      !pes_controller_match_result_skin() && !pes_controller_match_result_transition() &&
      pes_controller_virtual_cursor_context() == PES_VIRTUAL_CURSOR_NONE;
}

uint32_t pes_controller_match_hud_session(void) {
  return __atomic_load_n(&match_hud_session_serial, __ATOMIC_ACQUIRE);
}

#ifdef DEBUG_LOG
void pes_controller_hud_diagnostic(uint32_t overlay_blockers, uint32_t cards,
                                   uint32_t draws, float alpha0, float alpha1) {
  static uint64_t last;
  const uint64_t now = armGetSystemTick();
  if (last && armTicksToNs(now - last) < 1000000000ULL) return;
  last = now;
  PesControllerSnapshot surface = {0};
  pes_controller_surface_cached_snapshot(&surface);
  const uint64_t seen = __atomic_load_n(&match_hud_inplay_tick, __ATOMIC_ACQUIRE);
  const uint64_t s0 = __atomic_load_n(&match_stamina_info_seen_tick[0], __ATOMIC_ACQUIRE);
  const uint64_t s1 = __atomic_load_n(&match_stamina_info_seen_tick[1], __ATOMIC_ACQUIRE);
  const uint64_t clock = armGetSystemTick();
  debugPrintf("[HUD-DIAG-v1] overlay=%x cards=%u draws=%u alpha=%.3f/%.3f live=%d age_ms=%llu/%llu/%llu surface=%u mobile=%u replay=%d goal=%d cinematic=%d fixdemo=%d pause=%d transition=%d result=%d result_transition=%d cursor=%u active=%u player=%u/%u power=%u/%u publish=%u badmodel=%u notinplay=%u badidentity=%u noregistry=%u published=%u identity_ok=%u identity_fail=%u\n",
      overlay_blockers, cards, draws, alpha0, alpha1, pes_controller_match_hud_inplay(),
      (unsigned long long)(seen ? armTicksToNs(clock-seen)/1000000u : UINT64_MAX),
      (unsigned long long)(s0 ? armTicksToNs(clock-s0)/1000000u : UINT64_MAX),
      (unsigned long long)(s1 ? armTicksToNs(clock-s1)/1000000u : UINT64_MAX),
      surface.surface, pes_mobile_control_active_mode(), pes_controller_replay_active(),
      pes_controller_goal_demo_active(), pes_controller_cinematic_skip_active(),
      pes_controller_fix_demo_skip_active(), pes_controller_pause_skin_active(),
      pes_controller_pause_transition(), pes_controller_match_result_skin(),
      pes_controller_match_result_transition(), pes_controller_virtual_cursor_context(),
      __atomic_load_n(&match_stamina_active_mask, __ATOMIC_ACQUIRE),
      __atomic_load_n(&match_stamina_player_no[0], __ATOMIC_ACQUIRE),
      __atomic_load_n(&match_stamina_player_no[1], __ATOMIC_ACQUIRE),
      __atomic_load_n(&match_stamina_power_milli[0], __ATOMIC_ACQUIRE),
      __atomic_load_n(&match_stamina_power_milli[1], __ATOMIC_ACQUIRE),
      __atomic_load_n(&hud_diag_publish[0], __ATOMIC_RELAXED),
      __atomic_load_n(&hud_diag_publish[1], __ATOMIC_RELAXED),
      __atomic_load_n(&hud_diag_publish[2], __ATOMIC_RELAXED),
      __atomic_load_n(&hud_diag_publish[3], __ATOMIC_RELAXED),
      __atomic_load_n(&hud_diag_publish[4], __ATOMIC_RELAXED),
      __atomic_load_n(&hud_diag_publish[5], __ATOMIC_RELAXED),
      hud_diag_identity_ok, hud_diag_identity_fail);
}
#endif

int pes_controller_game_speed_debug(PesGameSpeedDebug *snapshot) {
  if (!snapshot)
    return 0;
  const uint32_t apply_count = __atomic_load_n(
      &pause_game_speed_debug_apply_count, __ATOMIC_ACQUIRE);
  if (!apply_count)
    return 0;
  snapshot->tmpdb_value = __atomic_load_n(
      &pause_game_speed_debug_tmpdb, __ATOMIC_ACQUIRE);
  snapshot->registry_value = __atomic_load_n(
      &pause_game_speed_debug_registry, __ATOMIC_ACQUIRE);
  snapshot->target_fps = __atomic_load_n(
      &pause_game_speed_debug_target_fps, __ATOMIC_ACQUIRE);
  uint32_t runtime_fps_milli = __atomic_load_n(
      &pause_game_speed_debug_runtime_fps_milli, __ATOMIC_ACQUIRE);
  // Status owns the value consumed by the match loop. Refresh only while this
  // opt-in debug line is visible so LIVE remains live rather than a snapshot
  // from the exact frame in which the pause action was applied.
  if (pause_basic_status_get_pes_module_thread_fps) {
    const float runtime_fps = pause_basic_status_get_pes_module_thread_fps();
    if (runtime_fps > 0.0f && runtime_fps < 1000.0f)
      runtime_fps_milli = (uint32_t)(runtime_fps * 1000.0f + 0.5f);
  }
  snapshot->runtime_fps_milli = runtime_fps_milli;
  snapshot->apply_count = apply_count;
  return 1;
}

uint32_t pes_controller_pause_settings_focus(void) { return pause_settings_focus; }
uint32_t pes_controller_pause_settings_count(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active())
    return __atomic_load_n(&pause_settings_page, __ATOMIC_ACQUIRE) ==
        PAUSE_SETTINGS_PAGE_CAMERA ? 1u : 6u;
#endif
  return __atomic_load_n(&pause_settings_page, __ATOMIC_ACQUIRE) ==
                 PAUSE_SETTINGS_PAGE_CAMERA
             ? (__atomic_load_n(&pause_camera_dynamic_wide_custom,
                                 __ATOMIC_ACQUIRE) ||
                __atomic_load_n(&pause_camera_stadium_v2,
                                 __ATOMIC_ACQUIRE) ? 1u : 4u)
             : 7u;
}
const char *pes_controller_pause_settings_title(void) {
  return __atomic_load_n(&pause_settings_page, __ATOMIC_ACQUIRE) ==
                 PAUSE_SETTINGS_PAGE_CAMERA
             ? "CAMERA SETTINGS"
             : "GENERAL SETTINGS";
}
const char *pes_controller_pause_settings_label(uint32_t index) {
  static const char *const general[] = {
      "RADAR", "GAME SPEED", "NEXT TARGET INDICATOR",
      "SHOW NAME PLATE", "SHOW REPLAY", "CHANT SFX", "COMMENTARY"};
  static const char *const camera[] = {
      "CAMERA TYPE", "CAMERA HEIGHT", "CAMERA DISTANCE", "CAMERA ANGLE"};
  const uint32_t page = __atomic_load_n(&pause_settings_page,
                                         __ATOMIC_ACQUIRE);
  if (page == PAUSE_SETTINGS_PAGE_CAMERA)
    return index < 4u ? camera[index] : "";
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) {
    if (index >= 6u) return "";
    if (index == 5u) index = 6u;
  }
#endif
  return index < 7u ? general[index] : "";
}
static _Alignas(4) uint32_t match_gameplan_pause_route;
static _Alignas(4) uint32_t match_result_input_action;
static ResultExitConfirm match_result_top_menu_confirm;
static _Alignas(4) uint32_t match_result_exit_requested;
static _Alignas(8) uint64_t match_fix_demo_skip_seen_tick;
static _Alignas(8) uint64_t match_tutorial_guide_seen_tick;
static _Alignas(8) uintptr_t match_inmatch_tutorial_owner;
static _Alignas(8) uint64_t match_inmatch_tutorial_seen_tick;
static _Alignas(4) uint32_t match_inmatch_tutorial_play_pending;
static void *match_result_window;
static _Alignas(4) uint32_t match_postmatch_custom_active;
static _Alignas(4) uint32_t match_postmatch_custom_page;
static _Alignas(4) uint32_t match_postmatch_custom_focus;
static _Alignas(4) uint32_t match_postmatch_custom_action;
static void *match_postmatch_window;
// The half/full time result pages are drawn by the custom overlay with the
// exact pause layout; only the card row changes with the match state.
static _Alignas(4) uint32_t match_result_surface;
static _Alignas(4) uint32_t match_result_surface_focus;
static _Alignas(4) uint32_t match_result_skin_ready;
static _Alignas(4) uint32_t match_result_final_seen;
static _Alignas(4) uint32_t match_result_half_menu_seen;
static _Alignas(4) uint32_t match_result_page;
static _Alignas(4) uint32_t match_postmatch_from_result;
static _Alignas(8) uint64_t match_result_action_tick;
static _Alignas(8) uint64_t match_result_handoff_tick;
static _Alignas(8) uint64_t match_result_cover_tick;
static _Alignas(8) uint64_t match_result_seen_tick;
static _Alignas(8) uint64_t match_result_started_tick;
static _Alignas(8) uint64_t match_gameplan_seen_tick;
static _Alignas(8) uint64_t match_kicker_select_seen_tick;
static _Alignas(4) uint32_t match_native_setplay_context;
static _Alignas(4) uint32_t match_native_free_kick_offside;
static _Alignas(8) uint64_t match_native_free_kick_seen_tick;
// Penalty units for the kicker and goalkeeper are evaluated independently.
// A single global role lets whichever unit runs last steal the input surface,
// which made P1's LS behave like a keeper swipe and left P2 with no controls.
static _Alignas(4) uint32_t match_penalty_role_by_pad[2];
static _Alignas(8) uint64_t match_penalty_seen_tick_by_pad[2];
// ThinkUnitList has the exact local PadAccessor binding and is authoritative
// in the 2P lab.  The mobile Main callbacks remain a fallback for Exhibition
// and for the short interval before a list heartbeat arrives.
static _Alignas(4) uint32_t match_penalty_role_source_by_pad[2];
// Android's ScreenTap queue is process-global, so two local penalty units can
// otherwise inspect the same directional flick. The input thread publishes a
// short-lived role owner around each synthetic swipe; the opposite unit is
// ignored for that window and cannot turn a P2 keeper flick into P1's kick.
static _Alignas(4) uint32_t match_penalty_touch_owner_role;
static _Alignas(4) uint32_t match_penalty_touch_owner_pad;
static _Alignas(8) uint64_t match_penalty_touch_owner_started_tick;
static _Alignas(8) uintptr_t match_button_setplay_owner;
static _Alignas(8) uint64_t match_button_setplay_seen_tick;
static _Alignas(4) uint32_t match_button_setplay_mask;
static _Alignas(4) uint32_t match_button_setplay_visible;
static _Alignas(4) uint32_t match_button_setplay_pending_type;
static _Alignas(4) uint32_t match_button_setplay_pending_generation;
static _Alignas(4) uint32_t match_button_setplay_pending_pad;
static _Alignas(8) uint64_t match_button_setplay_pending_tick;
// Low 32 bits hold the semantic controller surface; high 32 bits are a
// transition generation. Heartbeat refreshes intentionally do not advance it.
static _Alignas(8) uint64_t match_controller_surface_word;
#define MATCH_KICKER_SELECTOR_MAX_PLAYERS 11u
typedef struct {
  uint32_t order_no;
  uint32_t player_id;
  uint32_t current;
  uint32_t ability;
  uint32_t portrait_id;
  char name[48];
  char position[8];
  char foot[16];
} MatchKickerSelectorPlayer;
static MatchKickerSelectorPlayer
    match_kicker_selector_players[2][MATCH_KICKER_SELECTOR_MAX_PLAYERS];
static _Alignas(4) uint32_t match_kicker_selector_bank;
static _Alignas(4) uint32_t match_kicker_selector_count;
static _Alignas(4) uint32_t match_kicker_selector_focus;
static _Alignas(4) uint32_t match_kicker_selector_context;
static _Alignas(4) uint32_t match_kicker_selector_armed;
static _Alignas(4) uint32_t match_kicker_selector_open;
static _Alignas(4) uint32_t match_kicker_selector_pending_action;
static _Alignas(4) uint32_t match_kicker_selector_owner_pad = UINT32_MAX;
static _Alignas(8) uintptr_t match_kicker_selector_button_owner;
static int match_native_demo_active_at(uint64_t now, uintptr_t *owner_out);

enum {
  EXHIBITION_STRATEGY_NONE = 0,
  EXHIBITION_STRATEGY_EDIT = 1,
  EXHIBITION_STRATEGY_START = 2,
};

enum {
  MATCH_POSTMATCH_PAGE_ROOT = 0,
  MATCH_POSTMATCH_PAGE_GAMEPLAN = 1,
  MATCH_POSTMATCH_PAGE_SUBSTITUTION = 2,
  MATCH_POSTMATCH_PAGE_FORMATION = 3,
};

// Every custom result flow covers both native pages: the stats overview and
// the following menu. The stats pages carry a single continuation card, the
// menu pages carry the cards the match state allows.
enum {
  MATCH_RESULT_SURFACE_NONE = 0,
  MATCH_RESULT_SURFACE_HALF_STATS = 1,
  MATCH_RESULT_SURFACE_HALF_MENU = 2,
  MATCH_RESULT_SURFACE_FULL_STATS = 3,
  MATCH_RESULT_SURFACE_FULL_MENU = 4,
};

// Which native class is on screen. The drawn surface answers "what does this
// break look like"; the page answers "whose methods may be called", and the
// two no longer agree once an intermission turns out to be full time.
enum {
  MATCH_RESULT_PAGE_NONE = 0,
  MATCH_RESULT_PAGE_STATS = 1,
  MATCH_RESULT_PAGE_INTERVAL = 2,
  MATCH_RESULT_PAGE_FINAL = 3,
};

// match::MatchPhase, as named by match::registry::GetMatchPhaseString.
enum {
  MATCH_PHASE_HALFTIME = 2,
  MATCH_PHASE_EX_TIME = 4,
  MATCH_PHASE_EX_INTERVAL = 6,
  MATCH_PHASE_PREV_PKMATCH = 8,
  MATCH_PHASE_PKMATCH = 9,
  MATCH_PHASE_END = 10,
  MATCH_PHASE_INVALID = 0xffffffffu,
};

// match2D::Utility::Function::GetPhaseStartMinute walks exactly this chain:
// GlobalRegistry::s_pInstance -> MatchInfo at +0x4f0 -> MatchPhase at +0x1168.
// Every link is checked because the registry is torn down between matches.
static uint32_t match_result_current_phase(void) {
  if (!match_global_registry_get_instance)
    return MATCH_PHASE_INVALID;
  const void *registry = match_global_registry_get_instance();
  if (!registry)
    return MATCH_PHASE_INVALID;
  const void *info = NULL;
  memcpy(&info, (const uint8_t *)registry + 0x4f0, sizeof(info));
  if (!info)
    return MATCH_PHASE_INVALID;
  uint32_t phase = MATCH_PHASE_INVALID;
  memcpy(&phase, (const uint8_t *)info + 0x1168, sizeof(phase));
#ifdef DEBUG_LOG
  static uint32_t logged_phase=UINT32_MAX;
  if(ml_frontend_match_active() && phase!=logged_phase) {
    logged_phase=phase;
    debugPrintf("ml-v5-diag: native phase=%u\n",phase);
  }
#endif
  return phase > MATCH_PHASE_END ? MATCH_PHASE_INVALID : phase;
}

// MatchResultTeamStats and MatchResultMainMenuHalfTime are both reused for
// every break in play. Only HALFTIME and EX_INTERVAL resume the same segment;
// EX_TIME, PREV_PKMATCH and END are full-time surfaces that either offer a
// continuation or end the match. Without a readable phase this falls back to
// the "half-time menu already seen" latch that shipped before.
static uint32_t match_result_interval_surface(uint32_t half, uint32_t full) {
  const uint32_t phase = match_result_current_phase();
  if (phase == MATCH_PHASE_INVALID)
    return __atomic_load_n(&match_result_half_menu_seen, __ATOMIC_ACQUIRE)
               ? full : half;
  return phase == MATCH_PHASE_HALFTIME || phase == MATCH_PHASE_EX_INTERVAL
             ? half : full;
}

// True from the moment a card is confirmed until the next page announces
// itself. A page that has been told to continue or to leave is already being
// torn down, so re-arming its surface, skin or cursor fights the native
// transition and can leave the flow stranded on the match scene. The window is
// bounded so a page that never announces itself cannot disable the skin for
// good; it self-heals into the previous always-re-arm behaviour.
static int match_result_handoff_active(void) {
  const uint64_t tick =
      __atomic_load_n(&match_result_handoff_tick, __ATOMIC_ACQUIRE);
  if (!tick)
    return 0;
  if (armTicksToNs(armGetSystemTick() - tick) < 3000000000ULL)
    return 1;
  __atomic_store_n(&match_result_handoff_tick, 0, __ATOMIC_RELEASE);
  return 0;
}

// A freshly constructed result page owns the surface again.
static void match_result_clear_handoff(void) {
  __atomic_store_n(&match_result_handoff_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_exit_requested, 0, __ATOMIC_RELEASE);
  // Readiness belongs to the native page that produced it. The next result
  // page must hide its own nodes before the transition can be uncovered.
  __atomic_store_n(&match_result_skin_ready, 0, __ATOMIC_RELEASE);
}

enum {
  MAIN_MENU_INFO_CLOSED = 0,
  MAIN_MENU_INFO_CREDITS = 1,
  MAIN_MENU_INFO_TWO_PLAYER = 2,
  MAIN_MENU_INFO_PLAYLIST = 3,
  MAIN_MENU_INFO_KICKOFF = 4,
  MAIN_MENU_INFO_MINI_SOCCER = 5,
};

enum {
  MAIN_MENU_2P_TEAM_SELECTOR_CLOSED =
      PES_2P_TEAM_SELECTOR_PHASE_CLOSED,
  MAIN_MENU_2P_TEAM_SELECTOR_LEAGUE =
      PES_2P_TEAM_SELECTOR_PHASE_LEAGUE,
  MAIN_MENU_2P_TEAM_SELECTOR_TEAM = PES_2P_TEAM_SELECTOR_PHASE_TEAM,
};

enum {
  MAIN_MENU_2P_PREMATCH_PAGE_MAIN = 0,
  MAIN_MENU_2P_PREMATCH_PAGE_KITS = 1,
  MAIN_MENU_2P_PREMATCH_PAGE_STADIUM = 2,
};

enum {
  MAIN_MENU_2P_PREMATCH_BOOT_NONE = 0,
  MAIN_MENU_2P_PREMATCH_BOOT_HUB = 1,
};

enum {
  MAIN_MENU_2P_TRANSITION_NONE = 0,
  MAIN_MENU_2P_TRANSITION_LOADING = 1,
  MAIN_MENU_2P_TRANSITION_VS = 2,
};

#define MAIN_MENU_2P_LEAGUE_COUNT exhibition_selection_group_count()
#define MAIN_MENU_2P_TEAM_VISIBLE_ROWS 5u

enum {
  MATCH_PAUSE_PAGE_ROOT = 0,
  MATCH_PAUSE_PAGE_GAMEPLAN = 1,
  MATCH_PAUSE_PAGE_SUBSTITUTION = 2,
  MATCH_PAUSE_PAGE_FORMATION = 3,
};

enum {
  EXHIBITION_NESTED_NONE = 0,
  EXHIBITION_NESTED_SHORT_LIST = 1,
  EXHIBITION_NESTED_LONG_LIST = 2,
};

enum {
  EXHIBITION_TEAM_POPUP_CLOSED = 0,
  EXHIBITION_TEAM_POPUP_CATEGORY = 1,
  EXHIBITION_TEAM_POPUP_TEAM = 2,
};

static void exhibition_open_match_settings(void *window);
static void exhibition_open_cpu_level(void);
static void exhibition_set_matchmaking_visible(void *window,
                                                uint32_t visible);
static uint64_t exhibition_search_focus_now_ms(void);
static void exhibition_select_team(uint32_t side, uint32_t team_id);
static void exhibition_adjust_match_setting(int direction);
static void exhibition_refresh_match_conditions(void);
static uint32_t exhibition_match_settings_first_index(void);
static uint64_t main_menu_focus_now_ms(void);
static void pes_exhibition_strategy_footer(void *window,
                                           uint32_t footer_key);
static void main_menu_video_adjust(int direction);
static void main_menu_video_apply_current(void);
static void main_menu_video_close(void);
static void main_menu_info_close(void);
static const char *player_commentary_failure_line(uint32_t index);
static void main_menu_apply_focus(uint32_t index);
static void main_menu_activate_match_mode(uint32_t mode);
static void main_menu_activate_cup_fixture(void);
static void main_menu_activate_league_fixture(void);
static void player_commentary_roster_invalidate(void);
static void main_menu_2p_team_selector_open(void);
static void main_menu_2p_team_selector_close(void);
static int main_menu_start_two_player_match(void);
static int main_menu_start_exhibition_match(void);
static void main_menu_2p_team_selector_process_pending(void);
static void main_menu_2p_team_selector_refresh_ratings(void);
static void main_menu_2p_prematch_hub_process_pending(void);
static void main_menu_2p_prematch_hub_cache_lineups(void);
static void main_menu_2p_native_uniform_open(void);
static void main_menu_2p_native_uniform_close(void);
static void main_menu_2p_native_uniform_track_init(void);
static void main_menu_2p_native_uniform_select(uint32_t side);
static void main_menu_2p_uniform_preview_clear_pending(void);
static void main_menu_2p_uniform_preview_load(uint32_t side);
static int main_menu_require_two_controller_slots(int preserve_match_ui);
static void native_lab_assign_matchplan_pads(void *data);
static int exhibition_gameplan_open_custom(void);
static void exhibition_gameplan_process_pending(void);
static void exhibition_gameplan_reset(void);
static const char *exhibition_team_name(uint32_t team_id);

#include "manager_league_native_plan.inc"

static uint32_t exhibition_physical_team_raw(uint32_t logical_team_id) {
  return exhibition_team_catalog_physical(logical_team_id);
}

static uint32_t exhibition_logical_team_id(uint32_t team_id) {
  uint32_t logical = exhibition_team_catalog_logical(team_id);
  if (logical)
    return logical;
  const ExhibitionTeamCatalogEntry *direct =
      exhibition_team_catalog_find(team_id);
  if (direct && direct->physical_team_id == team_id)
    return team_id;
  if ((team_id & 0x3fffu) == 0u) {
    const uint32_t decoded = team_id >> 14;
    logical = exhibition_team_catalog_logical(decoded);
    if (logical)
      return logical;
    direct = exhibition_team_catalog_find(decoded);
    if (direct && direct->physical_team_id == decoded)
      return decoded;
  }
  return 0u;
}

static uint32_t exhibition_native_team_id(uint32_t logical_team_id) {
  return exhibition_physical_team_raw(logical_team_id) << 14;
}
static void *exhibition_get_tmpdb_match(void);
static void exhibition_gameplan_refresh_uniform_choices(void);
static void exhibition_gameplan_change_uniform(uint32_t side, int direction);
static void exhibition_apply_selected_uniforms(void *match);
static void exhibition_discard_pre_strategy_squad_snapshot(void);
static int exhibition_capture_pre_strategy_squad_snapshot(void);
static int exhibition_rebase_prepared_matchplan(void);
static uint32_t exhibition_restore_pre_strategy_squad_snapshot(void);
static void live_gameplan_capture_identity(void);
static void *exhibition_find_root_node(void *root, const char *name);
static void pes_virtual_cursor_activate(uint32_t context, uint32_t x,
                                        uint32_t y);

static void exhibition_nested_back_expire(void) {
  if (!__atomic_load_n(&exhibition_nested_back_pending, __ATOMIC_ACQUIRE))
    return;
  const uint64_t started =
      __atomic_load_n(&exhibition_nested_back_started_ms, __ATOMIC_ACQUIRE);
  if (started && exhibition_search_focus_now_ms() - started >= 700) {
    __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_back_pending, 0, __ATOMIC_RELEASE);
    exhibition_popup_focus_index = 0;
    exhibition_popup_focus_direction = 0;
  }
}

static const ExhibitionTeamCategory *exhibition_team_category_at(
    uint32_t index) {
  return exhibition_selection_group_at(index);
}

static const ExhibitionTeamCategory *exhibition_team_category(void) {
  return exhibition_team_category_at(exhibition_team_category_index);
}

static const char *exhibition_team_name(uint32_t team_id);

static uint32_t exhibition_custom_team_item_count(void) {
  if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ==
      EXHIBITION_TEAM_POPUP_TEAM) {
    const ExhibitionTeamCategory *category = exhibition_team_category();
    return category ? category->team_count : 0;
  }
  return MAIN_MENU_2P_LEAGUE_COUNT;
}

static uint32_t main_menu_2p_team_selector_item_count(uint32_t pad) {
  if (pad > 1)
    return 0;
  const uint32_t phase = main_menu_2p_team_selector_phase[pad];
  if (phase == MAIN_MENU_2P_TEAM_SELECTOR_LEAGUE)
    return MAIN_MENU_2P_LEAGUE_COUNT;
  if (phase == MAIN_MENU_2P_TEAM_SELECTOR_TEAM) {
    const uint32_t league = main_menu_2p_team_selector_league[pad];
    const ExhibitionTeamCategory *category =
        exhibition_team_category_at(league);
    return category ? category->team_count : 0;
  }
  return 0;
}

static const ExhibitionTeamCategory *main_menu_2p_team_selector_category(
    uint32_t pad) {
  if (pad > 1 || main_menu_2p_team_selector_league[pad] >=
                     MAIN_MENU_2P_LEAGUE_COUNT)
    return NULL;
  return exhibition_team_category_at(
      main_menu_2p_team_selector_league[pad]);
}

static uint32_t main_menu_2p_team_selector_badge_for_team(uint32_t team_id) {
  return exhibition_team_catalog_badge(team_id);
}

static uint32_t main_menu_2p_team_selector_team_index(uint32_t league,
                                                       uint32_t team_id) {
  if (league >= MAIN_MENU_2P_LEAGUE_COUNT)
    return 0;
  const ExhibitionTeamCategory *category = exhibition_team_category_at(league);
  if (!category)
    return 0;
  for (uint32_t index = 0; index < category->team_count; index++) {
    if (category->teams[index] == team_id)
      return index;
  }
  return 0;
}

static uint32_t main_menu_2p_team_selector_centered_scroll(uint32_t count,
                                                            uint32_t focus) {
  if (count <= MAIN_MENU_2P_TEAM_VISIBLE_ROWS)
    return 0;
  const uint32_t half = MAIN_MENU_2P_TEAM_VISIBLE_ROWS / 2u;
  if (focus <= half)
    return 0;
  if (focus + half >= count)
    return count - MAIN_MENU_2P_TEAM_VISIBLE_ROWS;
  return focus - half;
}

static uint32_t main_menu_2p_team_selector_focused_team(uint32_t pad) {
  if (pad > 1 || main_menu_2p_team_selector_phase[pad] !=
                     MAIN_MENU_2P_TEAM_SELECTOR_TEAM)
    return 0;
  const ExhibitionTeamCategory *category =
      main_menu_2p_team_selector_category(pad);
  const uint32_t focus = main_menu_2p_team_selector_focus[pad];
  return category && focus < category->team_count
             ? category->teams[focus]
             : 0;
}

static uint32_t main_menu_2p_team_selector_grade_half_steps(
    uint32_t overall) {
  // Custom selector scale for the visible FW/MF/DF mean, not the native
  // full-squad grade curve. Keep this monotonic and identical for both sources.
  if (overall > 87u)
    return 10u;
  if (overall > 82u)
    return 9u;
  if (overall > 79u)
    return 8u;
  if (overall >= 73u)
    return 7u;
  if (overall >= 67u)
    return 6u;
  if (overall >= 62u)
    return 5u;
  if (overall >= 57u)
    return 4u;
  if (overall >= 52u)
    return 3u;
  return 2u;
}

static void main_menu_2p_team_selector_invalidate_rating(uint32_t pad) {
  if (pad > 1)
    return;
  __atomic_store_n(&main_menu_2p_team_selector_rating_forward[pad], 0,
                   __ATOMIC_RELAXED);
  __atomic_store_n(&main_menu_2p_team_selector_rating_midfield[pad], 0,
                   __ATOMIC_RELAXED);
  __atomic_store_n(&main_menu_2p_team_selector_rating_defence[pad], 0,
                   __ATOMIC_RELAXED);
  __atomic_store_n(
      &main_menu_2p_team_selector_rating_grade_half_steps[pad], 0,
      __ATOMIC_RELAXED);
  __atomic_store_n(&main_menu_2p_team_selector_rating_team[pad], UINT32_MAX,
                   __ATOMIC_RELEASE);
}

static void main_menu_2p_team_selector_refresh_ratings(void) {
  const int cup_picker = competition_frontend_cup_team_picker_active();
  if (!cup_picker &&
      !__atomic_load_n(&main_menu_2p_team_selector_active,
                       __ATOMIC_ACQUIRE))
    return;
  for (uint32_t pad = 0; pad < (cup_picker ? 1u : 2u); pad++) {
    const uint32_t team_id =
        cup_picker ? competition_frontend_cup_picker_focused_team()
                   : main_menu_2p_team_selector_focused_team(pad);
    if (__atomic_load_n(&main_menu_2p_team_selector_rating_team[pad],
                        __ATOMIC_ACQUIRE) == team_id)
      continue;

    uint32_t forward = 0;
    uint32_t midfield = 0;
    uint32_t defence = 0;
    uint32_t grade_half_steps = 0;
    uint32_t position_average = 0;
    if (team_id && exhibition_pesdb_team_rating(
                       team_id, &forward, &midfield, &defence)) {
      // Keep the stars tied to the three visible position bars instead of the
      // generated PESDB overall, which includes the full starting XI.
      position_average = (forward + midfield + defence + 1u) / 3u;
      grade_half_steps =
          main_menu_2p_team_selector_grade_half_steps(position_average);
    } else if (team_id && exhibition_get_position_overall) {
      // BroadRoleKind in this PES21 mobile database is ordered DEF/MF/FW.
      // Selector data stores the compact master ID (100 = Arsenal), whereas
      // common::TeamId stores that value in bits 14+. Passing the compact ID
      // resolves the same fallback record for every club (39/39/39).
      const uint32_t native_team_id =
          exhibition_native_team_id(team_id);
      defence = exhibition_get_position_overall(&native_team_id, 0u);
      midfield = exhibition_get_position_overall(&native_team_id, 1u);
      forward = exhibition_get_position_overall(&native_team_id, 2u);
      if (forward <= 100u && midfield <= 100u && defence <= 100u &&
          forward && midfield && defence) {
        position_average = (forward + midfield + defence + 1u) / 3u;
        grade_half_steps =
            main_menu_2p_team_selector_grade_half_steps(position_average);
      } else {
        forward = 0;
        midfield = 0;
        defence = 0;
      }
    }

    __atomic_store_n(&main_menu_2p_team_selector_rating_forward[pad],
                     forward, __ATOMIC_RELAXED);
    __atomic_store_n(&main_menu_2p_team_selector_rating_midfield[pad],
                     midfield, __ATOMIC_RELAXED);
    __atomic_store_n(&main_menu_2p_team_selector_rating_defence[pad],
                     defence, __ATOMIC_RELAXED);
    __atomic_store_n(
        &main_menu_2p_team_selector_rating_grade_half_steps[pad],
        grade_half_steps, __ATOMIC_RELAXED);
    // Publish the key last. Readers accept the values only when this cached
    // ID still matches the currently focused club.
    __atomic_store_n(&main_menu_2p_team_selector_rating_team[pad], team_id,
                     __ATOMIC_RELEASE);
    if (team_id && grade_half_steps)
      debugPrintf("UE4 menu: team rating pad=%u team=%u FW=%u MF=%u DF=%u "
                  "stars=%u/2\n",
                  pad, team_id, forward, midfield, defence,
                  grade_half_steps);
  }
}

static void main_menu_2p_team_selector_open(void) {
  player_commentary_roster_invalidate();
  main_menu_2p_uniform_preview_clear_pending();
  exhibition_discard_pre_strategy_squad_snapshot();
  exhibition_gameplan_reset();
  __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
  __atomic_store_n(&main_menu_2p_prematch_hub_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_hub_page,
                   MAIN_MENU_2P_PREMATCH_PAGE_MAIN, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_kit_input_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_close_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_window, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_closing, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_complete, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_ticks, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                   MAIN_MENU_2P_PREMATCH_BOOT_NONE, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_return_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_selector_postbootstrap_host, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_transition_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_transition_kind,
                   MAIN_MENU_2P_TRANSITION_NONE, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_active_side, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_start_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_close_pending, 0,
                   __ATOMIC_RELEASE);
  for (uint32_t pad = 0; pad < 2; pad++) {
    // Opening 2P always starts a new selection session. Do not inherit the
    // last exhibition HOME/AWAY ids or the league visited before cancelling.
    main_menu_2p_team_selector_league[pad] = 0;
    main_menu_2p_team_selector_team[pad] = 0;
    main_menu_2p_team_selector_phase[pad] =
        MAIN_MENU_2P_TEAM_SELECTOR_LEAGUE;
    main_menu_2p_team_selector_focus[pad] = 0;
    main_menu_2p_team_selector_scroll[pad] = 0;
    main_menu_2p_team_selector_confirmed[pad] = 0;
    main_menu_2p_team_selector_input_armed[pad] = 0;
    main_menu_2p_team_selector_invalidate_rating(pad);
    __atomic_store_n(&exhibition_selected_uniform_valid[pad], 0,
                     __ATOMIC_RELEASE);
  }
  // In Exhibition mode the second panel is a staged COM target.  Keep both
  // panels visible, but only the HOME cursor is live until its confirmation.
  if (__atomic_load_n(&main_menu_2p_team_selector_exhibition_mode,
                      __ATOMIC_ACQUIRE)) {
    main_menu_2p_team_selector_active_side = 0;
    main_menu_2p_team_selector_confirmed[0] = 0;
    main_menu_2p_team_selector_confirmed[1] = 0;
  }
  // The stock page remains behind the full-screen overlay as a safe render
  // host, but it must not receive the selector's A/B or directional input.
  __atomic_store_n(&main_menu_controller_active, 0, __ATOMIC_RELEASE);
  debugPrintf("UE4 menu: opened custom 2P team selector leagues=%u\n",
              MAIN_MENU_2P_LEAGUE_COUNT);
}

static void main_menu_2p_team_selector_close(void) {
  /* This teardown calls native code and must run on the game thread. Do not
   * consume the return request until the native flow host is available. */
  void *return_listener = exhibition_flow_listener_instance
      ? *exhibition_flow_listener_instance : NULL;
  if (__atomic_load_n(&main_menu_2p_selector_postbootstrap_host, __ATOMIC_ACQUIRE) &&
      (!return_listener || !exhibition_flow_direct_set)) {
    __atomic_store_n(&main_menu_2p_team_selector_close_pending, 1u, __ATOMIC_RELEASE);
    return;
  }
  main_menu_2p_uniform_preview_clear_pending();
  exhibition_discard_pre_strategy_squad_snapshot();
  exhibition_gameplan_reset();
#if PES_MINI_SOCCER_EXPERIMENT
  mini_soccer_end();
#endif
  const int exhibition_mode = __atomic_exchange_n(
      &main_menu_2p_team_selector_exhibition_mode, 0, __ATOMIC_ACQ_REL);
  const int postbootstrap = __atomic_exchange_n(
      &main_menu_2p_selector_postbootstrap_host, 0, __ATOMIC_ACQ_REL);
  if (postbootstrap) {
    __atomic_store_n(&main_menu_2p_transition_active, 1,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_transition_kind,
                     MAIN_MENU_2P_TRANSITION_LOADING, __ATOMIC_RELEASE);
  }
  __atomic_store_n(&main_menu_2p_team_selector_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_exhibition_mode, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_active_side, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_start_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_close_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_hub_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_kit_input_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_close_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_window, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_closing, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_complete, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_ticks, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                   MAIN_MENU_2P_PREMATCH_BOOT_NONE, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_return_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_selector_postbootstrap_host, 0,
                   __ATOMIC_RELEASE);
  for (uint32_t pad = 0; pad < 2; pad++) {
    main_menu_2p_team_selector_phase[pad] =
        MAIN_MENU_2P_TEAM_SELECTOR_CLOSED;
    main_menu_2p_team_selector_focus[pad] = 0;
    main_menu_2p_team_selector_scroll[pad] = 0;
    main_menu_2p_team_selector_league[pad] = 0;
    main_menu_2p_team_selector_team[pad] = 0;
    main_menu_2p_team_selector_confirmed[pad] = 0;
    main_menu_2p_team_selector_input_armed[pad] = 0;
    main_menu_2p_team_selector_invalidate_rating(pad);
  }
  __atomic_store_n(&main_menu_controller_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_hub_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0,
                   __ATOMIC_RELEASE);
  if (postbootstrap) {
    // DirectSet invalidates the old tile objects. Keep the custom transition
    // visible and defer repainting focus until the rebuilt Match page calls
    // pes_main_menu_simplify; touching main_menu_tiles here caused the
    // hub -> selector -> tiles crash.
    __atomic_store_n(&main_menu_restore_focus_pending,
                     exhibition_mode ? 1u : 3u,
                     __ATOMIC_RELEASE); // encoded tile index + 1
    main_menu_match_page = NULL;
    memset(main_menu_tiles, 0, sizeof(main_menu_tiles));
    native_pad_lab_reset();
    __atomic_store_n(&native_gamepad_lab_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&native_gamepad_lab_autostart, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&native_gamepad_lab_two_player, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_requested, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_session_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_searching_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_team_select_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_search_refresh_pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_return_to_selector, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_strategy_pending, 0, __ATOMIC_RELEASE);
    exhibition_search_window = NULL;
    void *listener = exhibition_flow_listener_instance
                         ? *exhibition_flow_listener_instance
                         : NULL;
    if (listener && exhibition_flow_direct_set) {
      // PreMainMenuCheck re-enters the one-time myClub onboarding flow and
      // can display "Let's try it out" over our rebuilt tiles. MenuMain is
      // the actual page target after that pre-check and preserves the compact
      // menu hook without reopening onboarding.
      static const char main_menu_flow[] = "MyClub/MainMenu/MenuMain";
      exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                                 main_menu_flow);
    }
  } else {
    main_menu_apply_focus(exhibition_mode ? 0u : 2u);
  }
  debugPrintf("UE4 menu: custom 2P team selector cancelled\n");
}

static void main_menu_2p_team_selector_move(uint32_t pad, int direction) {
  if (pad > 1 || !direction)
    return;
  const uint32_t count = main_menu_2p_team_selector_item_count(pad);
  if (!count)
    return;
  uint32_t focus = main_menu_2p_team_selector_focus[pad];
  if (focus >= count)
    focus = count - 1;
  const uint32_t old = focus;
  if (direction == 1 && focus > 0)
    focus--;
  else if (direction == 2 && focus + 1 < count)
    focus++;
  if (focus != old)
    main_menu_2p_team_selector_confirmed[pad] = 0;
  main_menu_2p_team_selector_focus[pad] = focus;
  main_menu_2p_team_selector_scroll[pad] =
      main_menu_2p_team_selector_centered_scroll(count, focus);
}

static int main_menu_2p_team_selector_confirm(uint32_t pad) {
  if (pad > 1)
    return 0;
  const uint32_t count = main_menu_2p_team_selector_item_count(pad);
  uint32_t focus = main_menu_2p_team_selector_focus[pad];
  if (!count || focus >= count)
    return 0;
  const uint32_t phase = main_menu_2p_team_selector_phase[pad];
  if (phase == MAIN_MENU_2P_TEAM_SELECTOR_LEAGUE) {
    main_menu_2p_team_selector_league[pad] = focus;
    main_menu_2p_team_selector_phase[pad] =
        MAIN_MENU_2P_TEAM_SELECTOR_TEAM;
    const uint32_t team_focus = main_menu_2p_team_selector_team_index(
        focus, main_menu_2p_team_selector_team[pad]);
    main_menu_2p_team_selector_focus[pad] = team_focus;
    main_menu_2p_team_selector_scroll[pad] =
        main_menu_2p_team_selector_centered_scroll(
            main_menu_2p_team_selector_category(pad)->team_count,
            team_focus);
    main_menu_2p_team_selector_confirmed[pad] = 0;
    return 1;
  }
  if (phase != MAIN_MENU_2P_TEAM_SELECTOR_TEAM)
    return 0;
  const ExhibitionTeamCategory *category =
      main_menu_2p_team_selector_category(pad);
  if (!category || focus >= category->team_count)
    return 0;
  const uint32_t selected_team = category->teams[focus];
  const uint32_t other_pad = pad ^ 1u;
  if (main_menu_2p_team_selector_confirmed[other_pad] &&
      main_menu_2p_team_selector_team[other_pad] == selected_team) {
    // The current TutorialMatch bootstrap expects distinct home/away teams.
    // Leave this side unconfirmed instead of silently changing the other
    // player's already confirmed choice.
    main_menu_2p_team_selector_confirmed[pad] = 0;
    return 0;
  }
  main_menu_2p_team_selector_team[pad] = selected_team;
  main_menu_2p_team_selector_confirmed[pad] = 1;
  if (__atomic_load_n(&main_menu_2p_team_selector_exhibition_mode,
                      __ATOMIC_ACQUIRE) && pad == 0) {
    // The single Exhibition cursor advances to COM only after HOME is locked.
    __atomic_store_n(&main_menu_2p_team_selector_active_side, 1,
                     __ATOMIC_RELEASE);
    main_menu_2p_team_selector_input_armed[1] = 0;
    return 1;
  }
  if (main_menu_2p_team_selector_confirmed[0] &&
      main_menu_2p_team_selector_confirmed[1]) {
    __atomic_store_n(&exhibition_home_team_id,
                     main_menu_2p_team_selector_team[0], __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_away_team_id,
                     main_menu_2p_team_selector_team[1], __ATOMIC_RELEASE);
    // Keep the selector alive until the game-thread transition succeeds.  If
    // the final controller vanishes here, its overlay and input isolation stay
    // intact while Change Grip/Order is shown and the selection is retried.
    __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                     MAIN_MENU_2P_PREMATCH_BOOT_HUB, __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_team_selector_start_pending, 1,
                     __ATOMIC_RELEASE);
    debugPrintf("UE4 menu: custom 2P teams confirmed HOME=%u AWAY=%u\n",
                __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE),
                __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE));
  }
  return 1;
}

void pes_controller_2p_team_selector_pad_event(uint32_t pad,
                                                uint32_t buttons,
                                                uint32_t previous_buttons) {
  if(nx_loading_active()){if(pad<2)main_menu_2p_team_selector_input_armed[pad]=0;return;}
  if (!__atomic_load_n(&main_menu_2p_team_selector_active, __ATOMIC_ACQUIRE) ||
      pad > 1)
    return;
  const int exhibition_mode =
      __atomic_load_n(&main_menu_2p_team_selector_exhibition_mode,
                      __ATOMIC_ACQUIRE) != 0;
  if (exhibition_mode) {
    // Physical pad 0 owns the staged cursor.  Pad 1 is intentionally ignored
    // even when a second controller is connected for another task.
    if (pad != 0)
      return;
    pad = __atomic_load_n(&main_menu_2p_team_selector_active_side,
                          __ATOMIC_ACQUIRE) & 1u;
  }
  // The A press and stick direction used to activate the 2P tile may still be
  // held when this modal becomes active. Require one fully neutral sample per
  // controller before accepting selector edges, otherwise reopening can jump
  // straight back into the previously highlighted-looking league.
  if (!main_menu_2p_team_selector_input_armed[pad]) {
    if (!buttons)
      main_menu_2p_team_selector_input_armed[pad] = 1;
    return;
  }
  const uint32_t pressed = buttons & ~previous_buttons;
  if (!pressed)
    return;
  if (exhibition_mode && pad == 1 && (pressed & (1u << 0))) {
    // Exhibition follows the console's staged selector history. B first
    // unlocks a confirmed COM choice, then backs from COM's team carousel to
    // its league carousel, and only then hands the cursor back to HOME.
    if (main_menu_2p_team_selector_confirmed[1]) {
      main_menu_2p_team_selector_confirmed[1] = 0;
      main_menu_2p_team_selector_input_armed[1] = 0;
      return;
    }
    if (main_menu_2p_team_selector_phase[1] ==
        MAIN_MENU_2P_TEAM_SELECTOR_TEAM) {
      main_menu_2p_team_selector_phase[1] =
          MAIN_MENU_2P_TEAM_SELECTOR_LEAGUE;
      main_menu_2p_team_selector_focus[1] =
          main_menu_2p_team_selector_league[1];
      main_menu_2p_team_selector_scroll[1] =
          main_menu_2p_team_selector_centered_scroll(
              MAIN_MENU_2P_LEAGUE_COUNT,
              main_menu_2p_team_selector_focus[1]);
      main_menu_2p_team_selector_input_armed[1] = 0;
      return;
    }
    // COM is at its league root. Preserve its selected club/focus and let
    // HOME be edited without throwing away the staged COM choice.
    main_menu_2p_team_selector_confirmed[0] = 0;
    __atomic_store_n(&main_menu_2p_team_selector_active_side, 0,
                     __ATOMIC_RELEASE);
    main_menu_2p_team_selector_input_armed[0] = 0;
    return;
  }
  if (main_menu_2p_team_selector_confirmed[pad]) {
    // PES PC locks a side after team confirmation. B returns that side to the
    // same carousel/focus; every other input is ignored until it is unlocked.
    if (pressed & (1u << 0))
      main_menu_2p_team_selector_confirmed[pad] = 0;
    return;
  }
  if (pressed & (1u << 10))
    main_menu_2p_team_selector_move(pad, 1);
  else if (pressed & (1u << 11))
    main_menu_2p_team_selector_move(pad, 2);
  else if (pressed & (1u << 12))
    main_menu_2p_team_selector_move(pad, 3);
  else if (pressed & (1u << 13))
    main_menu_2p_team_selector_move(pad, 4);
  else if (pressed & (1u << 1))
    main_menu_2p_team_selector_confirm(pad);
  else if (pressed & (1u << 0)) {
    if (main_menu_2p_team_selector_phase[pad] ==
        MAIN_MENU_2P_TEAM_SELECTOR_TEAM) {
      main_menu_2p_team_selector_phase[pad] =
          MAIN_MENU_2P_TEAM_SELECTOR_LEAGUE;
      main_menu_2p_team_selector_focus[pad] =
          main_menu_2p_team_selector_league[pad];
      main_menu_2p_team_selector_scroll[pad] =
          main_menu_2p_team_selector_centered_scroll(
              MAIN_MENU_2P_LEAGUE_COUNT,
              main_menu_2p_team_selector_focus[pad]);
      main_menu_2p_team_selector_confirmed[pad] = 0;
    } else {
      // Defer FlowDirectSet/native-lab teardown to the game thread. Calling
      // it from the HID polling thread is what made B -> Back intermittently
      // crash when the custom selector was hosted by the bootstrap flow.
      __atomic_store_n(&main_menu_2p_team_selector_close_pending, 1,
                       __ATOMIC_RELEASE);
    }
  }
}

int pes_controller_2p_team_selector_active(void) {
  return __atomic_load_n(&main_menu_2p_team_selector_active,
                         __ATOMIC_ACQUIRE) != 0;
}

int pes_controller_2p_team_selector_exhibition_mode(void) {
  return __atomic_load_n(&main_menu_2p_team_selector_exhibition_mode,
                         __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_controller_2p_team_selector_active_side(void) {
  return __atomic_load_n(&main_menu_2p_team_selector_active_side,
                         __ATOMIC_ACQUIRE) & 1u;
}

int pes_controller_exhibition_single_controller_mode(void) {
  if (manager_dummy_plan_editor()) return 1;
  if (live_gameplan_open_requested || live_gameplan_window)
    return live_match_single_controller != 0;
  return __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) &&
         !__atomic_load_n(&native_gamepad_lab_two_player, __ATOMIC_ACQUIRE) &&
         (__atomic_load_n(&main_menu_2p_prematch_hub_active,
                          __ATOMIC_ACQUIRE) ||
          __atomic_load_n(&exhibition_gameplan_custom_active,
                          __ATOMIC_ACQUIRE));
}

uint32_t pes_controller_2p_team_selector_phase(uint32_t pad) {
  if (pad == 0 && competition_frontend_cup_team_picker_active())
    return competition_frontend_cup_picker_phase();
  return pad < 2 ? main_menu_2p_team_selector_phase[pad]
                 : MAIN_MENU_2P_TEAM_SELECTOR_CLOSED;
}

uint32_t pes_controller_2p_team_selector_focus(uint32_t pad) {
  if (pad == 0 && competition_frontend_cup_team_picker_active())
    return competition_frontend_cup_picker_focus();
  return pad < 2 ? main_menu_2p_team_selector_focus[pad] : 0;
}

uint32_t pes_controller_2p_team_selector_scroll(uint32_t pad) {
  if (pad == 0 && competition_frontend_cup_team_picker_active())
    return competition_frontend_cup_picker_scroll();
  return pad < 2 ? main_menu_2p_team_selector_scroll[pad] : 0;
}

uint32_t pes_controller_2p_team_selector_visible_count(uint32_t pad) {
  if (pad == 0 && competition_frontend_cup_team_picker_active())
    return competition_frontend_cup_picker_visible_count();
  const uint32_t count = main_menu_2p_team_selector_item_count(pad);
  const uint32_t scroll = pes_controller_2p_team_selector_scroll(pad);
  if (scroll >= count)
    return 0;
  const uint32_t remaining = count - scroll;
  return remaining < MAIN_MENU_2P_TEAM_VISIBLE_ROWS
             ? remaining
             : MAIN_MENU_2P_TEAM_VISIBLE_ROWS;
}

const char *pes_controller_2p_team_selector_title(uint32_t pad) {
  if (pad == 0 && competition_frontend_cup_team_picker_active())
    return competition_frontend_cup_picker_title();
  if (pad > 1)
    return "SELECT TEAM";
  if (main_menu_2p_team_selector_phase[pad] ==
      MAIN_MENU_2P_TEAM_SELECTOR_TEAM) {
    const ExhibitionTeamCategory *category =
        main_menu_2p_team_selector_category(pad);
    return category ? category->label : "SELECT TEAM";
  }
  return "SELECT LEAGUE";
}

const char *pes_controller_2p_team_selector_label(uint32_t pad,
                                                  uint32_t index) {
  if (pad == 0 && competition_frontend_cup_team_picker_active())
    return competition_frontend_cup_picker_label(index);
  if (pad > 1)
    return "";
  if (main_menu_2p_team_selector_phase[pad] ==
      MAIN_MENU_2P_TEAM_SELECTOR_LEAGUE) {
    const ExhibitionTeamCategory *category =
        exhibition_team_category_at(index);
    return category ? category->label : "";
  }
  const ExhibitionTeamCategory *category =
      main_menu_2p_team_selector_category(pad);
  return category && index < category->team_count
             ? exhibition_team_name(category->teams[index])
             : "";
}

uint32_t pes_controller_2p_team_selector_badge(uint32_t pad,
                                                uint32_t index) {
  if (pad == 0 && competition_frontend_cup_team_picker_active())
    return competition_frontend_cup_picker_badge(index);
  if (pad > 1)
    return 0;
  if (main_menu_2p_team_selector_phase[pad] ==
      MAIN_MENU_2P_TEAM_SELECTOR_LEAGUE) {
    const ExhibitionTeamCategory *category =
        exhibition_team_category_at(index);
    return category ? category->badge_slot : 0;
  }
  const ExhibitionTeamCategory *category =
      main_menu_2p_team_selector_category(pad);
  return category && index < category->team_count
             ? main_menu_2p_team_selector_badge_for_team(category->teams[index])
             : 0;
}

uint32_t pes_controller_2p_team_selector_selected_team(uint32_t pad) {
  if (pad > 1)
    return 0;
  return main_menu_2p_team_selector_team[pad];
}

void pes_controller_2p_prematch_hub_pad_event(uint32_t pad,
                                               uint32_t buttons,
                                               uint32_t previous_buttons) {
  if(nx_loading_active()){if(pad<2)main_menu_2p_prematch_hub_input_armed[pad]=0;return;}
  // Team Selection is the only dual-focus frontend.  Once both teams are
  // confirmed, the pre-match hub follows the console flow and belongs to P1.
  if (!pes_controller_2p_prematch_hub_active() || pad != 0)
    return;
  if (!main_menu_2p_prematch_hub_input_armed[pad]) {
    if (!buttons)
      main_menu_2p_prematch_hub_input_armed[pad] = 1;
    return;
  }
  const uint32_t pressed = buttons & ~previous_buttons;
  if (!pressed)
    return;

  const uint32_t notice = __atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE);
  if (notice == MAIN_MENU_INFO_KICKOFF
#if PES_MINI_SOCCER_EXPERIMENT
      || notice == MAIN_MENU_INFO_MINI_SOCCER
#endif
      ) {
    /* Consume the notice here as well as through the generic menu route:
     * the raw hub pad must not queue Play or leave setup behind the message. */
    if (pressed & ((1u << 0) | (1u << 1))) main_menu_info_close();
    return;
  }

  if (__atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE)) {
    const uint32_t first_index = exhibition_match_settings_first_index();
    if (pressed & (1u << 10)) {
      if (exhibition_popup_focus_index > first_index)
        exhibition_popup_focus_index--;
    } else if (pressed & (1u << 11)) {
      if (exhibition_popup_focus_index + 1 < PES_MATCH_SETTINGS_COUNT)
        exhibition_popup_focus_index++;
    } else if (pressed & (1u << 12)) {
      exhibition_adjust_match_setting(-1);
    } else if (pressed & ((1u << 13) | (1u << 1))) {
      exhibition_adjust_match_setting(1);
    } else if (pressed & (1u << 0)) {
      __atomic_store_n(&exhibition_settings_popup_open, 0,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_settings_hub_mode, 0,
                       __ATOMIC_RELEASE);
      exhibition_settings_match = NULL;
      exhibition_popup_focus_index = 0;
      exhibition_popup_focus_direction = 0;
      main_menu_2p_prematch_hub_input_armed[0] = 0;
    }
    return;
  }

  const uint32_t page = __atomic_load_n(&main_menu_2p_prematch_hub_page,
                                         __ATOMIC_ACQUIRE);
  if (page == MAIN_MENU_2P_PREMATCH_PAGE_KITS) {
    PesKitNavigation nav = {
      __atomic_load_n(&main_menu_2p_prematch_hub_page_focus, __ATOMIC_ACQUIRE),
      __atomic_load_n(&main_menu_2p_prematch_kit_editing, __ATOMIC_ACQUIRE)
    };
    const uint32_t action = pes_kit_navigate(&nav, pressed);
    __atomic_store_n(&main_menu_2p_prematch_kit_editing, nav.editing, __ATOMIC_RELEASE);
    if (action == PES_KIT_PREVIOUS)
      __atomic_store_n(&main_menu_2p_prematch_kit_input_pending,
                       nav.side * 2u + 1u, __ATOMIC_RELEASE);
    else if (action == PES_KIT_NEXT)
      __atomic_store_n(&main_menu_2p_prematch_kit_input_pending,
                       nav.side * 2u + 2u, __ATOMIC_RELEASE);
    else if (action == PES_KIT_BACK) {
      __atomic_store_n(&main_menu_2p_prematch_hub_page,
                       MAIN_MENU_2P_PREMATCH_PAGE_MAIN, __ATOMIC_RELEASE);
      __atomic_store_n(&main_menu_2p_native_uniform_close_pending, 1,
                       __ATOMIC_RELEASE);
      main_menu_2p_prematch_hub_input_armed[0] = 0;
      return;
    }
    __atomic_store_n(&main_menu_2p_prematch_hub_page_focus, nav.side,
                     __ATOMIC_RELEASE);
    return;
  }
  if (page == MAIN_MENU_2P_PREMATCH_PAGE_STADIUM) {
    uint32_t row = __atomic_load_n(&main_menu_2p_prematch_hub_page_focus,
                                   __ATOMIC_ACQUIRE);
    const uint32_t rows = 6u;
    if (row >= rows) row = rows - 1u;
    uint32_t stadium = __atomic_load_n(
        &main_menu_2p_prematch_stadium_index, __ATOMIC_ACQUIRE);
    if (pressed & (1u << 10)) {
      row = row ? row - 1u : rows - 1u;
    } else if (pressed & (1u << 11)) {
      row = (row + 1u) % rows;
    } else if (pressed & ((1u << 12) | (1u << 13) | (1u << 1))) {
      const int direction = (pressed & (1u << 12)) ? -1 : 1;
      if (row == 0) {
#if PES_MINI_SOCCER_EXPERIMENT
        if (!mini_soccer_active()) {
#endif
        const uint32_t count = pes_controller_stadium_catalog_count();
        stadium = stadium < count ? stadium : 0;
        stadium = direction < 0 ? (stadium ? stadium - 1 : count - 1)
                                : (stadium + 1) % count;
#if PES_MINI_SOCCER_EXPERIMENT
        } /* Mini Arena is fixed; preserve the ordinary stadium preference. */
#endif
      } else if (row == 1u) {
        __atomic_store_n(&exhibition_time_preference,nx_preference_next(pes_controller_stadium_time_preference(),2,direction),__ATOMIC_RELEASE);
        __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
      } else if (row == 2u) {
        __atomic_store_n(&exhibition_weather_preference,nx_preference_next(pes_controller_stadium_weather_preference(),3,direction),__ATOMIC_RELEASE);
        __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
      } else if (row == 3u) {
        __atomic_store_n(&exhibition_season_preference,nx_preference_next(pes_controller_stadium_season_preference(),2,direction),__ATOMIC_RELEASE);
        __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
      } else if (row == 4u) {
        uint32_t tl = __atomic_load_n(&exhibition_settings_turf_length, __ATOMIC_ACQUIRE);
        tl = direction < 0 ? (tl ? tl - 1u : 2u) : (tl + 1u) % 3u;
        __atomic_store_n(&exhibition_settings_turf_length, tl, __ATOMIC_RELEASE);
      } else if (row == 5u) {
        uint32_t pc = __atomic_load_n(&exhibition_settings_pitch_condition, __ATOMIC_ACQUIRE);
        pc = direction < 0 ? (pc ? pc - 1u : 2u) : (pc + 1u) % 3u;
        __atomic_store_n(&exhibition_settings_pitch_condition, pc, __ATOMIC_RELEASE);
      }
    } else if (pressed & (1u << 0)) {
      __atomic_store_n(&main_menu_2p_prematch_hub_page,
                       MAIN_MENU_2P_PREMATCH_PAGE_MAIN, __ATOMIC_RELEASE);
      main_menu_2p_prematch_hub_input_armed[0] = 0;
      return;
    }
    __atomic_store_n(&main_menu_2p_prematch_hub_page_focus, row,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_prematch_stadium_index, stadium,
                     __ATOMIC_RELEASE);
    return;
  }

  uint32_t focus = pes_controller_2p_prematch_hub_focus();
  const uint32_t button_count = pes_controller_2p_prematch_hub_button_count();
  if (pressed & ((1u << 10) | (1u << 12))) {
    focus = focus ? focus - 1 : button_count - 1u;
  } else if (pressed & ((1u << 11) | (1u << 13))) {
    focus = (focus + 1u) % button_count;
  } else if (pressed & (1u << 1)) {
    __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, focus + 1,
                     __ATOMIC_RELEASE);
  } else if (pressed & (1u << 0)) {
    if (competition_frontend_cup_match_active() ||
        competition_frontend_league_match_active()) {
      /* HID polling must not destroy native windows or DirectSet their flow.
       * The existing game-thread consumer performs the return exactly once. */
      __atomic_store_n(&main_menu_2p_team_selector_close_pending, 1u, __ATOMIC_RELEASE);
      main_menu_2p_prematch_hub_input_armed[0] = 0;
      return;
    }
    __atomic_store_n(&main_menu_2p_prematch_hub_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_team_selector_active, 1,
                     __ATOMIC_RELEASE);
    if (__atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&native_gamepad_lab_two_player, __ATOMIC_ACQUIRE)) {
      // Returning from the Exhibition hub re-enters the staged selector,
      // rather than resetting through the tile page. HOME is the first live
      // side; selected clubs and carousel phases remain intact.
      __atomic_store_n(&main_menu_2p_team_selector_exhibition_mode, 1,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&main_menu_2p_team_selector_active_side, 0,
                       __ATOMIC_RELEASE);
      main_menu_2p_team_selector_confirmed[0] = 0;
      main_menu_2p_team_selector_confirmed[1] = 0;
    }
    __atomic_store_n(&main_menu_2p_team_selector_start_pending, 0,
                     __ATOMIC_RELEASE);
    for (uint32_t index = 0; index < 2; index++) {
      main_menu_2p_team_selector_confirmed[index] = 0;
      main_menu_2p_team_selector_input_armed[index] = 0;
    }
    debugPrintf("native 2P prematch: back -> team selector\n");
    return;
  }
  __atomic_store_n(&main_menu_2p_prematch_hub_focus, focus,
                   __ATOMIC_RELEASE);
}

int pes_controller_2p_team_selector_confirmed(uint32_t pad) {
  if (competition_frontend_cup_team_picker_active())
    return 0;
  return pad < 2 && main_menu_2p_team_selector_confirmed[pad] != 0;
}

int pes_controller_2p_team_selector_team_stats(uint32_t pad,
                                               uint32_t *forward,
                                               uint32_t *midfield,
                                               uint32_t *defence,
                                               uint32_t *grade_half_steps) {
  const int cup_picker = competition_frontend_cup_team_picker_active();
  if (pad > 1 || (cup_picker ? pad != 0 ||
                                      competition_frontend_cup_picker_phase() !=
                                          MAIN_MENU_2P_TEAM_SELECTOR_TEAM
                                : main_menu_2p_team_selector_phase[pad] !=
                                      MAIN_MENU_2P_TEAM_SELECTOR_TEAM))
    return 0;
  const uint32_t focused_team =
      cup_picker ? competition_frontend_cup_picker_focused_team()
                 : main_menu_2p_team_selector_focused_team(pad);
  if (!focused_team ||
      __atomic_load_n(&main_menu_2p_team_selector_rating_team[pad],
                      __ATOMIC_ACQUIRE) != focused_team)
    return 0;
  const uint32_t cached_forward = __atomic_load_n(
      &main_menu_2p_team_selector_rating_forward[pad], __ATOMIC_RELAXED);
  const uint32_t cached_midfield = __atomic_load_n(
      &main_menu_2p_team_selector_rating_midfield[pad], __ATOMIC_RELAXED);
  const uint32_t cached_defence = __atomic_load_n(
      &main_menu_2p_team_selector_rating_defence[pad], __ATOMIC_RELAXED);
  const uint32_t cached_grade = __atomic_load_n(
      &main_menu_2p_team_selector_rating_grade_half_steps[pad],
      __ATOMIC_RELAXED);
  if (!cached_forward || !cached_midfield || !cached_defence ||
      !cached_grade)
    return 0;
  if (forward)
    *forward = cached_forward;
  if (midfield)
    *midfield = cached_midfield;
  if (defence)
    *defence = cached_defence;
  if (grade_half_steps)
    *grade_half_steps = cached_grade;
  return 1;
}

#define EXHIBITION_CPU_LEVEL_COUNT 7u

static const char *const exhibition_cpu_level_labels[] = {
    "BEGINNER", "AMATEUR", "REGULAR", "PROFESSIONAL", "TOP PLAYER",
    "SUPERSTAR", "LEGEND",
};

static void *exhibition_get_tmpdb_match(void) {
  void *manager = exhibition_tmpdb_manager_get_instance
                      ? exhibition_tmpdb_manager_get_instance()
                      : NULL;
  void *tmpdb_data = NULL;
  if (manager)
    memcpy(&tmpdb_data, (unsigned char *)manager + 72,
           sizeof(tmpdb_data));
  return tmpdb_data ? (unsigned char *)tmpdb_data + 0x4b38 : NULL;
}

// DebugMode owns the selector's global value, while MatchSetup reads the
// per-match tmpdb field. Keep both copies synchronized whenever the player
// changes COM difficulty and again after match-plan data is rebuilt.
static void exhibition_apply_cpu_level(uint32_t level, void *match) {
  if (level >= EXHIBITION_CPU_LEVEL_COUNT)
    level = 2;
  if (exhibition_set_test_match_cpu_level)
    exhibition_set_test_match_cpu_level(level);
  if (!match)
    match = exhibition_get_tmpdb_match();
  if (match && exhibition_match_set_match_level)
    exhibition_match_set_match_level(match, level);
  __atomic_store_n(&exhibition_cpu_level_value, level, __ATOMIC_RELEASE);
}

// MatchSetup rebuilds parts of tmpdb::Match after the custom selector closes.
// Reapply every visible rule as one transaction at each hand-off so Extra
// Time and PK cannot silently fall back to the tutorial-flow defaults.
static void exhibition_apply_match_settings(void *match) {
  if (!match)
    match = exhibition_get_tmpdb_match();
  if (!match)
    return;

  exhibition_resolve_environment();

  const uint32_t time_zone = __atomic_load_n(
      &exhibition_settings_time_zone, __ATOMIC_ACQUIRE);
  const uint32_t match_time = __atomic_load_n(
      &exhibition_settings_match_time, __ATOMIC_ACQUIRE);
  const uint32_t extra_time = __atomic_load_n(
      &exhibition_settings_extra_time, __ATOMIC_ACQUIRE);
  const uint32_t penalties = __atomic_load_n(
      &exhibition_settings_penalties, __ATOMIC_ACQUIRE);
  if (exhibition_match_set_time_zone)
    exhibition_match_set_time_zone(match, time_zone);
  // Native Match keeps TWO copies: its rule at +0x13c and the renderer's
  // prebuilt InitParam at +0x170 (TimeZone at +4). Updating the label/rule
  // alone can leave the next match loading the previous/default Day scene.
  // Round-trip the native POD snapshot, altering only its TimeZone word.
  uint32_t stadium_zone = UINT32_MAX;
  if (exhibition_match_get_stadium_init && exhibition_match_set_stadium_init) {
    TmpdbStadiumInitParamValue init = exhibition_match_get_stadium_init(match);
    memcpy(&stadium_zone, (unsigned char *)&init + 4, sizeof(stadium_zone));
    if (stadium_zone != time_zone) {
      memcpy((unsigned char *)&init + 4, &time_zone, sizeof(time_zone));
      exhibition_match_set_stadium_init(match, &init);
    }
    init = exhibition_match_get_stadium_init(match);
    memcpy(&stadium_zone, (unsigned char *)&init + 4, sizeof(stadium_zone));
  }
  (void)stadium_zone;
  const uint32_t season = __atomic_load_n(&exhibition_settings_season, __ATOMIC_ACQUIRE);
  const uint32_t weather_choice = __atomic_load_n(&exhibition_settings_weather, __ATOMIC_ACQUIRE);
  const uint32_t turf_length = __atomic_load_n(&exhibition_settings_turf_length, __ATOMIC_ACQUIRE);
  const uint32_t pitch_cond = __atomic_load_n(&exhibition_settings_pitch_condition, __ATOMIC_ACQUIRE);
  const NxMatchEnvironment environment = nx_match_environment(
      weather_choice, season, turf_length, pitch_cond);
  if (exhibition_match_get_stadium_init && exhibition_match_set_stadium_init) {
    TmpdbStadiumInitParamValue init = exhibition_match_get_stadium_init(match);
    nx_environment_write_snapshot(&init, sizeof(init), environment);
    exhibition_match_set_stadium_init(match, &init);
  }
  if (exhibition_match_set_weather)
    exhibition_match_set_weather(match, environment.weather);
  if (exhibition_match_set_season)
    exhibition_match_set_season(match, environment.season);
  if (exhibition_match_set_turf_length)
    exhibition_match_set_turf_length(match, environment.turf);
  if (exhibition_match_set_pitch_condition)
    exhibition_match_set_pitch_condition(match, environment.condition);
  if (exhibition_match_set_match_time)
    exhibition_match_set_match_time(match, match_time);
  if (exhibition_match_set_ex)
    exhibition_match_set_ex(match, extra_time);
  if (exhibition_match_set_pk)
    exhibition_match_set_pk(match, penalties);
  /* The native flow already understands first/second leg aggregate scores.
   * 0 = first, 1 = second, 2 = no two-leg tie (as in IsFirst/SecondLeg).
   * Preserve the real match score: never spoof the scoreboard to force ET. */
  uint8_t first_home = 0, first_away = 0;
  const uint32_t active_leg = competition_frontend_match_leg(
      &first_home, &first_away);
  const uint32_t native_leg = active_leg ? active_leg - 1u : 2u;
  if (exhibition_match_set_leg_type)
    exhibition_match_set_leg_type(match, &native_leg);
  if (exhibition_match_set_first_leg_score) {
    /* Frontend scores follow CURRENT teams. Native storage follows the
     * previous leg and reverses it once in its aggregate HUD/match logic. */
    const NxNativeFirstLegScore first = nx_native_first_leg_score(
        active_leg, first_home, first_away);
    exhibition_match_set_first_leg_score(match, 0u, first.previous_home);
    exhibition_match_set_first_leg_score(match, 1u, first.previous_away);
  }
  // The mobile match has separate regular/extra-time away-goal flags. A
  // level aggregate goes to ET/PK regardless of which side scored away.
  if (exhibition_match_set_away_goal)
    exhibition_match_set_away_goal(match, 0u);
  if (exhibition_match_set_ex_away_goal)
    exhibition_match_set_ex_away_goal(match, 0u);
  if (exhibition_match_set_max_substitutions) {
    const uint32_t subs = __atomic_load_n(&exhibition_settings_substitutions, __ATOMIC_ACQUIRE);
    exhibition_match_set_max_substitutions(match, (uint8_t)subs);
  }
  if (exhibition_match_set_max_extra_substitutions) {
    const uint8_t extra_sub = extra_time ? 1u : 0u;
    exhibition_match_set_max_extra_substitutions(match, extra_sub);
  }
  if (exhibition_match_set_condition_setting) {
    const uint32_t condition = __atomic_load_n(
        &exhibition_settings_player_condition, __ATOMIC_ACQUIRE);
    exhibition_match_set_condition_setting(match, 0u, condition);
    exhibition_match_set_condition_setting(match, 1u, condition);
  }
  if (exhibition_match_set_injury) {
    const uint8_t inj = __atomic_load_n(&exhibition_settings_injuries, __ATOMIC_ACQUIRE) ? 1u : 0u;
    exhibition_match_set_injury(match, &inj);
  }
  if (exhibition_match_set_ball_id) {
    static const uint16_t match_ball_ids[10] = {
      19u, 20u, 17u, 21u, 22u, 901u, 902u, 903u, 904u, 905u
    };
    const uint32_t bidx = __atomic_load_n(&exhibition_settings_ball_index, __ATOMIC_ACQUIRE) % 10u;
    exhibition_match_set_ball_id(match, match_ball_ids[bidx]);
  }
  void *manager = exhibition_tmpdb_manager_get_instance ? exhibition_tmpdb_manager_get_instance() : NULL;
  void *common_work = NULL;
  if (manager) memcpy(&common_work, (const unsigned char *)manager + 64, sizeof(common_work));
  if (common_work && exhibition_commonwork_get_competition && exhibition_competition_set_var) {
    void *comp = exhibition_commonwork_get_competition(common_work, 0xffffu);
    if (comp) {
      const uint32_t var_on = __atomic_load_n(&exhibition_settings_var, __ATOMIC_ACQUIRE);
      exhibition_competition_set_var(comp, var_on);
    }
  }
  debugPrintf("exhibition: committed match rules time=%u zone=%u ex=%u pk=%u "
              "match=%p\n",
              match_time, time_zone, extra_time, penalties, match);
#ifdef PERF_TRACE
  char line[220];
  snprintf(line, sizeof(line), "[MATCHRULES] zone=%u actual_zone=%u stadium_zone=%u level=%u actual_level=%u time=%u armed=%u\n",
           time_zone, exhibition_match_get_time_zone ? exhibition_match_get_time_zone(match) : UINT32_MAX,
           stadium_zone,
           __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE),
           exhibition_match_get_match_level ? exhibition_match_get_match_level(match) : UINT32_MAX,
           match_time, __atomic_load_n(&exhibition_match_settings_armed, __ATOMIC_ACQUIRE));
  perf_trace_log_line(line);
#endif
}

static unsigned char *exhibition_get_squad_edit(void) {
  if (!exhibition_tmpdb_manager_get_instance)
    return NULL;
  void *manager = exhibition_tmpdb_manager_get_instance();
  void *tmpdb_data = NULL;
  if (manager)
    memcpy(&tmpdb_data, (unsigned char *)manager + 72,
           sizeof(tmpdb_data));
  return tmpdb_data ? (unsigned char *)tmpdb_data + 0x18360 : NULL;
}

static void exhibition_discard_pre_strategy_squad_snapshot(void) {
  for (uint32_t side = 0; side < 2; side++) {
    if (__atomic_exchange_n(&exhibition_pre_strategy_squad_snapshot_valid[side],
                            0, __ATOMIC_ACQ_REL) &&
        match_squad_data_destruct)
      match_squad_data_destruct(exhibition_pre_strategy_squad_snapshot[side]);
  }
}

static int exhibition_capture_pre_strategy_squad_snapshot(void) {
  if (!__atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE) ||
      !match_squad_data_copy_construct || !match_squad_data_copy_assign ||
      !match_squad_data_destruct || !exhibition_squad_edit_get_squad_data)
    return 0;

  unsigned char *squad_edit = exhibition_get_squad_edit();
  void *squad_data[2] = {NULL, NULL};
  for (uint32_t side = 0; side < 2; side++) {
    if (squad_edit)
      squad_data[side] = exhibition_squad_edit_get_squad_data(squad_edit,
                                                               side);
    // Keep a second route for the short window where the manager has not yet
    // published its Match object, but the custom page still owns live squads.
    if (!squad_data[side])
      squad_data[side] = exhibition_gameplan_sides[side].squad_data;
    if (!squad_data[side])
      return 0;
  }

  // Do not destroy a valid earlier capture until both replacement sources have
  // been resolved. A transient manager gap must not remove the last fallback.
  exhibition_discard_pre_strategy_squad_snapshot();

  for (uint32_t side = 0; side < 2; side++) {
    memset(exhibition_pre_strategy_squad_snapshot[side], 0,
           EXHIBITION_PRE_STRATEGY_SQUAD_SNAPSHOT_BYTES);
    match_squad_data_copy_construct(
        exhibition_pre_strategy_squad_snapshot[side], squad_data[side]);
    __atomic_store_n(&exhibition_pre_strategy_squad_snapshot_valid[side], 1,
                     __ATOMIC_RELEASE);
  }
  debugPrintf("native 2P Game Plan: captured HOME/AWAY snapshots before "
              "Strategy\n");
  return 1;
}

static uint32_t exhibition_restore_pre_strategy_squad_snapshot(void) {
  if (!match_squad_data_copy_assign)
    return 0;
  unsigned char *squad_edit = exhibition_get_squad_edit();

  uint32_t restored = 0;
  uint32_t fallback = 0;
  for (uint32_t side = 0; side < 2; side++) {
    if (!__atomic_load_n(&exhibition_pre_strategy_squad_snapshot_valid[side],
                         __ATOMIC_ACQUIRE))
      continue;
    void *squad_data = NULL;
    if (squad_edit && exhibition_squad_edit_get_squad_data)
      squad_data = exhibition_squad_edit_get_squad_data(squad_edit, side);
    // During the first Strategy frames the manager can briefly expose no
    // SquadEdit even though the custom page still owns both live SquadData
    // objects. Restore into that fallback so HOME edits cannot be replaced by
    // the stock default before the manager publishes its object.
    if (!squad_data) {
      squad_data = exhibition_gameplan_sides[side].squad_data;
      if (squad_data)
        fallback++;
    }
    if (!squad_data)
      continue;
    match_squad_data_copy_assign(
        squad_data, exhibition_pre_strategy_squad_snapshot[side]);
    restored++;
  }
  if (restored)
    debugPrintf("native 2P Game Plan: restored %u pre-Strategy squad "
                "snapshot(s)%s\n",
                restored, fallback ? " via live fallback" : "");
  return restored;
}

// SaveSquadDataToMatchPlanData does not copy the OrderNo -> MemberId map.
// The native matchPlan Data layout places CommonDataInfo for each side at
// +0x14 with a 0x218 stride (verified against that save helper's ABI).
static void *exhibition_matchplan_common_side(uint32_t side) {
  if (side > 1u || !exhibition_matchplan_get_instance ||
      !__atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE))
    return NULL;
  void *plan = exhibition_matchplan_get_instance();
  return plan ? (unsigned char *)plan + 0x14u + side * 0x218u : NULL;
}

// SquadData registers only 18 member keys, even when its player vector contains
// 40 players. Replacing a starter with an unregistered reserve reuses the old
// MemberId, so copying just OrderNo -> MemberId leaves the old actor on the pitch.
// Commit the complete per-side roster permutation BEFORE MatchSetup imports its
// player parameters. Never run this path for live substitutions/reservations.
static int exhibition_prematch_commit_refused(const char *stage, uint32_t side,
    uint32_t member, uint32_t actual, uint32_t expected) {
  char note[192];
  snprintf(note, sizeof(note), "v65 commit refused stage=%s side=%u member=%u actual=%u expected=%u",
      stage, side, member, actual, expected);
  scene_runtime_note("prematch", note);
  return 0;
}

static int exhibition_sync_prematch_lineup(uint32_t side, void *squad) {
  if (side > 1u || !squad || live_gameplan_window ||
      !exhibition_squad_data_get_player_count ||
      !exhibition_squad_data_get_player_by_index ||
      !match_squad_data_get_member_id || !match_squad_data_get_order_no ||
      !match_tmpdb_match_get_player || !exhibition_tmpdb_match_get_team ||
      !exhibition_common_get_crypt_key || !matchplan_common_get_player_num ||
      !matchplan_common_set_member_id || !matchplan_common_set_match_order) {
    debugPrintf("ml-v5-diag: lineup guard side=%u live=%u squad=%p\n",side,live_gameplan_window!=NULL,squad);
    return exhibition_prematch_commit_refused("lineup-bindings",side,UINT32_MAX,0u,1u);
  }
  void *common = exhibition_matchplan_common_side(side);
  void *match = exhibition_get_tmpdb_match();
  if (!common || !match) {
    debugPrintf("ml-v5-diag: lineup missing context side=%u common=%p match=%p\n",side,common,match);
    return exhibition_prematch_commit_refused("lineup-context",side,UINT32_MAX,0u,1u);
  }
  unsigned char *team = exhibition_tmpdb_match_get_team(match, &side);
  const uint32_t count = exhibition_squad_data_get_player_count(squad);
  uint32_t team_flags = 0;
  if (team) memcpy(&team_flags, team + 0x3a6u, sizeof(team_flags));
  if (!team || count < 11u || count > 40u)
    return exhibition_prematch_commit_refused("squad-count",side,UINT32_MAX,count,11u);
  const uint32_t plan_count = matchplan_common_get_player_num(common);
  if (plan_count != count)
    return exhibition_prematch_commit_refused("plan-count",side,UINT32_MAX,plan_count,count);
  if (((team_flags >> 9) & 0x7fu) != count)
    return exhibition_prematch_commit_refused("team-count",side,UINT32_MAX,(team_flags >> 9) & 0x7fu,count);

  // ABI audited for the supported v5.3.0 runtime: Match::PlayerData is an
  // inline 0x380-byte value (Player, metadata, base and increased parameters),
  // with no owning pointers. Move the WHOLE value, including condition and
  // appearance; copying names/IDs or only Player would leave mixed identities.
  // AdditionalData's 16-byte PlayerDataInfo owns only flags and a Player pointer.
  unsigned char *records[40];
  uint32_t ids[40], source[40], wanted[18], orders[18];
  const uint32_t registered = count < 18u ? count : 18u;
  unsigned char *infos = (unsigned char *)exhibition_matchplan_get_instance() +
                         0x500u + side * 0x340u;
  for (uint32_t i = 0; i < count; ++i) {
    records[i] = (unsigned char *)match_tmpdb_match_get_player(match, &side, &i);
    if (records[i] != (unsigned char *)match + 0x1248u +
                          side * 0x8c00u + i * 0x380u) {
      debugPrintf("ml-v5-diag: lineup record layout side=%u member=%u\n",side,i);
      return exhibition_prematch_commit_refused("record-layout",side,i,0u,1u);
    }
    uint64_t player_id = 0, team_player_id = 0;
    const void *info_player = NULL;
    memcpy(&player_id, records[i] + 44u, sizeof(player_id));
    memcpy(&team_player_id, team + 0x110u + i * 8u, sizeof(team_player_id));
    memcpy(&info_player, infos + i * 16u + 8u, sizeof(info_player));
    ids[i] = (uint32_t)(player_id >> 32);
    if (!ids[i] || ids[i] != (uint32_t)(team_player_id >> 32)) {
      debugPrintf("prematch-lineup-v3: invalid source side=%u member=%u "
                  "match=%u team=%u info=%p expected=%p\n", side, i, ids[i],
                  (uint32_t)(team_player_id >> 32), info_player, records[i]);
      return exhibition_prematch_commit_refused("player-id",side,i,ids[i],(uint32_t)(team_player_id >> 32));
    }
    if (info_player != records[i])
      return exhibition_prematch_commit_refused("info-binding",side,i,0u,1u);
    for (uint32_t j = 0; j < i; ++j)
      if (ids[j] == ids[i]) {
        return exhibition_prematch_commit_refused("duplicate-id",side,i,ids[i],0u);
      }
    source[i] = i;
  }

  uint32_t members_seen = 0, orders_seen = 0;
  const uint32_t crypt_key = exhibition_common_get_crypt_key();
  for (uint32_t i = 0; i < count; ++i) {
    const void *key = exhibition_squad_data_get_player_by_index(squad, &i);
    if (!key) return exhibition_prematch_commit_refused("missing-key",side,i,0u,1u);
    const uint32_t member = match_squad_data_get_member_id(squad, key);
    const uint32_t order = match_squad_data_get_order_no(squad, key);
    if (member == 0xffu && order == 0xffu) continue; // Unregistered reserve.
    if (member >= registered || order >= registered ||
        (members_seen & (1u << member)) || (orders_seen & (1u << order))) {
      debugPrintf("ml-v5-diag: lineup duplicate/invalid key side=%u index=%u order=%u member=%u\n",side,i,order,member);
      return exhibition_prematch_commit_refused("member-order",side,i,member,registered);
    }
    uint32_t unique = 0;
    memcpy(&unique, (const unsigned char *)key + 4u, sizeof(unique));
    unique ^= crypt_key;
    uint32_t found = count;
    for (uint32_t j = 0; j < count; ++j)
      if (ids[j] == unique) found = j;
    if (found == count) {
      debugPrintf("prematch-lineup-v3: missing player side=%u member=%u "
                  "unique=%u\n", side, member, unique);
      return exhibition_prematch_commit_refused("unknown-player",side,i,unique,0u);
    }
    wanted[member] = found;
    orders[order] = member;
    members_seen |= 1u << member;
    orders_seen |= 1u << order;
  }
  const uint32_t complete = (1u << registered) - 1u;
  if (members_seen != complete)
    return exhibition_prematch_commit_refused("member-mask",side,UINT32_MAX,members_seen,complete);
  if (orders_seen != complete)
    return exhibition_prematch_commit_refused("order-mask",side,UINT32_MAX,orders_seen,complete);
  for (uint32_t member = 0; member < registered; ++member) {
    uint32_t from = member;
    while (from < count && source[from] != wanted[member]) ++from;
    if (from == count) return exhibition_prematch_commit_refused("permutation",side,member,from,count);
    const uint32_t displaced = source[member];
    source[member] = source[from];
    source[from] = displaced;
  }
  uint32_t moved = 0;
  for (uint32_t i = 0; i < count; ++i) moved += source[i] != i;
  if (moved) {
    struct MemberCopy {
      unsigned char record[0x380], info[16], team_id[8], shirt[2];
    };
    struct MemberCopy *saved = malloc(count * sizeof(*saved));
    if (!saved) return exhibition_prematch_commit_refused("allocation",side,UINT32_MAX,0u,count);
    // Complete validation and staging before the first write; preserve the
    // displaced reserves too, with no duplicates and no CommonWork mutation.
    for (uint32_t i = 0; i < count; ++i) {
      memcpy(saved[i].record, records[i], sizeof(saved[i].record));
      memcpy(saved[i].info, infos + i * 16u, sizeof(saved[i].info));
      memcpy(saved[i].team_id, team + 0x110u + i * 8u, 8u);
      memcpy(saved[i].shirt, team + 0x25cu + i * 2u, 2u);
    }
    for (uint32_t i = 0; i < count; ++i) {
      const struct MemberCopy *entry = &saved[source[i]];
      memcpy(records[i], entry->record, sizeof(entry->record));
      memcpy(infos + i * 16u, entry->info, sizeof(entry->info));
      memcpy(infos + i * 16u + 8u, &records[i], sizeof(records[i]));
      memcpy(team + 0x110u + i * 8u, entry->team_id, 8u);
      memcpy(team + 0x25cu + i * 2u, entry->shirt, 2u);
    }
    free(saved);
  }
  for (uint32_t order = 0; order < count; ++order)
    matchplan_common_set_member_id(common, order,
        order < registered ? orders[order] : order);
  matchplan_common_set_match_order(common);
  if (moved)
    debugPrintf("prematch-lineup-v3: side=%u roster=%u moved=%u "
                "registered=%u committed before kickoff\n",
                side, count, moved, registered);
  return 1;
}

// The native save helper commits only SquadEdit::GetMySide(). Our split
// screen edits HOME and AWAY independently, so select and save each requested
// side before publishing the complete match plan back to tmpdb::Match.
static int exhibition_save_matchplan_sides(uint32_t side_mask) {
  if (native_office_plan_editor() && !live_gameplan_window) return 0;
  unsigned char *squad_edit = exhibition_get_squad_edit();
  void *plan = exhibition_matchplan_get_instance
                   ? exhibition_matchplan_get_instance() : NULL;
  if (!__atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE) ||
      !side_mask || (side_mask & ~3u) || !squad_edit || !plan ||
      !matchplan_squad_save || !exhibition_matchplan_update_tmpdb ||
      !exhibition_squad_edit_set_my_side ||
      (!live_gameplan_window && !exhibition_squad_edit_get_squad_data))
    return exhibition_prematch_commit_refused("save-bindings",UINT32_MAX,UINT32_MAX,0u,1u);

  /* Validate BOTH owners before a native save/publication. A failed HOME
   * synchronization used to be skipped while AWAY was still published. */
  for (uint32_t side = 0; side < 2; side++) {
    if (!(side_mask & (1u << side))) continue;
    if (!live_gameplan_window &&
        !exhibition_sync_prematch_lineup(side,
            exhibition_squad_edit_get_squad_data(squad_edit, side)))
      return 0;
  }
  uint32_t previous_side = 2u;
  if (exhibition_squad_edit_get_my_side)
    previous_side = exhibition_squad_edit_get_my_side(squad_edit);
  else
    memcpy(&previous_side, squad_edit + 5312, sizeof(previous_side));
  int saved = 1;
  for (uint32_t side = 0; side < 2; side++) {
    if (!(side_mask & (1u << side))) continue;
    exhibition_squad_edit_set_my_side(squad_edit, &side);
    if (!matchplan_squad_save()) {
      exhibition_prematch_commit_refused("native-save",side,UINT32_MAX,0u,1u);
      saved = 0; break;
    }
  }
  exhibition_squad_edit_set_my_side(squad_edit, &previous_side);
  if (!saved) return 0;
  exhibition_matchplan_update_tmpdb(plan);
  return 1;
}

static void exhibition_publish_prepared_matchplan(void) {
  if (!__atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE))
    return;
  void *plan = exhibition_matchplan_get_instance
                   ? exhibition_matchplan_get_instance()
                   : NULL;
  if (plan && exhibition_matchplan_update_tmpdb) {
    exhibition_matchplan_update_tmpdb(plan);
    debugPrintf("native 2P Game Plan: published prepared plan=%p to "
                "MatchSetup\n",
                plan);
  }
}

// Read the saved quality on the game thread after profile loading. Production
// builds must not rely on opening Video Settings (or enabling PERF_TRACE) to
// initialize the render-thread lighting gate from its Standard default.
static void stadium_refresh_saved_graphics_quality(void) {
  if (!main_menu_get_graphics_quality) return;
  const uint32_t quality = main_menu_get_graphics_quality();
  if (quality <= 2u)
    __atomic_store_n(&main_menu_video_graphics, quality, __ATOMIC_RELEASE);
}

static void fixdemo_trophy_begin_match(void);
static void fixdemo_trophy_end_match(void);
static int fixdemo_trophy_ui_active(void);
static uint32_t fixdemo_trophy_input_state(void);
static int fixdemo_trophy_request_skip(void);

uintptr_t pes_exhibition_match_setup_data_entry(void) {
  fixdemo_trophy_begin_match();
  stadium_refresh_saved_graphics_quality();
  // MatchSetup is the lifetime boundary for presentation-only HUD state.
  // Replay, pause, and loading transitions occur inside this lifetime and
  // therefore must not replay the HUD entrance animation.
  __atomic_fetch_add(&match_hud_session_serial, 1u, __ATOMIC_ACQ_REL);
  fnx_corner_reset();
  match_hud_reset_ball_motion();
  __atomic_store_n(&match_stamina_active_mask, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&match_hud_inplay_tick, 0u, __ATOMIC_RELEASE);
  for (uint32_t side = 0; side < 2u; ++side) {
    __atomic_store_n(&match_stamina_info_seen_tick[side], 0u,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_stamina_player_no[side], UINT32_MAX,
                     __ATOMIC_RELEASE);
  }
  __atomic_store_n(&stadium_shadow_budget_requested,
                   pes_controller_day_stadium_lite_enabled() ? 1u : 2u, __ATOMIC_RELEASE);
#ifdef PERF_TRACE
  __atomic_fetch_add(&stadium_perf_match_id, 1u, __ATOMIC_RELAXED);
  __atomic_store_n(&stadium_perf_camera_tick, 0, __ATOMIC_RELEASE);
#endif
#ifdef DEBUG_LOG
  debugPrintf("roof-camera-diag-v3: match-setup day=%u roof=%u\n",
              pes_controller_stadium_is_day(), pes_controller_roof_shadow_enabled());
#endif
  match_result_extra_time_started = 0;
  memset(live_substitution_locked, 0, sizeof(live_substitution_locked));
  __atomic_store_n(&pause_settings_radar, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_seen_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_pad_seen_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_owner_known, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_player_goal, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_helper_consumed, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_button_visible, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_button_visible_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_scoreboard_visible, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_scoreboard_visible_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_action_request,
                   PES_GOAL_DEMO_ACTION_NONE, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_owner, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_seen_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_mask, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_visible, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_native_free_kick_offside, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_native_free_kick_seen_tick, 0, __ATOMIC_RELEASE);
  pause_settings_prepare_match_camera();
  pause_radar_initialized_object = NULL;
  __atomic_store_n(&pause_game_speed_debug_apply_count, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&pause_resume_transition_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&pause_top_menu_transition_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&live_gameplan_returning_to_pause, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&pause_editor_transition_tick, 0, __ATOMIC_RELEASE);
  live_match_single_controller = !__atomic_load_n(&native_gamepad_lab_two_player, __ATOMIC_ACQUIRE);
  __atomic_store_n(&pause_stats_seen, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&pause_penalty_scores[0], 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&pause_penalty_scores[1], 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&pause_player_goals_seen, 0, __ATOMIC_RELEASE);
  memset(pause_player_goals, 0, sizeof(pause_player_goals));
  memset(pause_player_snapshot_score, 0, sizeof(pause_player_snapshot_score));
  // A fresh match restarts the half/full time flow from the first overview.
  __atomic_store_n(&match_result_surface, MATCH_RESULT_SURFACE_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_surface_focus, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_skin_ready, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_final_seen, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_half_menu_seen, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_page, MATCH_RESULT_PAGE_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_handoff_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_exit_requested, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_postmatch_from_result, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_action_tick, 0, __ATOMIC_RELEASE);
  // Keep the VS card over native loading. Only a live cinematic/gameplay
  // callback may reveal the match, never an estimated loading duration.
  __atomic_store_n(&kickoff_loading_armed,
      __atomic_load_n(&main_menu_2p_transition_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&main_menu_2p_transition_kind, __ATOMIC_ACQUIRE) ==
          MAIN_MENU_2P_TRANSITION_VS, __ATOMIC_RELEASE);
  // MatchSetup starts constructing native tips/cards but is not proof that a
  // cinematic or gameplay frame is ready.  Keep the custom VS surface opaque
  // while those pages load; native entrance start, pes_prematch_card_need_disp
  // or the first live ScreenTap heartbeat reveals it. Clearing the
  // transition here leaked the native "Next Player Indicator" loading card.
  // MatchSetup reads both tmpdb::Match and matchPlan::Data immediately after
  // this hook. Publish the final two-sided squad/tactics state first, then
  // reassert rules and kits that stock setup helpers may have normalized.
  // A late native Strategy callback can reconstruct HOME after the visible
  // footer; restore the captured hub state one last time before publishing.
  if (exhibition_restore_pre_strategy_squad_snapshot() &&
      !exhibition_rebase_prepared_matchplan())
    fatal_error("Exhibition squad publication refused before MatchSetup");
  exhibition_publish_prepared_matchplan();
  if (__atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE)) {
    __atomic_store_n(&exhibition_match_settings_armed, 1u, __ATOMIC_RELEASE);
    exhibition_apply_cpu_level(
        __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE), NULL);
    exhibition_apply_match_settings(NULL);
  }
  exhibition_apply_selected_uniforms(NULL);
  live_gameplan_capture_identity();
  local_rematch_capture();
  exhibition_discard_pre_strategy_squad_snapshot();
  return exhibition_match_setup_data_resume;
}

static int exhibition_refresh_match_settings(void) {
  void *match = exhibition_get_tmpdb_match();
  if (!match)
    return 0;

  // The custom hub is authoritative across rematches. Native bootstrap
  // defaults are not a new player choice and must not overwrite its labels.
  if (__atomic_load_n(&exhibition_settings_hub_mode, __ATOMIC_ACQUIRE)) {
    exhibition_settings_match = match;
    exhibition_apply_cpu_level(__atomic_load_n(&exhibition_cpu_level_value,
                                               __ATOMIC_ACQUIRE), match);
    exhibition_apply_match_settings(match);
    return 1;
  }

  // Native bootstrap values must not overwrite the selected preference or
  // reroll the resolved lighting for an existing pre-match transaction.
  uint32_t time_zone = __atomic_load_n(&exhibition_settings_time_zone,
                                       __ATOMIC_ACQUIRE);
  uint32_t match_time = exhibition_match_get_match_time
                            ? exhibition_match_get_match_time(match)
                            : 10;
  if (time_zone > 1)
    time_zone = 1;
  if (match_time != 3 && (match_time < 5 || match_time > 10))
    match_time = 10;

  exhibition_settings_match = match;
  if (exhibition_match_get_match_level) {
    const uint32_t level = exhibition_match_get_match_level(match);
    if (level < EXHIBITION_CPU_LEVEL_COUNT)
      __atomic_store_n(&exhibition_cpu_level_value, level, __ATOMIC_RELEASE);
  }
  __atomic_store_n(&exhibition_settings_time_zone, time_zone,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_match_time, match_time,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_extra_time,
                   exhibition_match_is_ex
                       ? (exhibition_match_is_ex(match) != 0)
                       : 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_penalties,
                   exhibition_match_is_pk
                       ? (exhibition_match_is_pk(match) != 0)
                       : 0,
                   __ATOMIC_RELEASE);
  return 1;
}

static void exhibition_adjust_match_setting(int direction) {
  void *match = exhibition_settings_match;
  if (!match || !direction ||
      !__atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE))
    return;

  const uint32_t focus = exhibition_popup_focus_index;
  uint32_t value = 0;
  if (focus == 0) {
    if (__atomic_load_n(&exhibition_settings_hub_mode, __ATOMIC_ACQUIRE)) {
      value = __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE);
      if (direction < 0)
        value = value ? value - 1u : EXHIBITION_CPU_LEVEL_COUNT - 1u;
      else
        value = (value + 1u) % EXHIBITION_CPU_LEVEL_COUNT;
      exhibition_apply_cpu_level(value, match);
    } else {
      value = nx_preference_next(pes_controller_stadium_time_preference(),2,direction);
      __atomic_store_n(&exhibition_time_preference,value,__ATOMIC_RELEASE);
      __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
      exhibition_resolve_environment();
      value=__atomic_load_n(&exhibition_settings_time_zone,__ATOMIC_ACQUIRE);
      if (exhibition_match_set_time_zone)
        exhibition_match_set_time_zone(match, value);
      __atomic_store_n(&exhibition_settings_time_zone, value,
                       __ATOMIC_RELEASE);
    }
  } else if (focus == 1) {
    value = __atomic_load_n(&exhibition_settings_match_time,
                            __ATOMIC_ACQUIRE);
    if (direction < 0)
      value = value <= 3 ? 10 : value <= 5 ? 3 : value - 1;
    else
      value = value >= 10 ? 3 : value < 5 ? 5 : value + 1;
    if (exhibition_match_set_match_time)
      exhibition_match_set_match_time(match, value);
    __atomic_store_n(&exhibition_settings_match_time, value,
                     __ATOMIC_RELEASE);
  } else if (focus == 2) {
    value = !__atomic_load_n(&exhibition_settings_extra_time,
                             __ATOMIC_ACQUIRE);
    if (exhibition_match_set_ex)
      exhibition_match_set_ex(match, value);
    __atomic_store_n(&exhibition_settings_extra_time, value,
                     __ATOMIC_RELEASE);
  } else if (focus == 3) {
    value = !__atomic_load_n(&exhibition_settings_penalties,
                             __ATOMIC_ACQUIRE);
    if (exhibition_match_set_pk)
      exhibition_match_set_pk(match, value);
    __atomic_store_n(&exhibition_settings_penalties, value,
                     __ATOMIC_RELEASE);
  } else if (focus == 4) {
    value = __atomic_load_n(&exhibition_settings_substitutions, __ATOMIC_ACQUIRE);
    if (direction < 0)
      value = value <= 3u ? 5u : value - 1u;
    else
      value = value >= 5u ? 3u : value + 1u;
    __atomic_store_n(&exhibition_settings_substitutions, value, __ATOMIC_RELEASE);
  } else if (focus == 5) {
    value = !__atomic_load_n(&exhibition_settings_injuries, __ATOMIC_ACQUIRE);
    __atomic_store_n(&exhibition_settings_injuries, value, __ATOMIC_RELEASE);
  } else if (focus == 6) {
    value = __atomic_load_n(&exhibition_settings_ball_index, __ATOMIC_ACQUIRE);
    if (direction < 0)
      value = value ? value - 1u : 9u;
    else
      value = (value + 1u) % 10u;
    __atomic_store_n(&exhibition_settings_ball_index, value, __ATOMIC_RELEASE);
  } else if (focus == 7) {
    value = !__atomic_load_n(&exhibition_settings_var, __ATOMIC_ACQUIRE);
    __atomic_store_n(&exhibition_settings_var, value, __ATOMIC_RELEASE);
  } else if (focus == 8) {
    value = __atomic_load_n(&exhibition_settings_player_condition,
                            __ATOMIC_ACQUIRE) == 2u ? 5u : 2u;
    __atomic_store_n(&exhibition_settings_player_condition, value,
                     __ATOMIC_RELEASE);
    exhibition_apply_match_settings(match);
    exhibition_refresh_match_conditions();
  } else {
    return;
  }

  debugPrintf("exhibition: custom Match Settings row=%u value=%u\n", focus,
              value);
}

static int exhibition_match_settings_cpu_level_visible(void) {
  // Exhibition and local 2P share the same pre-match hub.  Hub mode alone is
  // therefore not enough to decide whether a CPU opponent exists: only the
  // single-controller Exhibition flow owns COM difficulty.
  return __atomic_load_n(&exhibition_settings_hub_mode, __ATOMIC_ACQUIRE) &&
         pes_controller_exhibition_single_controller_mode();
}

static uint32_t exhibition_match_settings_first_index(void) {
  // Row zero is TIME in the native matchmaking popup and COM LEVEL in the
  // single-player pre-match hub.  Local 2P has no CPU opponent, so only that
  // mode skips row zero and exposes the compact 1..3 range.
  const int hub_mode =
      __atomic_load_n(&exhibition_settings_hub_mode, __ATOMIC_ACQUIRE) != 0;
  return hub_mode && !exhibition_match_settings_cpu_level_visible() ? 1u : 0u;
}

static uint32_t pes_exhibition_is_test_match(void) {
  if (__atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE))
    return 1;
  return exhibition_is_test_match_original
             ? exhibition_is_test_match_original()
             : 0;
}

typedef struct {
  uint32_t team_id;
  const uint32_t *player_unique_ids;
  const uint8_t *shirt_numbers;
  uint32_t player_count;
} ExhibitionMasterRoster;

#if PES_PLAYER_MIGRATION_CANARY
typedef struct {
  uint32_t player_unique_id;
  uint8_t overall;
  uint8_t primary_position;
} ExhibitionMigrationPlayerRating;
#endif

#if PES_PESDB_RUNTIME_ROSTERS
typedef struct {
  uint32_t player_unique_id;
  uint32_t owner_team_id;
} ExhibitionPesdbPlayerOwner;

typedef struct {
  uint32_t player_unique_id;
  uint8_t overall;
  uint8_t primary_position;
} ExhibitionPesdbPlayerRating;

typedef struct {
  uint32_t team_id;
  uint8_t forward;
  uint8_t midfield;
  uint8_t defence;
  uint8_t overall;
} ExhibitionPesdbTeamRating;
#endif

#if PES_EXPERIMENT_INTER_MIAMI
static const ExhibitionMasterRoster experimental_inter_miami_roster = {
    EXHIBITION_INTER_MIAMI_LOGICAL_TEAM_ID,
    experimental_inter_miami_players,
    experimental_inter_miami_shirts,
    (uint32_t)(sizeof(experimental_inter_miami_players) /
               sizeof(experimental_inter_miami_players[0])),
};
#endif

// PlayerAssignment.raw is the authoritative base-club membership table. The
// mobile build loads Team.raw and Player.raw, but its old myClub-only startup
// path leaves the Team records' runtime member arrays empty. Every PlayerId is
// resolved back through CommonWork so matches use the game's real master
// player records and abilities. The expanded clubs below were admitted only
// after their complete PlayerAssignment membership was validated against
// Player.raw.
static const uint32_t exhibition_barcelona_players[] = {
    61672u,  108662u, 104418u, 126426u, 121314u, 38568u,
    138298u, 121985u, 126673u, 42316u,  7511u,   43202u,
    116578u, 45330u,  132153u, 40425u,  37422u,  114661u,
    133157u, 122908u, 110626u, 138300u, 60622u,  138292u,
    8639u,   132535u, 132544u, 42892u,  42641u,  133215u,
};
static const uint8_t exhibition_barcelona_shirts[] = {
    0, 20, 14, 27, 23, 4, 26, 11, 16, 6, 9, 12, 25, 22, 1,
    17, 7, 18, 15, 29, 10, 28, 8, 35, 2, 31, 3, 19, 13, 21,
};
static const uint32_t exhibition_madrid_players[] = {
    44383u,  43076u,  42874u,  57353u,  107889u, 42669u,
    34098u,  36770u,  103420u, 117047u, 8944u,   123124u,
    131379u, 7329u,   140837u, 112940u, 34908u,  113911u,
    42556u,  103408u, 140573u, 36998u,  111343u, 138545u,
    141001u, 113525u, 141417u, 142849u, 118977u, 131387u,
    141615u, 118968u,
};
static const uint8_t exhibition_madrid_shirts[] = {
    0, 4, 5, 1, 22, 13, 9, 7, 10, 19, 8, 12, 25, 3, 31, 18,
    11, 14, 21, 16, 29, 6, 23, 32, 41, 2, 39, 30, 24, 27, 42, 26,
};

#include "exhibition_rosters.inc"
#include "exhibition_migration.inc"
#include "exhibition_rosters_ef10.inc"
#include "exhibition_rosters_pes21_generated.inc"
#if PES_PESDB_RUNTIME_ROSTERS
#include "exhibition_rosters_pesdb_generated.inc"
#endif
#if PES_PLAYER_MIGRATION_CANARY
#include "exhibition_rosters_migration_canary_generated.inc"
// Keep the source-lock identifier in the NRO even when release logging is
// compiled out. The volatile read in the roster route prevents LTO/GC from
// discarding this diagnostic identity string.
static const volatile char exhibition_player_migration_build_id[] =
    PES21_PLAYER_MIGRATION_BUILD_ID;

static const ExhibitionMigrationPlayerRating *
exhibition_find_migration_player_rating(uint32_t player_unique_id) {
  uint32_t low = 0;
  uint32_t high =
      (uint32_t)(sizeof(exhibition_player_migration_canary_ratings) /
                 sizeof(exhibition_player_migration_canary_ratings[0]));
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2u;
    if (exhibition_player_migration_canary_ratings[middle].player_unique_id <
        player_unique_id)
      low = middle + 1u;
    else
      high = middle;
  }
  return low < (uint32_t)(sizeof(exhibition_player_migration_canary_ratings) /
                          sizeof(exhibition_player_migration_canary_ratings[0])) &&
                 exhibition_player_migration_canary_ratings[low]
                         .player_unique_id == player_unique_id
             ? &exhibition_player_migration_canary_ratings[low]
             : NULL;
}
#endif

#if PES_PESDB_RUNTIME_ROSTERS && PES_PESDB_AUTHORITATIVE_OVR
static const ExhibitionPesdbPlayerRating *
exhibition_find_pesdb_player_rating(uint32_t player_unique_id) {
  uint32_t low = 0;
  uint32_t high = (uint32_t)(sizeof(exhibition_pesdb_player_ratings) /
                             sizeof(exhibition_pesdb_player_ratings[0]));
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2u;
    if (exhibition_pesdb_player_ratings[middle].player_unique_id <
        player_unique_id)
      low = middle + 1u;
    else
      high = middle;
  }
  return low < (uint32_t)(sizeof(exhibition_pesdb_player_ratings) /
                          sizeof(exhibition_pesdb_player_ratings[0])) &&
                 exhibition_pesdb_player_ratings[low].player_unique_id ==
                     player_unique_id
             ? &exhibition_pesdb_player_ratings[low]
             : NULL;
}
#endif

#if PES_PESDB_RUNTIME_ROSTERS
static const ExhibitionPesdbTeamRating *
exhibition_find_pesdb_team_rating(uint32_t team_id) {
  uint32_t low = 0;
  uint32_t high = (uint32_t)(sizeof(exhibition_pesdb_team_ratings) /
                             sizeof(exhibition_pesdb_team_ratings[0]));
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2u;
    if (exhibition_pesdb_team_ratings[middle].team_id < team_id)
      low = middle + 1u;
    else
      high = middle;
  }
  return low < (uint32_t)(sizeof(exhibition_pesdb_team_ratings) /
                          sizeof(exhibition_pesdb_team_ratings[0])) &&
                 exhibition_pesdb_team_ratings[low].team_id == team_id
             ? &exhibition_pesdb_team_ratings[low]
             : NULL;
}
#endif

static uint32_t exhibition_player_overall(const void *player,
                                          const uint32_t *position,
                                          uint32_t condition) {
  if (!player || !exhibition_get_player_overall)
    return 0u;

  const uint32_t native_overall =
      exhibition_get_player_overall(player, position, condition);
#if PES_PLAYER_MIGRATION_CANARY
  uint64_t migration_player_id = 0u;
  memcpy(&migration_player_id, (const unsigned char *)player + 44,
         sizeof(migration_player_id));
  const ExhibitionMigrationPlayerRating *migration_rating =
      exhibition_find_migration_player_rating(
          (uint32_t)(migration_player_id >> 32));
  if (migration_rating)
    return migration_rating->overall;
#endif
#if PES_PESDB_RUNTIME_ROSTERS && PES_PESDB_AUTHORITATIVE_OVR
  uint64_t player_id = 0u;
  memcpy(&player_id, (const unsigned char *)player + 44, sizeof(player_id));
  const ExhibitionPesdbPlayerRating *rating =
      exhibition_find_pesdb_player_rating((uint32_t)(player_id >> 32));
  if (rating)
    return rating->overall;
#endif
  return native_overall;
}

static int exhibition_pesdb_team_rating(uint32_t team_id, uint32_t *forward,
                                        uint32_t *midfield,
                                        uint32_t *defence) {
#if PES_PESDB_RUNTIME_ROSTERS
  const ExhibitionPesdbTeamRating *rating =
      exhibition_find_pesdb_team_rating(team_id);
  if (!rating)
    return 0;
  if (forward)
    *forward = rating->forward;
  if (midfield)
    *midfield = rating->midfield;
  if (defence)
    *defence = rating->defence;
  return rating->forward && rating->midfield && rating->defence;
#else
  (void)team_id;
  (void)forward;
  (void)midfield;
  (void)defence;
  return 0;
#endif
}

#define EXHIBITION_ARRAY_COUNT(array) (sizeof(array) / sizeof((array)[0]))
#define EXHIBITION_ASSERT_ROSTER(name)                                      \
  _Static_assert(EXHIBITION_ARRAY_COUNT(exhibition_##name##_players) ==     \
                     EXHIBITION_ARRAY_COUNT(exhibition_##name##_shirts),    \
                 "Exhibition roster and shirt counts must match")
EXHIBITION_ASSERT_ROSTER(manchester_united);
EXHIBITION_ASSERT_ROSTER(arsenal);
EXHIBITION_ASSERT_ROSTER(chelsea);
EXHIBITION_ASSERT_ROSTER(liverpool);
EXHIBITION_ASSERT_ROSTER(leeds);
EXHIBITION_ASSERT_ROSTER(west_ham);
EXHIBITION_ASSERT_ROSTER(newcastle);
EXHIBITION_ASSERT_ROSTER(aston);
EXHIBITION_ASSERT_ROSTER(barcelona);
EXHIBITION_ASSERT_ROSTER(madrid);
EXHIBITION_ASSERT_ROSTER(valencia);
EXHIBITION_ASSERT_ROSTER(psg);
EXHIBITION_ASSERT_ROSTER(ajax);
EXHIBITION_ASSERT_ROSTER(psv);
EXHIBITION_ASSERT_ROSTER(inter);
EXHIBITION_ASSERT_ROSTER(juventus);
EXHIBITION_ASSERT_ROSTER(milan);
EXHIBITION_ASSERT_ROSTER(lazio);
EXHIBITION_ASSERT_ROSTER(roma);
EXHIBITION_ASSERT_ROSTER(bayern);
EXHIBITION_ASSERT_ROSTER(river);
EXHIBITION_ASSERT_ROSTER(boca);
EXHIBITION_ASSERT_ROSTER(la_coruna);
EXHIBITION_ASSERT_ROSTER(monaco);
EXHIBITION_ASSERT_ROSTER(marseille);
EXHIBITION_ASSERT_ROSTER(bordeaux);
EXHIBITION_ASSERT_ROSTER(feyenoord);
EXHIBITION_ASSERT_ROSTER(parma);
EXHIBITION_ASSERT_ROSTER(fiorentina);
EXHIBITION_ASSERT_ROSTER(leverkusen);
EXHIBITION_ASSERT_ROSTER(galatasaray);
EXHIBITION_ASSERT_ROSTER(celtic);
EXHIBITION_ASSERT_ROSTER(rangers);
EXHIBITION_ASSERT_ROSTER(olympiakos);
EXHIBITION_ASSERT_ROSTER(dynamo_kyiv);
EXHIBITION_ASSERT_ROSTER(spartak);
EXHIBITION_ASSERT_ROSTER(vasco);
EXHIBITION_ASSERT_ROSTER(barra_funda);
EXHIBITION_ASSERT_ROSTER(manchester_b);
EXHIBITION_ASSERT_ROSTER(everton_b);
EXHIBITION_ASSERT_ROSTER(tottenham_wb);
EXHIBITION_ASSERT_ROSTER(benfica);
EXHIBITION_ASSERT_ROSTER(porto);
EXHIBITION_ASSERT_ROSTER(sporting_cp);
EXHIBITION_ASSERT_ROSTER(atalanta);
EXHIBITION_ASSERT_ROSTER(napoli);
EXHIBITION_ASSERT_ROSTER(torino);
EXHIBITION_ASSERT_ROSTER(brighton_wb);
#define EXHIBITION_NATION(name, team_id, display_name) \
  EXHIBITION_ASSERT_ROSTER(name);
#include "exhibition_nations.inc"
#undef EXHIBITION_NATION
#undef EXHIBITION_ASSERT_ROSTER
#undef EXHIBITION_ARRAY_COUNT

static const ExhibitionMasterRoster exhibition_master_rosters[] = {
    {
        100,
        exhibition_manchester_united_players,
        exhibition_manchester_united_shirts,
        sizeof(exhibition_manchester_united_players) /
            sizeof(exhibition_manchester_united_players[0]),
    },
    {
        101,
        exhibition_arsenal_players,
        exhibition_arsenal_shirts,
        sizeof(exhibition_arsenal_players) /
            sizeof(exhibition_arsenal_players[0]),
    },
    {
        102,
        exhibition_chelsea_players,
        exhibition_chelsea_shirts,
        sizeof(exhibition_chelsea_players) /
            sizeof(exhibition_chelsea_players[0]),
    },
    {
        103,
        exhibition_liverpool_players,
        exhibition_liverpool_shirts,
        sizeof(exhibition_liverpool_players) /
            sizeof(exhibition_liverpool_players[0]),
    },
    {
        104,
        exhibition_leeds_players,
        exhibition_leeds_shirts,
        sizeof(exhibition_leeds_players) /
            sizeof(exhibition_leeds_players[0]),
    },
    {
        105,
        exhibition_west_ham_players,
        exhibition_west_ham_shirts,
        sizeof(exhibition_west_ham_players) /
            sizeof(exhibition_west_ham_players[0]),
    },
    {
        106,
        exhibition_newcastle_players,
        exhibition_newcastle_shirts,
        sizeof(exhibition_newcastle_players) /
            sizeof(exhibition_newcastle_players[0]),
    },
    {
        107,
        exhibition_aston_players,
        exhibition_aston_shirts,
        sizeof(exhibition_aston_players) /
            sizeof(exhibition_aston_players[0]),
    },
    {
        108,
        exhibition_barcelona_players,
        exhibition_barcelona_shirts,
        sizeof(exhibition_barcelona_players) /
            sizeof(exhibition_barcelona_players[0]),
    },
    {
        109,
        exhibition_madrid_players,
        exhibition_madrid_shirts,
        sizeof(exhibition_madrid_players) /
            sizeof(exhibition_madrid_players[0]),
    },
    {
        110,
        exhibition_valencia_players,
        exhibition_valencia_shirts,
        sizeof(exhibition_valencia_players) /
            sizeof(exhibition_valencia_players[0]),
    },
    {
        114,
        exhibition_psg_players,
        exhibition_psg_shirts,
        sizeof(exhibition_psg_players) / sizeof(exhibition_psg_players[0]),
    },
    {
        116,
        exhibition_ajax_players,
        exhibition_ajax_shirts,
        sizeof(exhibition_ajax_players) / sizeof(exhibition_ajax_players[0]),
    },
    {
        118,
        exhibition_psv_players,
        exhibition_psv_shirts,
        sizeof(exhibition_psv_players) / sizeof(exhibition_psv_players[0]),
    },
    {
        119,
        exhibition_inter_players,
        exhibition_inter_shirts,
        sizeof(exhibition_inter_players) / sizeof(exhibition_inter_players[0]),
    },
    {
        120,
        exhibition_juventus_players,
        exhibition_juventus_shirts,
        sizeof(exhibition_juventus_players) /
            sizeof(exhibition_juventus_players[0]),
    },
    {
        121,
        exhibition_milan_players,
        exhibition_milan_shirts,
        sizeof(exhibition_milan_players) / sizeof(exhibition_milan_players[0]),
    },
    {
        122,
        exhibition_lazio_players,
        exhibition_lazio_shirts,
        sizeof(exhibition_lazio_players) / sizeof(exhibition_lazio_players[0]),
    },
    {
        125,
        exhibition_roma_players,
        exhibition_roma_shirts,
        sizeof(exhibition_roma_players) / sizeof(exhibition_roma_players[0]),
    },
    {
        127,
        exhibition_bayern_players,
        exhibition_bayern_shirts,
        sizeof(exhibition_bayern_players) /
            sizeof(exhibition_bayern_players[0]),
    },
    {
        138,
        exhibition_river_players,
        exhibition_river_shirts,
        sizeof(exhibition_river_players) / sizeof(exhibition_river_players[0]),
    },
    {
        139,
        exhibition_boca_players,
        exhibition_boca_shirts,
        sizeof(exhibition_boca_players) / sizeof(exhibition_boca_players[0]),
    },
    {
        111,
        exhibition_la_coruna_players,
        exhibition_la_coruna_shirts,
        sizeof(exhibition_la_coruna_players) /
            sizeof(exhibition_la_coruna_players[0]),
    },
    {
        112,
        exhibition_monaco_players,
        exhibition_monaco_shirts,
        sizeof(exhibition_monaco_players) /
            sizeof(exhibition_monaco_players[0]),
    },
    {
        113,
        exhibition_marseille_players,
        exhibition_marseille_shirts,
        sizeof(exhibition_marseille_players) /
            sizeof(exhibition_marseille_players[0]),
    },
    {
        115,
        exhibition_bordeaux_players,
        exhibition_bordeaux_shirts,
        sizeof(exhibition_bordeaux_players) /
            sizeof(exhibition_bordeaux_players[0]),
    },
    {
        117,
        exhibition_feyenoord_players,
        exhibition_feyenoord_shirts,
        sizeof(exhibition_feyenoord_players) /
            sizeof(exhibition_feyenoord_players[0]),
    },
    {
        123,
        exhibition_parma_players,
        exhibition_parma_shirts,
        sizeof(exhibition_parma_players) /
            sizeof(exhibition_parma_players[0]),
    },
    {
        124,
        exhibition_fiorentina_players,
        exhibition_fiorentina_shirts,
        sizeof(exhibition_fiorentina_players) /
            sizeof(exhibition_fiorentina_players[0]),
    },
    {
        128,
        exhibition_leverkusen_players,
        exhibition_leverkusen_shirts,
        sizeof(exhibition_leverkusen_players) /
            sizeof(exhibition_leverkusen_players[0]),
    },
    {
        130,
        exhibition_galatasaray_players,
        exhibition_galatasaray_shirts,
        sizeof(exhibition_galatasaray_players) /
            sizeof(exhibition_galatasaray_players[0]),
    },
    {
        131,
        exhibition_celtic_players,
        exhibition_celtic_shirts,
        sizeof(exhibition_celtic_players) /
            sizeof(exhibition_celtic_players[0]),
    },
    {
        132,
        exhibition_rangers_players,
        exhibition_rangers_shirts,
        sizeof(exhibition_rangers_players) /
            sizeof(exhibition_rangers_players[0]),
    },
    {
        133,
        exhibition_olympiakos_players,
        exhibition_olympiakos_shirts,
        sizeof(exhibition_olympiakos_players) /
            sizeof(exhibition_olympiakos_players[0]),
    },
    {
        134,
        exhibition_dynamo_kyiv_players,
        exhibition_dynamo_kyiv_shirts,
        sizeof(exhibition_dynamo_kyiv_players) /
            sizeof(exhibition_dynamo_kyiv_players[0]),
    },
    {
        135,
        exhibition_spartak_players,
        exhibition_spartak_shirts,
        sizeof(exhibition_spartak_players) /
            sizeof(exhibition_spartak_players[0]),
    },
    {
        136,
        exhibition_vasco_players,
        exhibition_vasco_shirts,
        sizeof(exhibition_vasco_players) /
            sizeof(exhibition_vasco_players[0]),
    },
    {
        137,
        exhibition_barra_funda_players,
        exhibition_barra_funda_shirts,
        sizeof(exhibition_barra_funda_players) /
            sizeof(exhibition_barra_funda_players[0]),
    },
    {
        173,
        exhibition_manchester_b_players,
        exhibition_manchester_b_shirts,
        sizeof(exhibition_manchester_b_players) /
            sizeof(exhibition_manchester_b_players[0]),
    },
    {
        177,
        exhibition_everton_b_players,
        exhibition_everton_b_shirts,
        sizeof(exhibition_everton_b_players) /
            sizeof(exhibition_everton_b_players[0]),
    },
    {
        179,
        exhibition_tottenham_wb_players,
        exhibition_tottenham_wb_shirts,
        sizeof(exhibition_tottenham_wb_players) /
            sizeof(exhibition_tottenham_wb_players[0]),
    },
    {
        191,
        exhibition_benfica_players,
        exhibition_benfica_shirts,
        sizeof(exhibition_benfica_players) /
            sizeof(exhibition_benfica_players[0]),
    },
    {
        192,
        exhibition_porto_players,
        exhibition_porto_shirts,
        sizeof(exhibition_porto_players) /
            sizeof(exhibition_porto_players[0]),
    },
    {
        193,
        exhibition_sporting_cp_players,
        exhibition_sporting_cp_shirts,
        sizeof(exhibition_sporting_cp_players) /
            sizeof(exhibition_sporting_cp_players[0]),
    },
    {
        234,
        exhibition_atalanta_players,
        exhibition_atalanta_shirts,
        sizeof(exhibition_atalanta_players) /
            sizeof(exhibition_atalanta_players[0]),
    },
    {
        327,
        exhibition_napoli_players,
        exhibition_napoli_shirts,
        sizeof(exhibition_napoli_players) /
            sizeof(exhibition_napoli_players[0]),
    },
    {
        333,
        exhibition_torino_players,
        exhibition_torino_shirts,
        sizeof(exhibition_torino_players) /
            sizeof(exhibition_torino_players[0]),
    },
    {
        377,
        exhibition_brighton_wb_players,
        exhibition_brighton_wb_shirts,
        sizeof(exhibition_brighton_wb_players) /
            sizeof(exhibition_brighton_wb_players[0]),
    },
#define EXHIBITION_NATION(name, team_id, display_name)                    \
  {                                                                      \
      team_id, exhibition_##name##_players, exhibition_##name##_shirts, \
      sizeof(exhibition_##name##_players) /                              \
          sizeof(exhibition_##name##_players[0]),                        \
  },
#include "exhibition_nations.inc"
#undef EXHIBITION_NATION
};

static const ExhibitionMasterRoster *exhibition_find_sorted_roster(
    const ExhibitionMasterRoster *rosters, uint32_t roster_count,
    uint32_t team_id) {
  uint32_t low = 0;
  uint32_t high = roster_count;
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2u;
    if (rosters[middle].team_id < team_id)
      low = middle + 1u;
    else
      high = middle;
  }
  return low < roster_count && rosters[low].team_id == team_id
             ? &rosters[low]
             : NULL;
}

#if PES_PESDB_RUNTIME_ROSTERS
static int exhibition_sorted_team_contains(const uint32_t *team_ids,
                                            uint32_t team_count,
                                            uint32_t team_id) {
  uint32_t low = 0;
  uint32_t high = team_count;
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2u;
    if (team_ids[middle] < team_id)
      low = middle + 1u;
    else
      high = middle;
  }
  return low < team_count && team_ids[low] == team_id;
}

static uint32_t exhibition_pesdb_player_owner(uint32_t player_unique_id) {
  uint32_t low = 0;
  uint32_t high = (uint32_t)(sizeof(exhibition_pesdb_player_owners) /
                             sizeof(exhibition_pesdb_player_owners[0]));
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2u;
    if (exhibition_pesdb_player_owners[middle].player_unique_id <
        player_unique_id)
      low = middle + 1u;
    else
      high = middle;
  }
  if (low < (uint32_t)(sizeof(exhibition_pesdb_player_owners) /
                       sizeof(exhibition_pesdb_player_owners[0])) &&
      exhibition_pesdb_player_owners[low].player_unique_id ==
          player_unique_id)
    return exhibition_pesdb_player_owners[low].owner_team_id;
  return 0u;
}
#endif

static int exhibition_roster_player_allowed(
    const ExhibitionMasterRoster *roster, uint32_t player_unique_id) {
  if (roster) {
    const int manager_allowed = manager_dummy_player_allowed(roster->team_id, player_unique_id);
    if (manager_allowed >= 0) return manager_allowed;
    const int career_allowed = ml_frontend_player_allowed(roster->team_id, player_unique_id);
    if (career_allowed >= 0) return career_allowed;
  }
#if PES_PESDB_RUNTIME_ROSTERS
  if (roster && exhibition_sorted_team_contains(
                    exhibition_pesdb_club_team_ids,
                    (uint32_t)(sizeof(exhibition_pesdb_club_team_ids) /
                               sizeof(exhibition_pesdb_club_team_ids[0])),
                    roster->team_id)) {
    const uint32_t owner = exhibition_pesdb_player_owner(player_unique_id);
    return !owner || owner == roster->team_id;
  }
#else
  (void)roster;
  (void)player_unique_id;
#endif
  // Club ownership cleanup must never remove national-team membership.
  return 1;
}

static uint32_t exhibition_roster_effective_player_count(
    const ExhibitionMasterRoster *roster) {
  if (!roster)
    return 0u;
  uint32_t count = 0u;
  for (uint32_t i = 0; i < roster->player_count; i++) {
    if (exhibition_roster_player_allowed(roster,
                                         roster->player_unique_ids[i]))
      count++;
  }
  return count;
}

static const ExhibitionMasterRoster *exhibition_find_roster(
    uint32_t team_id) {
  if (manager_dummy_plan_editor()) {
    uint32_t home=0u,away=0u,count=0u;
    if (!manager_dummy_plan_teams(&home,&away) || (team_id!=home && team_id!=away)) return NULL;
    const uint32_t side=team_id==away;
    static ExhibitionMasterRoster manager_rosters[2];
    static uint32_t manager_players[2][GAMEPLAN_PRESET_MAX_PLAYERS];
    static uint8_t manager_shirts[2][GAMEPLAN_PRESET_MAX_PLAYERS];
    if (!manager_dummy_roster(team_id,manager_players[side],manager_shirts[side],&count) ||
        count<18u || count>GAMEPLAN_PRESET_MAX_PLAYERS) return NULL;
    manager_rosters[side]=(ExhibitionMasterRoster){team_id,manager_players[side],manager_shirts[side],count};
    return &manager_rosters[side];
  }
  if (ml_frontend_match_active() && ml_frontend_player_allowed(team_id,0u)>=0) {
    /* National fixtures use the paired native national assignments below.
     * Stable per-club storage: a HOME lookup cannot invalidate AWAY's
     * pointer. Only the match imports this overlay; base PESDB stays intact. */
    static ExhibitionMasterRoster career_rosters[ML_MAX_CLUBS];
    static uint32_t career_players[ML_MAX_CLUBS][ML_SQUAD_SIZE];
    static uint8_t career_shirts[ML_MAX_CLUBS][ML_SQUAD_SIZE];
    const MasterLeague *career = ml_frontend_career();
    const MlClub *club = ml_find_club(career, team_id);
    if (!club) return NULL;
    const uint32_t index = (uint32_t)(club - career->clubs);
    uint32_t count = 0u;
    if (index >= ML_MAX_CLUBS || !ml_frontend_roster(team_id,
        career_players[index], career_shirts[index], &count)) return NULL;
    career_rosters[index] = (ExhibitionMasterRoster){team_id,
        career_players[index], career_shirts[index], count};
    return &career_rosters[index];
  }
  const ExhibitionMasterRoster *roster = NULL;
#if PES_PLAYER_MIGRATION_CANARY
  // The migration NRO and canary OBB are a matched pair. Only representative
  // teams are overridden until hardware validates the rewritten native rows.
  if (exhibition_player_migration_build_id[0] == '\0')
    return NULL;
  roster = exhibition_find_sorted_roster(
      exhibition_player_migration_canary_rosters,
      (uint32_t)(sizeof(exhibition_player_migration_canary_rosters) /
                 sizeof(exhibition_player_migration_canary_rosters[0])),
      team_id);
  if (roster) {
    static uint32_t migration_id_logged;
    if (!__atomic_exchange_n(&migration_id_logged, 1u, __ATOMIC_ACQ_REL))
      debugPrintf("PES21PLAYERMIGRATION canary build=%s\n",
                  (const char *)exhibition_player_migration_build_id);
    return roster;
  }
#endif
#if PES_PESDB_RUNTIME_ROSTERS
  // PESDB Authentic is the release source of current club membership, roster
  // order, and shirt numbers. The generated table points at physical PES21
  // rows whose verified values are shipped in the matching Player.bin patch.
  roster = exhibition_find_sorted_roster(
      exhibition_pesdb_master_rosters,
      (uint32_t)(sizeof(exhibition_pesdb_master_rosters) /
                 sizeof(exhibition_pesdb_master_rosters[0])),
      team_id);
  if (roster)
    return roster;
#endif
#if PES_EXPERIMENT_INTER_MIAMI
  if (team_id == EXHIBITION_INTER_MIAMI_LOGICAL_TEAM_ID)
    return &experimental_inter_miami_roster;
#endif
  // Prefer the generated eFootball 10 compatibility roster. These entries
  // contain only IDs that the PES21 CommonWork database can resolve, so this
  // changes no player objects and adds no per-frame work.
  roster = exhibition_find_sorted_roster(
      exhibition_ef10_master_rosters,
      (uint32_t)(sizeof(exhibition_ef10_master_rosters) /
                 sizeof(exhibition_ef10_master_rosters[0])),
      team_id);
  if (roster)
    return roster;

  // Every generated catalog team has a native PES21 baseline unless it is
  // one of the explicitly retained legacy entries below.
  roster = exhibition_find_sorted_roster(
      exhibition_pes21_master_rosters,
      (uint32_t)(sizeof(exhibition_pes21_master_rosters) /
                 sizeof(exhibition_pes21_master_rosters[0])),
      team_id);
  if (roster)
    return roster;

  for (uint32_t i = 0;
       i < sizeof(exhibition_master_rosters) /
               sizeof(exhibition_master_rosters[0]);
       i++) {
    if (exhibition_master_rosters[i].team_id == team_id)
      return &exhibition_master_rosters[i];
  }
  return NULL;
}

static uint32_t match_hud_resolve_shirt_number_impl(uint32_t team_id,
                                                    uint32_t unique_id) {
  if (!team_id || !unique_id)
    return 0u;
  const ExhibitionMasterRoster *roster = exhibition_find_roster(team_id);
  if (roster && roster->player_unique_ids && roster->shirt_numbers) {
    for (uint32_t i = 0; i < roster->player_count; ++i) {
      if (roster->player_unique_ids[i] == unique_id)
        return (uint32_t)roster->shirt_numbers[i];
    }
  }
  return 0u;
}
static uint32_t (*match_hud_resolve_shirt_number)(uint32_t, uint32_t) =
    &match_hud_resolve_shirt_number_impl;

static int exhibition_is_valid_team(uint32_t team_id) {
  const ExhibitionMasterRoster *roster = exhibition_find_roster(team_id);
  // A selector entry without a full starting squad can never reach kickoff.
  const int catalogued = exhibition_team_catalog_find(team_id) != NULL;
  return catalogued && exhibition_roster_effective_player_count(roster) >= 11u;
}

static int exhibition_matchup_ready(void) {
  return exhibition_is_valid_team(
             __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE)) &&
         exhibition_is_valid_team(
             __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE));
}

static uint32_t exhibition_picker_seed_team(uint32_t team_id) {
  return exhibition_is_valid_team(team_id)
             ? team_id
             : exhibition_team_catalog_first_id();
}

static uint32_t exhibition_first_other_team(uint32_t team_id) {
  return exhibition_team_catalog_first_other_id(team_id);
}

static void exhibition_refresh_uniforms(void *tmpdb_match,
                                         const uint32_t *home_team_id,
                                         const uint32_t *away_team_id) {
  if (!home_team_id || !away_team_id || !exhibition_check_uniform)
    return;
  exhibition_check_uniform(home_team_id, away_team_id, 0);
  const uint32_t home_uniform =
      tmpdb_match && exhibition_match_get_uni_id
          ? exhibition_match_get_uni_id(tmpdb_match, 0)
          : UINT32_MAX;
  const uint32_t away_uniform =
      tmpdb_match && exhibition_match_get_uni_id
          ? exhibition_match_get_uni_id(tmpdb_match, 1)
          : UINT32_MAX;
  debugPrintf("exhibition: refreshed uniforms HOME=%u COM=%u\n",
              home_uniform, away_uniform);
}

static void exhibition_apply_selected_uniforms(void *match) {
  if (!exhibition_match_set_uni_id)
    return;
  if (!match)
    match = exhibition_get_tmpdb_match();
  if (!match)
    return;
  for (uint32_t side = 0; side < 2; side++) {
    if (!__atomic_load_n(&exhibition_selected_uniform_valid[side],
                         __ATOMIC_ACQUIRE))
      continue;
    const uint32_t uniform_id = __atomic_load_n(
        &exhibition_selected_uniform_id[side], __ATOMIC_ACQUIRE);
    exhibition_match_set_uni_id(match, side, uniform_id);
  }
}

static void exhibition_gameplan_refresh_uniform_choices(void) {
  memset(exhibition_uniform_choices, 0,
         sizeof(exhibition_uniform_choices));
  memset(exhibition_uniform_choice_count, 0,
         sizeof(exhibition_uniform_choice_count));
  memset(exhibition_uniform_choice_index, 0,
         sizeof(exhibition_uniform_choice_index));

  const uint32_t selected_team[2] = {
      __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE),
      __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE),
  };
  void *match = exhibition_get_tmpdb_match();
  const uint32_t encoded_team[2] = {
      exhibition_native_team_id(selected_team[0]),
      exhibition_native_team_id(selected_team[1]),
  };
  // Match the stock MyClubMatchSelectUniform preparation path: enumerate
  // each club's master Uniform record instead of relying on the optional
  // six-entry "extra uniform" list (which is empty for normal clubs).
  // checkUniform already ran when this matchup was installed; running it here
  // again would reset a kit the player selected before reopening this page.
  void *manager = exhibition_tmpdb_manager_get_instance
                      ? exhibition_tmpdb_manager_get_instance()
                      : NULL;
  void *common_work = NULL;
  if (manager)
    memcpy(&common_work, (unsigned char *)manager + 64,
           sizeof(common_work));

  for (uint32_t side = 0; side < 2; side++) {
    uint32_t current = match && exhibition_match_get_uni_id
                           ? exhibition_match_get_uni_id(match, side)
                           : UINT32_MAX;
    const uint32_t persisted = __atomic_load_n(
        &exhibition_selected_uniform_id[side], __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&exhibition_selected_uniform_valid[side],
                        __ATOMIC_ACQUIRE) &&
        (persisted >> 14) ==
            exhibition_physical_team_raw(selected_team[side]))
      current = persisted;
    uint32_t count = 0;
    uint32_t regulation = 0;

    if (selected_team[side] && common_work &&
        exhibition_commonwork_get_team &&
        exhibition_get_valid_uniform_regulation &&
        exhibition_uniform_get_index) {
      void *team = exhibition_commonwork_get_team(
          common_work, &encoded_team[side]);
      regulation = exhibition_get_valid_uniform_regulation(
          &encoded_team[side]);
      if (team) {
        // This is the same embedded tmpdb::Uniform used by the native
        // MyClubMatchSelectUniform::PrepareData implementation.
        const void *uniform = (unsigned char *)team + 0x52a;
        for (uint32_t kind = 0;
             kind < 9 && count < EXHIBITION_UNIFORM_CHOICE_MAX; kind++) {
          // Native returns 10 for a missing outfield-kit kind.
          if (exhibition_uniform_get_index(uniform, regulation, 0, kind) ==
              10u)
            continue;
          exhibition_uniform_choices[side][count++] =
              (encoded_team[side] & 0xffffc000u) |
              ((regulation & 0x1fu) << 9) | kind;
        }
      }
    }

    if (match && exhibition_match_get_extra_uniform_list) {
      for (uint32_t list_index = 0; list_index < 6; list_index++) {
        const uint32_t *entry = exhibition_match_get_extra_uniform_list(
            match, &side, &list_index);
        const uint32_t candidate = entry ? *entry : UINT32_MAX;
        if (candidate == UINT32_MAX ||
            (candidate >> 14) !=
                exhibition_physical_team_raw(selected_team[side]))
          continue;
        uint32_t duplicate = 0;
        for (uint32_t index = 0; index < count; index++) {
          if (exhibition_uniform_choices[side][index] == candidate) {
            duplicate = 1;
            break;
          }
        }
        if (!duplicate && count < EXHIBITION_UNIFORM_CHOICE_MAX)
          exhibition_uniform_choices[side][count++] = candidate;
      }
    }

    // Keep a valid native current id available even for special uniforms not
    // represented by the regular kind table. During the bootstrap's one-frame
    // tmpdb gap, fall back to the club's first encoded kit rather than showing
    // UNAVAILABLE.
    if (current == UINT32_MAX ||
        (current >> 14) !=
            exhibition_physical_team_raw(selected_team[side]))
      current = encoded_team[side];
    uint32_t current_index = UINT32_MAX;
    for (uint32_t index = 0; index < count; index++) {
      if (exhibition_uniform_choices[side][index] == current) {
        current_index = index;
        break;
      }
    }
    if (current_index == UINT32_MAX && selected_team[side] &&
        count < EXHIBITION_UNIFORM_CHOICE_MAX) {
      current_index = count;
      exhibition_uniform_choices[side][count++] = current;
    }
    if (!count && selected_team[side]) {
      exhibition_uniform_choices[side][0] = encoded_team[side];
      count = 1;
      current_index = 0;
    }
    exhibition_uniform_choice_count[side] = count;
    exhibition_uniform_choice_index[side] =
        current_index < count ? current_index : 0;
    if (count) {
      const uint32_t selected = exhibition_uniform_choices[side]
                                                            [exhibition_uniform_choice_index[side]];
      if (match && exhibition_match_set_uni_id)
        exhibition_match_set_uni_id(match, side, selected);
      __atomic_store_n(&exhibition_selected_uniform_id[side], selected,
                       __ATOMIC_RELAXED);
      __atomic_store_n(&exhibition_selected_uniform_valid[side], 1,
                       __ATOMIC_RELEASE);
    }
    debugPrintf("exhibition: custom Game Plan kits side=%u count=%u "
                "selected=%u regulation=%u index=%u\n",
                side, count, current, regulation,
                exhibition_uniform_choice_index[side]);
  }
}

static void exhibition_gameplan_change_uniform(uint32_t side,
                                                int direction) {
  if (side > 1 || !direction || !exhibition_match_set_uni_id)
    return;
  const uint32_t count = exhibition_uniform_choice_count[side];
  if (count < 2)
    return;
  uint32_t index = exhibition_uniform_choice_index[side];
  index = direction > 0 ? (index + 1) % count
                        : (index ? index - 1 : count - 1);
  exhibition_uniform_choice_index[side] = index;
  const uint32_t uniform_id = exhibition_uniform_choices[side][index];
  __atomic_store_n(&exhibition_selected_uniform_id[side], uniform_id,
                   __ATOMIC_RELAXED);
  __atomic_store_n(&exhibition_selected_uniform_valid[side], 1,
                   __ATOMIC_RELEASE);
  void *match = exhibition_get_tmpdb_match();
  if (match)
    exhibition_match_set_uni_id(match, side, uniform_id);
  debugPrintf("exhibition: custom Game Plan kit side=%u choice=%u/%u "
              "uniform=%u\n",
              side, index + 1, count, uniform_id);
}

static const char *exhibition_team_name(uint32_t team_id) {
  return exhibition_team_catalog_name(team_id);
}

static void main_menu_2p_prematch_hub_cache_lineups(void) {
  memset(main_menu_2p_prematch_lineup, 0,
         sizeof(main_menu_2p_prematch_lineup));
  __atomic_store_n(&main_menu_2p_prematch_lineup_count[0], 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_lineup_count[1], 0,
                   __ATOMIC_RELEASE);
  if (__atomic_load_n(&exhibition_plan_ready,__ATOMIC_ACQUIRE)) {
    for (uint32_t side=0;side<2u;side++) {
      const PrematchGameplanSide *s=&exhibition_gameplan_sides[side];
      uint32_t count=0;
      for (uint32_t order=0;order<11u;order++) {
#if PES_MINI_SOCCER_EXPERIMENT
        if (mini_soccer_active() && !mini_soccer_plan_slot_enabled(order)) continue;
#endif
        for (uint32_t i=0;i<s->player_count;i++) {
          const PrematchGameplanPlayer *p=&s->players[i];
          if (!p->starting || p->order_no!=order || !p->name[0]) continue;
          snprintf(main_menu_2p_prematch_lineup[side][count],
              sizeof(main_menu_2p_prematch_lineup[side][count]),"%s",p->name);
          ++count;break;
        }
      }
      __atomic_store_n(&main_menu_2p_prematch_lineup_count[side],count,__ATOMIC_RELEASE);
    }
    return;
  }
  const void *match = exhibition_get_tmpdb_match();
  if (!match || !match_tmpdb_match_get_player || !match_tmpdb_player_get_name)
    return;

  for (uint32_t side = 0; side < 2; side++) {
    uint32_t count = 0;
    const void *common = exhibition_matchplan_common_side(side);
    const void *registry = match_global_registry_get_instance
                               ? match_global_registry_get_instance()
                               : NULL;
    const void *order_info = registry && match_global_registry_get_order_info
                                 ? match_global_registry_get_order_info(registry,
                                                                        side)
                                 : NULL;
    for (uint32_t member = 0;
         member < MAIN_MENU_2P_PREMATCH_LINEUP_COUNT; member++) {
#if PES_MINI_SOCCER_EXPERIMENT
      if (mini_soccer_active() && !mini_soccer_plan_slot_enabled(member)) continue;
#endif
      uint32_t member_id = member;
      if (common && matchplan_common_get_member_id)
        member_id = matchplan_common_get_member_id(common, member);
      else if (order_info && match_order_info_get_member_id)
        member_id = match_order_info_get_member_id(order_info, member);
      if (member_id == UINT32_MAX || member_id == 0xffu || member_id >= 40u)
        continue;
      const void *player =
          match_tmpdb_match_get_player(match, &side, &member_id);
      const char *name = player ? match_tmpdb_player_get_name(player) : NULL;
      if (!name || !name[0])
        continue;
      snprintf(main_menu_2p_prematch_lineup[side][count],
               sizeof(main_menu_2p_prematch_lineup[side][count]), "%s",
               name);
      count++;
    }
    __atomic_store_n(&main_menu_2p_prematch_lineup_count[side], count,
                     __ATOMIC_RELEASE);
  }
  debugPrintf("native 2P prematch: cached lineups HOME=%u AWAY=%u\n",
              __atomic_load_n(&main_menu_2p_prematch_lineup_count[0],
                              __ATOMIC_ACQUIRE),
              __atomic_load_n(&main_menu_2p_prematch_lineup_count[1],
                              __ATOMIC_ACQUIRE));
}

int pes_controller_2p_prematch_hub_active(void) {
  return __atomic_load_n(&main_menu_2p_prematch_hub_active,
                         __ATOMIC_ACQUIRE) != 0;
}

int pes_controller_2p_transition_active(void) {
  if (__atomic_load_n(&local_rematch_handoff_cover,__ATOMIC_ACQUIRE) ||
      (__atomic_load_n(&main_menu_2p_prematch_hub_active,__ATOMIC_ACQUIRE) &&
       !__atomic_load_n(&exhibition_hub_squad_state,__ATOMIC_ACQUIRE))) return 1;
  /* The native bootstrap can publish the Hub one frame before opening the
   * office editor. Keep the opaque loading layer until custom Game Plan has
   * actually published its ready state, including the return teardown. */
  if (native_office_plan_editor() &&
      !pes_controller_custom_prematch_gameplan_active()) return 1;
  return __atomic_load_n(&main_menu_2p_transition_active,
                         __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_controller_2p_transition_kind(void) {
  if (__atomic_load_n(&local_rematch_handoff_cover,__ATOMIC_ACQUIRE) ||
      (__atomic_load_n(&main_menu_2p_prematch_hub_active,__ATOMIC_ACQUIRE) &&
       !__atomic_load_n(&exhibition_hub_squad_state,__ATOMIC_ACQUIRE))) return PES_2P_TRANSITION_LOADING;
  if (native_office_plan_editor() &&
      !pes_controller_custom_prematch_gameplan_active()) return PES_2P_TRANSITION_LOADING;
  return __atomic_load_n(&main_menu_2p_transition_kind, __ATOMIC_ACQUIRE);
}

uint32_t pes_controller_2p_prematch_hub_focus(void) {
  const uint32_t focus = __atomic_load_n(&main_menu_2p_prematch_hub_focus,
                                         __ATOMIC_ACQUIRE);
  return focus < pes_controller_2p_prematch_hub_button_count() ? focus : 0;
}

uint32_t pes_controller_2p_prematch_hub_button_count(void) {
  return (competition_frontend_cup_match_active() ||
          competition_frontend_league_match_active()) ? 4u
                                                 : PES_2P_PREMATCH_HUB_BUTTON_COUNT;
}

uint32_t pes_controller_2p_prematch_hub_page(void) {
  return __atomic_load_n(&main_menu_2p_prematch_hub_page,
                         __ATOMIC_ACQUIRE);
}

uint32_t pes_controller_2p_prematch_hub_page_focus(void) {
  return __atomic_load_n(&main_menu_2p_prematch_hub_page_focus,
                         __ATOMIC_ACQUIRE);
}

int pes_controller_2p_prematch_kit_editing(void) {
  return __atomic_load_n(&main_menu_2p_prematch_kit_editing, __ATOMIC_ACQUIRE) != 0u;
}

const char *pes_controller_2p_prematch_hub_team_name(uint32_t side) {
  if (side > 1)
    return "";
  const uint32_t team_id = __atomic_load_n(
      side ? &exhibition_away_team_id : &exhibition_home_team_id,
      __ATOMIC_ACQUIRE);
  return exhibition_team_name(team_id);
}

uint32_t pes_controller_2p_prematch_hub_badge(uint32_t side) {
  if (side > 1)
    return 0;
  const uint32_t team_id = __atomic_load_n(
      side ? &exhibition_away_team_id : &exhibition_home_team_id,
      __ATOMIC_ACQUIRE);
  return main_menu_2p_team_selector_badge_for_team(team_id);
}

uint32_t pes_controller_2p_prematch_hub_lineup_count(uint32_t side) {
  if (side > 1)
    return 0;
  const uint32_t count = __atomic_load_n(
      &main_menu_2p_prematch_lineup_count[side], __ATOMIC_ACQUIRE);
  return count < MAIN_MENU_2P_PREMATCH_LINEUP_COUNT + 1u ? count : 0;
}

const char *pes_controller_2p_prematch_hub_lineup_name(uint32_t side,
                                                       uint32_t index) {
  return side < 2 &&
                 index < pes_controller_2p_prematch_hub_lineup_count(side)
             ? main_menu_2p_prematch_lineup[side][index]
             : "";
}

uint32_t pes_controller_2p_prematch_hub_kit_count(uint32_t side) {
  return side < 2 ? exhibition_uniform_choice_count[side] : 0;
}

uint32_t pes_controller_2p_prematch_hub_kit_index(uint32_t side) {
  return side < 2 ? exhibition_uniform_choice_index[side] : 0;
}

uint32_t pes_controller_2p_prematch_hub_kit_number(uint32_t side) {
  if (side > 1)
    return 0;
  const uint32_t count = exhibition_uniform_choice_count[side];
  const uint32_t index = exhibition_uniform_choice_index[side];
  if (!count || index >= count)
    return 0;
  // UniformId stores the kit kind in its low seven bits. Bits 9..13 hold the
  // regulation, so masking all lower 14 bits would turn e.g. KIT 1 into 513.
  return (exhibition_uniform_choices[side][index] & 0x7fu) + 1u;
}

int pes_controller_2p_native_uniform_preview_active(void) {
  return pes_controller_2p_prematch_hub_active() &&
         pes_controller_2p_prematch_hub_page() ==
             MAIN_MENU_2P_PREMATCH_PAGE_KITS &&
         __atomic_load_n(&main_menu_2p_native_uniform_window,
                         __ATOMIC_ACQUIRE) != 0 &&
         __atomic_load_n(&main_menu_2p_native_uniform_closing,
                         __ATOMIC_ACQUIRE) == 0 &&
         __atomic_load_n(&main_menu_2p_native_uniform_init_complete,
                         __ATOMIC_ACQUIRE) != 0 &&
         __atomic_load_n(&main_menu_2p_native_uniform_sync_delay,
                         __ATOMIC_ACQUIRE) == 0;
}

uint32_t pes_controller_2p_prematch_hub_stadium_index(void) {
  const uint32_t index = __atomic_load_n(&main_menu_2p_prematch_stadium_index,
                                        __ATOMIC_ACQUIRE);
  return index < pes_controller_stadium_catalog_count() ? index : 0;
}

uint32_t pes_controller_stadium_is_day(void) {
  return !__atomic_load_n(&exhibition_settings_time_zone, __ATOMIC_ACQUIRE);
}

uint32_t pes_controller_night_lighting_balance_enabled(void) {
  return __atomic_load_n(&main_menu_video_graphics, __ATOMIC_ACQUIRE) == 2u &&
         !pes_controller_stadium_is_day();
}

uint32_t pes_controller_roof_shadow_enabled(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) return 0u;
#endif
  // High Day uses an analytic proxy; other presets retain native roof shading.
  return 1u;
}

uint32_t pes_controller_day_stadium_lite_enabled(void) {
  return __atomic_load_n(&main_menu_video_graphics, __ATOMIC_ACQUIRE) == 2u &&
         pes_controller_stadium_is_day() && pes_controller_roof_shadow_enabled();
}

int32_t pes_controller_stadium_shadow_cascades(void) {
  const uint32_t observed = __atomic_load_n(&stadium_shadow_observed, __ATOMIC_ACQUIRE);
  const uint32_t mode = __atomic_load_n(&stadium_shadow_budget_requested, __ATOMIC_ACQUIRE);
  return (observed >> 16) == mode ? (int32_t)(observed & 0xffffu) - 2 : -1;
}


#ifdef NEAR_CAMERA_TRACE
void pes_controller_near_context(NxNearContext *out) {
  *out=(NxNearContext){
    .live=pes_controller_match_hud_inplay(),
    .session=pes_controller_match_hud_session(),
    .stadium=pes_controller_stadium_canary_active(),
    .day=pes_controller_stadium_is_day(),
    .weather=pes_controller_stadium_weather(),
    .season=pes_controller_stadium_season(),
    .quality=__atomic_load_n(&main_menu_video_graphics,__ATOMIC_ACQUIRE),
    .home=__atomic_load_n(&exhibition_home_team_id,__ATOMIC_ACQUIRE),
    .away=__atomic_load_n(&exhibition_away_team_id,__ATOMIC_ACQUIRE),
  };
}
#endif
#ifdef PERF_TRACE
// Render-thread snapshot: no native UObject calls or renderer readback.
uint64_t pes_controller_stadium_perf_key(void) {
  const uint64_t seen = __atomic_load_n(&stadium_perf_camera_tick, __ATOMIC_ACQUIRE);
  const uint32_t live = seen && armTicksToNs(armGetSystemTick() - seen) < 250000000ULL;
  const uint32_t paused = pes_controller_pause_skin_active();
  const uint32_t state = pes_controller_stadium_is_day() |
      (pes_controller_roof_shadow_enabled() << 1) |
      ((__atomic_load_n(&stadium_perf_camera_type, __ATOMIC_ACQUIRE) & 31u) << 2) |
      (__atomic_load_n(&pause_camera_dynamic_wide_custom, __ATOMIC_ACQUIRE) << 7) |
      (__atomic_load_n(&main_menu_video_graphics, __ATOMIC_ACQUIRE) << 8) |
      (__atomic_load_n(&main_menu_video_frame_rate, __ATOMIC_ACQUIRE) << 12) |
      (paused << 13) | (live << 14);
  return ((uint64_t)__atomic_load_n(&stadium_perf_match_id, __ATOMIC_ACQUIRE) << 32) | state;
}
#endif

static void exhibition_select_team(uint32_t side, uint32_t team_id) {
  if (side >= 2 || !exhibition_is_valid_team(team_id))
    return;

  const uint32_t old_home =
      __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE);
  const uint32_t old_away =
      __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE);
  uint32_t home = old_home;
  uint32_t away = old_away;
  if (side == 0) {
    home = team_id;
    if (home == away && exhibition_is_valid_team(away))
      away = old_home != team_id ? old_home
                                 : exhibition_first_other_team(team_id);
  } else {
    away = team_id;
    if (away == home && exhibition_is_valid_team(home))
      home = old_away != team_id ? old_away
                                 : exhibition_first_other_team(team_id);
  }
  __atomic_store_n(&exhibition_home_team_id, home, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_away_team_id, away, __ATOMIC_RELEASE);
  debugPrintf("exhibition: selection side=%u requested=%u HOME=%u COM=%u\n",
              side, team_id, home, away);
}

uintptr_t pes_exhibition_string_get_target(uint32_t string_id) {
  // Main-menu Match choice zero uses this title ID for "eFootball". Return a
  // wrapper-owned literal. The Exhibition hub reuses the stock footer slot
  // for match settings, while Proceed opens the normal Strategy editor.
  static const char exhibition_label[] __attribute__((aligned(2))) =
      "Exhibition";
  static const char training_label[] __attribute__((aligned(2))) =
      "Training";
  static const char training_description[] __attribute__((aligned(2))) =
      "Practice matches and controls";
  static const char settings_label[] __attribute__((aligned(2))) =
      "Settings";
  static const char change_team_label[] __attribute__((aligned(2))) =
      "Tap to Change Team";
  static const char proceed_label[] __attribute__((aligned(2))) = "Proceed";
  static const char play_label[] __attribute__((aligned(2))) = "Play";
  if (string_id == 0x0460005d)
    return (uintptr_t)exhibition_label | 1u;
  if (string_id == 0x0460005e)
    return (uintptr_t)training_label | 1u;
  if (string_id == 0x045d01d4)
    return (uintptr_t)training_description | 1u;
  if (string_id == 0x01f9003d &&
      __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE))
    return (uintptr_t)settings_label | 1u;
  if (string_id == 0x045e0023 &&
      __atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE))
    return (uintptr_t)change_team_label | 1u;
  if (string_id == 0x7fff0001 &&
      __atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE))
    return (uintptr_t)proceed_label | 1u;
  if (string_id == 0x7fff0002 &&
      __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&exhibition_strategy_action, __ATOMIC_ACQUIRE) ==
          EXHIBITION_STRATEGY_START)
    return (uintptr_t)play_label | 1u;
  return exhibition_string_get_resume;
}

static uint32_t exhibition_install_master_roster(
    void *common_work, const uint32_t *team_id,
    const ExhibitionMasterRoster *roster) {
  if (!common_work || !team_id || !roster ||
      !exhibition_commonwork_update_team ||
      !exhibition_commonwork_update_coach ||
      !exhibition_commonwork_update_player ||
      !exhibition_get_player_id_by_unique_id)
    return 0;

  // SetExhibitionTeam imports from CommonWork::UpdateTeam, not the immutable
  // pesdb view returned by GetTeam. Patch that exact runtime Team object.
  unsigned char *team =
      exhibition_commonwork_update_team(common_work, team_id);
  uint32_t actual_team_id = 0;
  if (team)
    memcpy(&actual_team_id, team, sizeof(actual_team_id));
  if (!team || actual_team_id != *team_id) {
    debugPrintf("exhibition: master team lookup failed requested=0x%x "
                "actual=0x%x ptr=%p\n",
                *team_id, actual_team_id, team);
    return 0;
  }

  uint64_t *member_ids = (uint64_t *)(team + 272);
  // SetExhibitionTeam resolves Team::coach_id (+0x250) with this exact mask.
  // GetAppointmentOrder reads Coach+0x218, NOT Team+0x218 (member IDs 33..37).
  uint64_t coach_id;
  memcpy(&coach_id, team + 0x250, sizeof(coach_id));
  coach_id &= UINT64_C(0xffffffff0000ffff);
  unsigned char *coach = exhibition_commonwork_update_coach(common_work, &coach_id);
  if (!coach) {
    debugPrintf("exhibition: missing coach for lineup team=%u\n", *team_id);
    return 0;
  }
  uint8_t *appointment_order = coach + 0x218;
  uint16_t *shirt_numbers = (uint16_t *)(team + 604);
  memset(member_ids, 0, 40 * sizeof(*member_ids));
  memset(appointment_order, 0xff, 40);
  memset(shirt_numbers, 0, 40 * sizeof(*shirt_numbers));

  uint32_t valid = 0;
  uint32_t missing = 0;
  uint32_t reassigned = 0;
  for (uint32_t i = 0; i < roster->player_count && valid < 40; i++) {
    const uint32_t unique_id = roster->player_unique_ids[i];
    if (!exhibition_roster_player_allowed(roster, unique_id)) {
      reassigned++;
      continue;
    }
    const uint64_t player_id =
        exhibition_get_player_id_by_unique_id(&unique_id);
    if ((uint32_t)(player_id >> 32) != unique_id ||
        !exhibition_commonwork_update_player(common_work, player_id)) {
      missing++;
      continue;
    }
    member_ids[valid] = player_id;
    shirt_numbers[valid] = roster->shirt_numbers[i];
    appointment_order[valid] = (uint8_t)valid;
    valid++;
  }

  uint32_t member_flags;
  memcpy(&member_flags, team + 0x3a6, sizeof(member_flags));
  member_flags &= ~(0x7fu << 9);
  member_flags |= (valid & 0x7fu) << 9;
  memcpy(team + 0x3a6, &member_flags, sizeof(member_flags));
  debugPrintf("exhibition: master roster team=0x%x valid=%u missing=%u "
              "reassigned=%u flags=0x%x\n",
              *team_id, valid, missing, reassigned, member_flags);
  return valid;
}

static uint32_t exhibition_refresh_squad_side_player_stats(
    unsigned char *squad_edit, void *common_work, uint32_t side) {
  const uint32_t raw_team = __atomic_load_n(
      side ? &exhibition_away_team_id : &exhibition_home_team_id,
      __ATOMIC_ACQUIRE);
  const ExhibitionMasterRoster *roster = exhibition_find_roster(raw_team);
  void *squad_data = exhibition_squad_edit_get_squad_data(squad_edit, side);
  if (!roster || !squad_data)
    return 0;

  uint32_t squad_count = exhibition_squad_data_get_player_count(squad_data);
  if (squad_count > 40)
    squad_count = 40;

  uint32_t updated = 0;
  uint64_t consumed = 0u;
  for (uint32_t slot = 0; slot < squad_count; ++slot) {
    void *squad_player =
        exhibition_squad_data_get_player_by_index(squad_data, &slot);
    if (!squad_player)
      continue;

    // LoadSquadDataFromMatchPlanData initializes this lookup key from the
    // selected matchPlan identity BEFORE hydrating the normal/boosted copies.
    // Those copies may still contain a donor or placeholder, so neither their
    // PlayerId nor vector order can be used as the source of identity here.
    // Native tmpdb::PlayerId: storage locator at +0, XOR-protected unique ID
    // at +4, serial at +8. The match-local locator is NOT a card type or a
    // stable identity: CommonWork and Match can locate the same player with
    // different low 16 bits (Match also uses HOME/AWAY sentinel locators).
    // Preserve the destination key and resolve the master by unique ID only.
    if (!exhibition_common_get_crypt_key)
      continue;
    uint32_t encoded_unique_id = 0;
    uint16_t match_locator = 0;
    memcpy(&encoded_unique_id, (const unsigned char *)squad_player + 4, 4);
    memcpy(&match_locator, squad_player, 2);
    const uint32_t unique_id =
        encoded_unique_id ^ exhibition_common_get_crypt_key();
    const uint64_t player_id =
        exhibition_get_player_id_by_unique_id(&unique_id);
    uint32_t roster_index = UINT32_MAX;
    for (uint32_t i = 0; i < roster->player_count && i < 64u; ++i) {
      if (roster->player_unique_ids[i] == unique_id &&
          exhibition_roster_player_allowed(roster, unique_id)) {
        roster_index = i;
        break;
      }
    }

    if (!unique_id || (uint32_t)(player_id >> 32) != unique_id ||
        roster_index == UINT32_MAX || (consumed & (1ULL << roster_index))) {
      debugPrintf("exhibition: squad identity rejected side=%u slot=%u "
                  "unique=%u id=0x%llx locator=%u roster=%u\n",
                  side, slot, unique_id, (unsigned long long)player_id,
                  match_locator, roster_index);
      continue;
    }
    consumed |= 1ULL << roster_index;

    unsigned char *player =
        exhibition_commonwork_update_player(common_work, player_id);
    uint64_t actual_player_id = 0;
    if (player)
      memcpy(&actual_player_id, player + 44, sizeof(actual_player_id));
    if (!player || actual_player_id != player_id) {
      debugPrintf("exhibition: squad master lookup failed side=%u slot=%u "
                  "unique=%u expected=0x%llx actual=0x%llx\n",
                  side, slot, unique_id, (unsigned long long)player_id,
                  (unsigned long long)actual_player_id);
      continue;
    }

    // SquadPlayer stores its lookup key first, followed by normal and boosted
    // tmpdb::Player copies. Refresh both copies from the authentic master row.
    exhibition_squad_edit_update_player(squad_edit, squad_player, player, 0);
    exhibition_squad_edit_update_player(squad_edit, squad_player, player, 1);

    const void *hydrated =
        match_squad_data_get_tmpdb_player(squad_data, squad_player);
    uint64_t hydrated_id = 0;
    if (hydrated)
      memcpy(&hydrated_id, (const unsigned char *)hydrated + 44,
             sizeof(hydrated_id));
    if (hydrated_id != player_id) {
      debugPrintf("exhibition: squad identity write mismatch side=%u slot=%u "
                  "unique=%u locator=%u expected=0x%llx actual=0x%llx\n",
                  side, slot, unique_id, match_locator,
                  (unsigned long long)player_id, (unsigned long long)hydrated_id);
      continue;
    }

#ifdef DEBUG_LOG
    if (exhibition_get_player_overall && updated < 4) {
      const uint32_t natural_position = 13;
      const uint32_t overall =
          exhibition_player_overall(player, &natural_position, 2);
      debugPrintf("exhibition: squad stats side=%u slot=%u unique=%u "
                  "player=0x%llx overall=%u locator=%u masterLocator=%u\n",
                  side, slot, unique_id,
                  (unsigned long long)player_id, overall,
                  match_locator, (uint16_t)player_id);
    }
#endif
    updated++;
  }

  debugPrintf("exhibition: refreshed squad stats side=%u team=%u "
              "players=%u/%u\n",
              side, raw_team, updated, squad_count);
  return updated;
}

static uint32_t exhibition_refresh_squad_player_stats(void) {
  if (!exhibition_tmpdb_manager_get_instance ||
      !exhibition_commonwork_update_player ||
      !exhibition_get_player_id_by_unique_id ||
      !exhibition_squad_edit_get_squad_data ||
      !exhibition_squad_data_get_player_count ||
      !exhibition_squad_data_get_player_by_index ||
      !exhibition_common_get_crypt_key ||
      !match_squad_data_get_tmpdb_player ||
      !exhibition_squad_edit_update_player)
    return 0;

  void *manager = exhibition_tmpdb_manager_get_instance();
  void *common_work = NULL;
  void *tmpdb_data = NULL;
  if (manager) {
    memcpy(&common_work, (unsigned char *)manager + 64,
           sizeof(common_work));
    memcpy(&tmpdb_data, (unsigned char *)manager + 72,
           sizeof(tmpdb_data));
  }
  if (!common_work || !tmpdb_data)
    return 0;

  unsigned char *squad_edit = (unsigned char *)tmpdb_data + 0x18360;
  uint32_t previous_side = 0;
  memcpy(&previous_side, squad_edit + 5312, sizeof(previous_side));

  uint32_t updated = 0;
  for (uint32_t side = 0; side < 2; side++) {
    // UpdateMemberTmpdbPlayer targets the side stored in SquadEdit, so switch
    // it briefly while refreshing both the home and away squad copies.
    memcpy(squad_edit + 5312, &side, sizeof(side));
    updated += exhibition_refresh_squad_side_player_stats(
        squad_edit, common_work, side);
  }

  memcpy(squad_edit + 5312, &previous_side, sizeof(previous_side));
  return updated;
}

static void exhibition_prepare_team_conditions(uint32_t home_team_id,
                                               uint32_t away_team_id) {
  if (!home_team_id || !away_team_id || !exhibition_setup_random_condition)
    return;
  const uint32_t mode = __atomic_load_n(
      &exhibition_settings_player_condition, __ATOMIC_ACQUIRE) == 2u ? 2u : 5u;
  if (exhibition_condition_initialized &&
      exhibition_condition_team_ids[0] == home_team_id &&
      exhibition_condition_team_ids[1] == away_team_id &&
      exhibition_condition_applied_mode == mode)
    return;
  exhibition_setup_random_condition(&home_team_id, mode, 0u, 0u);
  if (away_team_id != home_team_id)
    exhibition_setup_random_condition(&away_team_id, mode, 0u, 0u);
  exhibition_condition_team_ids[0] = home_team_id;
  exhibition_condition_team_ids[1] = away_team_id;
  exhibition_condition_applied_mode = mode;
  exhibition_condition_initialized = 1u;
}

// A General Setting change after the hub was created must also reach the
// already-copied Match players and SquadEdit copies without rebuilding the
// teams (which would discard the player's pre-game lineup edits).
static void exhibition_refresh_match_conditions(void) {
  const uint32_t home_team_id = exhibition_native_team_id(__atomic_load_n(
      &exhibition_home_team_id, __ATOMIC_ACQUIRE));
  const uint32_t away_team_id = exhibition_native_team_id(__atomic_load_n(
      &exhibition_away_team_id, __ATOMIC_ACQUIRE));
  if (!home_team_id || !away_team_id)
    return;
  exhibition_condition_initialized = 0u;
  exhibition_prepare_team_conditions(home_team_id, away_team_id);
  void *match = exhibition_get_tmpdb_match();
  void *manager = exhibition_tmpdb_manager_get_instance
                      ? exhibition_tmpdb_manager_get_instance() : NULL;
  void *common_work = NULL;
  if (manager)
    memcpy(&common_work, (unsigned char *)manager + 64, sizeof(common_work));
  if (!match || !common_work || !match_tmpdb_match_get_player ||
      !exhibition_commonwork_update_player)
    return;
  for (uint32_t side = 0; side < 2u; ++side) {
    for (uint32_t member = 0; member < 40u; ++member) {
      unsigned char *player = (unsigned char *)match_tmpdb_match_get_player(
          match, &side, &member);
      uint64_t player_id = 0u;
      if (!player)
        continue;
      memcpy(&player_id, player + 44, sizeof(player_id));
      if (!player_id)
        continue;
      const unsigned char *master = (const unsigned char *)
          exhibition_commonwork_update_player(common_work, player_id);
      uint64_t master_id = 0u;
      if (master)
        memcpy(&master_id, master + 44, sizeof(master_id));
      if (master_id != player_id)
        continue;
      player[247] = (player[247] & ~7u) | (master[247] & 7u);
    }
  }
  if (__atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE))
    exhibition_refresh_squad_player_stats();
  exhibition_apply_match_settings(match);
}

static void live_gameplan_capture_identity(void) {
  // Replace the map for every match, even if capture fails. A new fixture must
  // never inherit the previous fixture's players (including same-club rematches).
  memset(live_gameplan_identity, 0, sizeof(live_gameplan_identity));
  memset(live_gameplan_identity_count, 0, sizeof(live_gameplan_identity_count));
  if (!exhibition_squad_data_get_player_count ||
      !exhibition_squad_data_get_player_by_index ||
      !match_squad_data_get_member_id || !match_squad_data_get_tmpdb_player ||
      !match_tmpdb_player_get_name)
    return;

  unsigned char *edit = exhibition_get_squad_edit();
  for (uint32_t side = 0; side < 2; ++side) {
    live_gameplan_identity_team[side] = __atomic_load_n(
        side ? &exhibition_away_team_id : &exhibition_home_team_id,
        __ATOMIC_ACQUIRE);
    void *squad = __atomic_load_n(&exhibition_pre_strategy_squad_snapshot_valid[side],
                                  __ATOMIC_ACQUIRE)
                      ? exhibition_pre_strategy_squad_snapshot[side]
                      : edit && exhibition_squad_edit_get_squad_data
                            ? exhibition_squad_edit_get_squad_data(edit, side) : NULL;
    if (!squad) continue;
    uint32_t count = exhibition_squad_data_get_player_count(squad);
    if (count > PREMATCH_GAMEPLAN_MAX_PLAYERS) count = PREMATCH_GAMEPLAN_MAX_PLAYERS;
    uint64_t seen = 0;
    for (uint32_t index = 0; index < count; ++index) {
      const void *key = exhibition_squad_data_get_player_by_index(squad, &index);
      if (!key) continue;
      uint32_t member = match_squad_data_get_member_id(squad, key);
      if (member >= PREMATCH_GAMEPLAN_MAX_PLAYERS) continue;
      // Ambiguous member mapping is unsafe for substitutions; reject the side.
      if (seen & (1ULL << member)) {
        live_gameplan_identity_count[side] = 0;
        break;
      }
      seen |= 1ULL << member;
      const void *player = match_squad_data_get_tmpdb_player(squad, key);
      const char *name = player ? match_tmpdb_player_get_name(player) : NULL;
      uint64_t id = 0;
      if (player) memcpy(&id, (const unsigned char *)player + 44, sizeof(id));
      if (!id || !(uint32_t)(id >> 32) || !name || !name[0] ||
          strncmp(name, "PLAYER ", 7) == 0)
        continue;
      LiveGameplanIdentity *identity = &live_gameplan_identity[side][member];
      identity->common_player_id = id;
      snprintf(identity->name, sizeof(identity->name), "%s", name);
      const uint32_t portrait = (uint32_t)(id >> 32);
      uint32_t shirt = match_hud_resolve_shirt_number
          ? match_hud_resolve_shirt_number(live_gameplan_identity_team[side], portrait)
          : 0u;
      if (!shirt && match_hud_uniform_number)
        shirt = match_hud_uniform_number((const char *)player + 44,
                                         &live_gameplan_identity_team[side]);
      identity->hud_shirt_number = shirt;
      ++live_gameplan_identity_count[side];
    }
    if (live_gameplan_identity_count[side] < 11) {
      memset(live_gameplan_identity[side], 0, sizeof(live_gameplan_identity[side]));
      live_gameplan_identity_count[side] = 0;
    }
    debugPrintf("pause-v18: captured identity side=%u team=%u members=%u source=%p\n",
        side, live_gameplan_identity_team[side], live_gameplan_identity_count[side], squad);
  }
}

static uint32_t live_gameplan_restore_identity(uint32_t side) {
  if (side > 1 || live_gameplan_identity_count[side] < 11 ||
      !exhibition_commonwork_update_player || !exhibition_squad_edit_update_player ||
      !exhibition_squad_edit_set_my_side || !exhibition_squad_edit_get_my_side ||
      !exhibition_squad_edit_get_squad_data || !exhibition_squad_data_get_player_count ||
      !exhibition_squad_data_get_player_by_index || !match_squad_data_get_member_id ||
      !match_squad_data_get_tmpdb_player || !match_tmpdb_player_get_name)
    return 0;
  const uint32_t team = __atomic_load_n(
      side ? &exhibition_away_team_id : &exhibition_home_team_id, __ATOMIC_ACQUIRE);
  if (team != live_gameplan_identity_team[side]) return 0;
  unsigned char *edit = exhibition_get_squad_edit();
  void *manager = exhibition_tmpdb_manager_get_instance
                      ? exhibition_tmpdb_manager_get_instance() : NULL;
  void *common_work = NULL;
  if (manager) memcpy(&common_work, (unsigned char *)manager + 64, sizeof(common_work));
  void *squad = edit ? exhibition_squad_edit_get_squad_data(edit, side) : NULL;
  if (!squad || !common_work) return 0;
  uint32_t count = exhibition_squad_data_get_player_count(squad);
  if (count > PREMATCH_GAMEPLAN_MAX_PLAYERS) count = PREMATCH_GAMEPLAN_MAX_PLAYERS;
  const uint32_t previous_side = exhibition_squad_edit_get_my_side(edit);
  exhibition_squad_edit_set_my_side(edit, &side);
  uint32_t restored = 0;
  for (uint32_t index = 0; index < count; ++index) {
    const void *key = exhibition_squad_data_get_player_by_index(squad, &index);
    if (!key) continue;
    const uint32_t member = match_squad_data_get_member_id(squad, key);
    if (member >= PREMATCH_GAMEPLAN_MAX_PLAYERS) continue;
    const LiveGameplanIdentity *identity = &live_gameplan_identity[side][member];
    if (!identity->common_player_id) continue;
    const void *player = exhibition_commonwork_update_player(common_work, identity->common_player_id);
    uint64_t actual_id = 0;
    if (player) memcpy(&actual_id, (const unsigned char *)player + 44, sizeof(actual_id));
    const char *name = player ? match_tmpdb_player_get_name(player) : NULL;
    if (!player || actual_id != identity->common_player_id || !name || !name[0]) continue;
    // Same native setter as before-match, but keyed by captured MemberId, not
    // vector index or starting order. Leave lookup keys, formations, stamina,
    // eligibility and substitution reservations owned by the live SquadData.
    exhibition_squad_edit_update_player(edit, key, player, 0);
    exhibition_squad_edit_update_player(edit, key, player, 1);
    const void *updated = match_squad_data_get_tmpdb_player(squad, key);
    uint64_t updated_id = 0;
    if (updated) memcpy(&updated_id, (const unsigned char *)updated + 44, sizeof(updated_id));
    if (updated_id != identity->common_player_id) {
      debugPrintf("pause-v18: identity write mismatch side=%u member=%u expected=%u actual=%u\n",
          side, member, (uint32_t)(identity->common_player_id >> 32), (uint32_t)(updated_id >> 32));
      continue;
    }
    ++restored;
    debugPrintf("pause-v18: identity side=%u index=%u member=%u unique=%u name=%s\n",
        side, index, member, (uint32_t)(actual_id >> 32), identity->name);
  }
  exhibition_squad_edit_set_my_side(edit, &previous_side);
  debugPrintf("pause-v18: restored identity side=%u members=%u/%u captured=%u\n",
      side, restored, count, live_gameplan_identity_count[side]);
  return restored;
}

static int exhibition_seed_selected_tmpdb(void) {
  uint32_t home_raw =
      __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE);
  uint32_t away_raw =
      __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE);
  const ExhibitionMasterRoster *home_roster = exhibition_find_roster(home_raw);
  const ExhibitionMasterRoster *away_roster = exhibition_find_roster(away_raw);
  if (!home_roster || !away_roster || !exhibition_set_team)
    return 0;

  const uint32_t home_team_id = exhibition_native_team_id(home_raw);
  const uint32_t away_team_id = exhibition_native_team_id(away_raw);
  void *manager = exhibition_tmpdb_manager_get_instance
                      ? exhibition_tmpdb_manager_get_instance()
                      : NULL;
  void *common_work = NULL;
  if (manager)
    memcpy(&common_work, (unsigned char *)manager + 64,
           sizeof(common_work));

  const uint32_t home_count = exhibition_install_master_roster(
      common_work, &home_team_id, home_roster);
  const uint32_t away_count = exhibition_install_master_roster(
      common_work, &away_team_id, away_roster);
  if (home_count < 11 || away_count < 11)
    return 0;

  exhibition_prepare_team_conditions(home_team_id, away_team_id);
  exhibition_set_team(&home_team_id, 0, 0);
  exhibition_set_team(&away_team_id, 1, 0);

  unsigned char *tmpdb_match = NULL;
  if (manager) {
    void *tmpdb_data = NULL;
    memcpy(&tmpdb_data, (unsigned char *)manager + 72,
           sizeof(tmpdb_data));
    if (tmpdb_data)
      tmpdb_match = (unsigned char *)tmpdb_data + 0x4b38;
  }

  uint32_t local_user_id = 0;
  void *online_parameter = exhibition_online_parameter_get_instance
                               ? exhibition_online_parameter_get_instance()
                               : NULL;
  void *parameter_common = NULL;
  if (online_parameter)
    memcpy(&parameter_common, (unsigned char *)online_parameter + 8,
           sizeof(parameter_common));
  if (parameter_common && exhibition_parameter_common_get_user_id)
    local_user_id = exhibition_parameter_common_get_user_id(parameter_common);
  if (tmpdb_match && exhibition_tmpdb_match_set_user_id)
    exhibition_tmpdb_match_set_user_id(tmpdb_match, 0, local_user_id);

  exhibition_refresh_uniforms(tmpdb_match, &home_team_id, &away_team_id);

  debugPrintf("exhibition: refreshed matchup HOME=%u(%u) COM=%u(%u) "
              "match=%p user=%u\n",
              home_raw, home_count, away_raw, away_count, tmpdb_match,
              local_user_id);
  return 1;
}

static int exhibition_refresh_selected_tmpdb(void) {
  if (__atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE))
    return exhibition_save_matchplan_sides(3u);
  return exhibition_seed_selected_tmpdb();
}

/* Training::ActDatasync copies the offline MyClub session into Match after
 * SearchWindow has already admitted the custom SquadData. Rebuild the real
 * Match through the selected-team importer, then rebind the plan and commit
 * the EDITED SquadData. Never reload SquadEdit here: that discards reserves,
 * formations and tactics chosen in the hub. Used once before audio freezes
 * its selection, and at the final MatchSetup boundary after stock Strategy. */
static int exhibition_rebase_prepared_matchplan(void) {
  if (live_gameplan_window ||
      !__atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE) ||
      !exhibition_matchplan_get_instance || !exhibition_matchplan_setup_tmpdb)
    return exhibition_prematch_commit_refused("rebase-bindings",UINT32_MAX,UINT32_MAX,0u,1u);
  void *plan = exhibition_matchplan_get_instance();
  if (!plan || !exhibition_seed_selected_tmpdb())
    return exhibition_prematch_commit_refused("selected-import",UINT32_MAX,UINT32_MAX,0u,1u);
  void *match = exhibition_get_tmpdb_match();
  if (!match || !exhibition_tmpdb_match_get_team)
    return exhibition_prematch_commit_refused("match-bindings",UINT32_MAX,UINT32_MAX,0u,1u);
  for (uint32_t side = 0; side < 2u; ++side) {
    const unsigned char *team = exhibition_tmpdb_match_get_team(match, &side);
    uint32_t actual = 0;
    if (team) memcpy(&actual, team, sizeof(actual));
    const uint32_t logical = __atomic_load_n(side ? &exhibition_away_team_id :
        &exhibition_home_team_id, __ATOMIC_ACQUIRE);
    const uint32_t master = exhibition_native_team_id(logical);
    if (!team || !exhibition_match_team_identity(actual, master, side))
      return exhibition_prematch_commit_refused("team-key",side,UINT32_MAX,
          actual,master | (0x3ffdu + side));
  }
  const uint32_t mode = 2u;
  memcpy((unsigned char *)plan + 8u, &mode, sizeof(mode));
  exhibition_matchplan_setup_tmpdb(plan);
  native_lab_assign_matchplan_pads(plan);
  if (!exhibition_save_matchplan_sides(3u)) return 0;
  scene_runtime_note("prematch", "v65 native HOME/AWAY team keys verified; both edited squads committed");
  return 1;
}

static int exhibition_prepare_search_parameters(void) {
  if (!exhibition_parameter_get_instance ||
      !exhibition_parameter_myclub_create_work)
    return 0;
  void *parameter = exhibition_parameter_get_instance(1);
  void *myclub = NULL;
  if (parameter)
    memcpy(&myclub, (unsigned char *)parameter + 24, sizeof(myclub));
  if (!myclub)
    return 0;
  // The stock routine checks every pointer before creating it, so this is
  // safe both on first entry and when returning from Game Plan.
  exhibition_parameter_myclub_create_work(myclub);
  debugPrintf("exhibition: prepared local MyClub work parameter=%p myclub=%p\n",
              parameter, myclub);
  return 1;
}

// cobra::stl::basic_string uses a one-byte short-string tag or the usual
// [capacity, size, data] long representation. Menu flow names longer than 23
// bytes use the latter. Redirect only the stock eFootball/Divisions target;
// every other flow and all startup/network state remain untouched.
uintptr_t pes_exhibition_redirect_flow(void *flow_name_ptr) {
  static const char online_target[] = "MyClub/MainMenu/MenuOnlineMatchTop";
  static const char divisions_target[] = "MyClub/MainMenu/MenuDivisionsTop";
  static const char searching_target[] =
      "MyClub/Match/Training/MenuMatchSearching";
  static const char team_select_target[] =
      "MyClub/Match/Training/MenuMatchTeamSelect";
  static const char post_match_target[] = "MyClub/Match/PostMatchMenu";
  static const char intro_target[] = "Intro/MenuIntroKonamiLogo";
  static const char pretitle_target[] = "Intro/MenuIntroPreTitle";
  static const char title_target[] = "Intro/MenuIntroTitle";
  static const char tutorial_replacement[] = "MyClub/TutorialMatch";
  unsigned char *object = flow_name_ptr;
  char *data = NULL;
  size_t length = 0;
  size_t allocation_size = 0;

  if (object) {
    if (object[0] & 1) {
      size_t encoded_capacity = 0;
      memcpy(&encoded_capacity, object, sizeof(encoded_capacity));
      allocation_size = encoded_capacity & ~(size_t)1;
      memcpy(&length, object + 8, sizeof(length));
      memcpy(&data, object + 16, sizeof(data));
    } else {
      length = object[0] >> 1;
      data = (char *)object + 1;
    }
  }

  if (data && length < 128 && exhibition_flow_log_count < 64) {
    exhibition_flow_log_count++;
    debugPrintf("exhibition: FactoryMobile flow=%.*s length=%u\n",
                (int)length, data, (unsigned int)length);
  }

  if (data && length == sizeof(intro_target) - 1 &&
      memcmp(data, intro_target, sizeof(intro_target) - 1) == 0 &&
      !__atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE)) {
    // The corporate screen is replaced in dt210 itself. Leave that native
    // flow visible, then cover only its hand-off into the title loader.
    __atomic_store_n(&startup_transition_active, 0, __ATOMIC_RELEASE);
  } else if (data &&
             ((length == sizeof(pretitle_target) - 1 &&
               memcmp(data, pretitle_target,
                      sizeof(pretitle_target) - 1) == 0) ||
              (length == sizeof(title_target) - 1 &&
               memcmp(data, title_target,
                      sizeof(title_target) - 1) == 0)) &&
             !__atomic_load_n(&exhibition_session_active,
                              __ATOMIC_ACQUIRE)) {
    __atomic_store_n(&startup_transition_active, 1, __ATOMIC_RELEASE);
    debugPrintf("UE4 menu: startup title transition covered\n");
  }

  const char *matched_target = NULL;
  const char *replacement = NULL;
  if (data && (object[0] & 1)) {
    if (length == sizeof(online_target) - 1 &&
        memcmp(data, online_target, sizeof(online_target) - 1) == 0) {
      matched_target = online_target;
      replacement = tutorial_replacement;
    } else if (length == sizeof(divisions_target) - 1 &&
             memcmp(data, divisions_target,
                    sizeof(divisions_target) - 1) == 0) {
      matched_target = divisions_target;
      replacement = tutorial_replacement;
    } else if (__atomic_load_n(&exhibition_session_active,
                               __ATOMIC_ACQUIRE) &&
               __atomic_load_n(&exhibition_strategy_action,
                               __ATOMIC_ACQUIRE) ==
                   EXHIBITION_STRATEGY_EDIT &&
               ((length == sizeof(post_match_target) - 1 &&
                 memcmp(data, post_match_target,
                        sizeof(post_match_target) - 1) == 0) ||
                (length == sizeof(intro_target) - 1 &&
                 memcmp(data, intro_target,
                        sizeof(intro_target) - 1) == 0))) {
      // Strategy was opened from the Practice Match "Game Plan" footer.
      // Persist the edited plan, then make both Confirm and Back return to
      // the matchup hub instead of starting/leaving the Exhibition.
      void *plan = exhibition_matchplan_get_instance
                       ? exhibition_matchplan_get_instance()
                       : NULL;
      if (plan && exhibition_matchplan_update_tmpdb)
        exhibition_matchplan_update_tmpdb(plan);
      matched_target = length == sizeof(post_match_target) - 1
                           ? post_match_target
                           : intro_target;
      // FactoryMobile's source string only reserves enough storage for the
      // short PostMatch/Intro path. Use TutorialMatch as a short trampoline;
      // its entry hook immediately returns to the Exhibition Matchmaking hub
      // without rebuilding or resetting either selected team.
      replacement = tutorial_replacement;
      __atomic_store_n(&exhibition_plan_ready, 1, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_return_to_selector, 1,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_strategy_action,
                       EXHIBITION_STRATEGY_NONE, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_team_select_active, 0,
                       __ATOMIC_RELEASE);
    } else if (__atomic_load_n(&exhibition_session_active,
                               __ATOMIC_ACQUIRE) &&
               length == sizeof(searching_target) - 1 &&
               memcmp(data, searching_target,
                      sizeof(searching_target) - 1) == 0) {
      __atomic_store_n(&exhibition_searching_active, 1, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_search_refresh_pending, 1,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_search_initial_refresh_ticks,
                       EXHIBITION_INITIAL_REFRESH_TICKS, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_team_select_active, 1,
                       __ATOMIC_RELEASE);
      debugPrintf("exhibition: Matchmaking hub opened: %s\n",
                  searching_target);
    } else if (__atomic_load_n(&exhibition_session_active,
                               __ATOMIC_ACQUIRE) &&
               length == sizeof(team_select_target) - 1 &&
               memcmp(data, team_select_target,
                      sizeof(team_select_target) - 1) == 0) {
      __atomic_store_n(&exhibition_team_select_active, 1,
                       __ATOMIC_RELEASE);
    }
  }
  if (matched_target && replacement) {
    const size_t replacement_length = strlen(replacement);
    if (allocation_size < replacement_length + 1) {
      debugPrintf("exhibition: cannot redirect %s -> %s capacity=%u\n",
                  matched_target, replacement,
                  (unsigned int)allocation_size);
      return exhibition_flow_create_resume;
    }
    memcpy(data, replacement, replacement_length + 1);
    memcpy(object + 8, &replacement_length, sizeof(replacement_length));
    if (replacement == tutorial_replacement &&
        (matched_target == online_target || matched_target == divisions_target)) {
      __atomic_store_n(&exhibition_requested, 1, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_session_active, 1, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_searching_active, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_search_refresh_pending, 0,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_search_initial_refresh_ticks, 0,
                       __ATOMIC_RELEASE);
    }
    debugPrintf("exhibition: redirected %s -> %s\n", matched_target,
                replacement);
  }

  return exhibition_flow_create_resume;
}

// TutorialMatch is also visited by the normal startup flow. Leave that visit
// completely stock. A Divisions/eFootball redirect arms a one-shot request;
// only then change state 0 to the complete local-team initializer (state 3).
// Once the stock graphics/font wait has selected its normal post-tutorial
// route (state 7), enter the stock TrainingInit process. That process prepares
// ParameterMatchSpecialTeamData before it opens Training Team Select, whose
// window already has two club panels, touch/controller selection and a
// proceed button. State 9
// is outside TutorialMatch's 0..8 dispatcher, so the original Main returns
// without also emitting its stock proceed event while FlowTransition owns the
// fade. This keeps the master-data teams produced by state 3 and avoids the
// invalid myClub squad converter entirely.
uintptr_t pes_exhibition_tutorial_main_entry(void *tutorial_flow) {
  if (tutorial_flow &&
      __atomic_exchange_n(&exhibition_return_to_selector, 0,
                          __ATOMIC_ACQ_REL)) {
    const int return_to_prematch = __atomic_exchange_n(
        &main_menu_2p_prematch_return_pending, 0, __ATOMIC_ACQ_REL);
    uint32_t *state = (uint32_t *)((unsigned char *)tutorial_flow + 540);
    void *listener = exhibition_flow_listener_instance
                         ? *exhibition_flow_listener_instance
                         : NULL;
    if (listener && exhibition_flow_direct_set) {
      static const char searching_flow[] =
          "MyClub/Match/Training/MenuMatchSearching";
      exhibition_prepare_search_parameters();
      exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                                 searching_flow);
      *state = 9;
      __atomic_store_n(&exhibition_requested, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_searching_active, 1,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_search_refresh_pending, 1,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_search_initial_refresh_ticks,
                       EXHIBITION_INITIAL_REFRESH_TICKS, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_team_select_active, 1,
                       __ATOMIC_RELEASE);
      if (return_to_prematch) {
        // The hub is the host for this selector instance.  If the user backs
        // out from here, close the bootstrap session and return to the tiles
        // instead of falling through to the stock searching page.
        __atomic_store_n(&main_menu_2p_selector_postbootstrap_host, 1,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&main_menu_2p_prematch_hub_active, 1,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&main_menu_2p_transition_active, 0,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&main_menu_2p_transition_kind,
                         MAIN_MENU_2P_TRANSITION_NONE, __ATOMIC_RELEASE);
        __atomic_store_n(&main_menu_2p_prematch_hub_page,
                         MAIN_MENU_2P_PREMATCH_PAGE_MAIN, __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_team_select_active, 0,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0,
                         __ATOMIC_RELEASE);
        main_menu_2p_prematch_hub_input_armed[0] = 0;
        main_menu_2p_prematch_hub_input_armed[1] = 0;
        main_menu_2p_prematch_hub_cache_lineups();
        exhibition_gameplan_refresh_uniform_choices();
      }
      debugPrintf("exhibition: Game Plan closed; trampoline -> %s prematch=%d\n",
                  searching_flow, return_to_prematch);
      return exhibition_tutorial_main_resume;
    }
    // Retry next frame if the global listener has not been published yet.
    __atomic_store_n(&exhibition_return_to_selector, 1, __ATOMIC_RELEASE);
  }

  if (tutorial_flow &&
      __atomic_load_n(&exhibition_requested, __ATOMIC_ACQUIRE)) {
    uint32_t *state = (uint32_t *)((unsigned char *)tutorial_flow + 540);
    /* DirectSet may reuse the parked TutorialMatch object on a second local
     * match. State 9 is our own terminal state, outside native Main's 0..8
     * dispatcher. An explicit fresh bootstrap must re-enter the initializer;
     * otherwise a reused object can stay under the loading cover forever.
     * Do not rewind native in-progress states or the unrequested startup. */
    if (*state == 0 || *state == 9) {
      *state = 3;
      scene_runtime_note("local match","bootstrap initialize (fresh or parked object)");
      debugPrintf("exhibition: TutorialMatch initialize -> 3\n");
    } else if (*state == 7) {
      void *listener = exhibition_flow_listener_instance
                           ? *exhibition_flow_listener_instance
                           : NULL;
      if (listener && exhibition_flow_direct_set) {
        static const char searching_flow[] =
            "MyClub/Match/Training/MenuMatchSearching";
        static const char strategy_flow[] = "MyClub/Match/MenuMatchMenu";
        const int native_lab = pes_controller_native_pad_lab_active();
        const uint32_t bootstrap_mode = __atomic_exchange_n(
            &main_menu_2p_prematch_bootstrap_mode,
            MAIN_MENU_2P_PREMATCH_BOOT_NONE, __ATOMIC_ACQ_REL);
        const int open_prematch_hub =
            bootstrap_mode == MAIN_MENU_2P_PREMATCH_BOOT_HUB &&
            (native_lab || __atomic_load_n(&exhibition_session_active,
                                           __ATOMIC_ACQUIRE));
        if (!native_lab) {
          __atomic_store_n(&exhibition_home_team_id, 0, __ATOMIC_RELEASE);
          __atomic_store_n(&exhibition_away_team_id, 0, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&exhibition_select_side, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_strategy_action,
                         EXHIBITION_STRATEGY_NONE, __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_plan_ready, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_return_to_selector, 0,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_searching_active,
                         (!native_lab || open_prematch_hub) ? 1 : 0,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_search_refresh_pending, 1,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_search_initial_refresh_ticks,
                         EXHIBITION_INITIAL_REFRESH_TICKS, __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_team_select_active, native_lab ? 0 : 1,
                         __ATOMIC_RELEASE);
        if (exhibition_status_get_instance && exhibition_status_set_game_mode)
          exhibition_status_set_game_mode(exhibition_status_get_instance(),
                                          72);
        exhibition_prepare_search_parameters();
        exhibition_refresh_selected_tmpdb();
        exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                                   open_prematch_hub
                                       ? searching_flow
                                       : (native_lab ? strategy_flow
                                                     : searching_flow));
        if (open_prematch_hub) {
          __atomic_store_n(&main_menu_2p_selector_postbootstrap_host, 1,
                           __ATOMIC_RELEASE);
          exhibition_gameplan_refresh_uniform_choices();
          main_menu_2p_prematch_hub_cache_lineups();
          __atomic_store_n(&main_menu_2p_prematch_hub_focus, 2,
                           __ATOMIC_RELEASE);
          __atomic_store_n(&main_menu_2p_prematch_hub_page,
                           MAIN_MENU_2P_PREMATCH_PAGE_MAIN,
                           __ATOMIC_RELEASE);
          __atomic_store_n(&main_menu_2p_prematch_hub_page_focus, 0,
                           __ATOMIC_RELEASE);
          __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0,
                           __ATOMIC_RELEASE);
          main_menu_2p_prematch_hub_input_armed[0] = 0;
          main_menu_2p_prematch_hub_input_armed[1] = 0;
          __atomic_store_n(&main_menu_2p_prematch_hub_active, 1,
                           __ATOMIC_RELEASE);
          __atomic_store_n(&main_menu_2p_transition_active, 0,
                           __ATOMIC_RELEASE);
          __atomic_store_n(&main_menu_2p_transition_kind,
                           MAIN_MENU_2P_TRANSITION_NONE, __ATOMIC_RELEASE);
          __atomic_store_n(&main_menu_controller_active, 0,
                           __ATOMIC_RELEASE);
          debugPrintf("native 2P prematch: Tutorial bootstrap -> hub\n");
        } else if (native_lab) {
          __atomic_store_n(&exhibition_strategy_action,
                           EXHIBITION_STRATEGY_START, __ATOMIC_RELEASE);
          __atomic_store_n(&exhibition_strategy_pending, 1,
                           __ATOMIC_RELEASE);
        }
        *state = 9;
        __atomic_store_n(&exhibition_requested, 0, __ATOMIC_RELEASE);
        debugPrintf("exhibition: TutorialMatch initialized master teams; "
                    "DirectSet -> %s nativeLab=%d prematch=%d\n",
                    open_prematch_hub
                        ? searching_flow
                        : (native_lab ? strategy_flow : searching_flow),
                    native_lab, open_prematch_hub);
      } else {
        debugPrintf("exhibition: waiting for FlowListener instance=%p "
                    "DirectSet=%p\n",
                    listener, exhibition_flow_direct_set);
      }
    }
  }
  return exhibition_tutorial_main_resume;
}

// Adapt the stock Training Team Select window into the Exhibition matchup
// screen. The original window already owns the two touchable team panels and
// launches MyClubFlowTeamSelect. During an Exhibition session both rows use
// the same master-club picker; this wrapper keeps independent HOME/AWAY IDs.
uintptr_t pes_exhibition_training_touch_entry(void *window,
                                              const void *touch_info) {
  (void)window;
  if (touch_info &&
      __atomic_load_n(&exhibition_team_select_active, __ATOMIC_ACQUIRE)) {
    uint32_t side = UINT32_MAX;
    memcpy(&side, (const unsigned char *)touch_info + 8, sizeof(side));
    if (side < 2) {
      const uint32_t selected_team =
          side == 0
              ? __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE)
              : __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE);
      const uint32_t team_id = exhibition_picker_seed_team(selected_team);
      __atomic_store_n(&exhibition_select_side, side, __ATOMIC_RELEASE);
      if (exhibition_set_test_match_team_id)
        exhibition_set_test_match_team_id(
            exhibition_physical_team_raw(team_id));
      debugPrintf("exhibition: team picker open side=%u current=%u seed=%u "
                  "physical=%u\n",
                  side, selected_team, team_id,
                  exhibition_physical_team_raw(team_id));
    }
  }
  return exhibition_training_touch_resume;
}

uintptr_t pes_exhibition_training_list_entry(void *window, void *page,
                                             const uint32_t *side_ptr) {
  (void)window;
  (void)page;
  if (side_ptr &&
      __atomic_load_n(&exhibition_team_select_active, __ATOMIC_ACQUIRE)) {
    const uint32_t side = *side_ptr;
    if (side < 2 && exhibition_set_test_match_team_id) {
      const uint32_t selected_team =
          side == 0
              ? __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE)
              : __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE);
      const uint32_t team_id = exhibition_picker_seed_team(selected_team);
      exhibition_set_test_match_team_id(exhibition_physical_team_raw(team_id));
    }
  }
  return exhibition_training_list_resume;
}

uintptr_t pes_exhibition_training_child_entry(void *window,
                                              const void *child_name,
                                              uint32_t selected_team_id) {
  (void)window;
  (void)child_name;
  const uint32_t logical_team_id =
      exhibition_logical_team_id(selected_team_id);
  if (__atomic_load_n(&exhibition_team_select_active, __ATOMIC_ACQUIRE) &&
      exhibition_is_valid_team(logical_team_id)) {
    const uint32_t side =
        __atomic_load_n(&exhibition_select_side, __ATOMIC_ACQUIRE);
    exhibition_select_team(side, logical_team_id);
    __atomic_store_n(&exhibition_plan_ready, 0, __ATOMIC_RELEASE);
    debugPrintf("exhibition: selected side=%u team=%u native=%u\n", side,
                logical_team_id, selected_team_id);
  }
  return exhibition_training_child_resume;
}

// Practice Match is the single Exhibition hub. The stock footer uses key 0
// for Next and key 3 for its HOME/AWAY dialog. Replace both transitions with
// scoped Strategy entries: key 3 shows the editor and returns here, while
// Next seeds the same match plan invisibly and continues to MatchSetup.
uintptr_t pes_exhibition_training_footer_entry(void *window,
                                               uint32_t footer_key) {
  (void)window;
  if (!__atomic_load_n(&exhibition_team_select_active,
                       __ATOMIC_ACQUIRE) ||
      (footer_key != 0 && footer_key != 3))
    return exhibition_training_footer_resume;

  void *listener = exhibition_flow_listener_instance
                       ? *exhibition_flow_listener_instance
                       : NULL;
  if (!listener || !exhibition_flow_direct_set)
    return exhibition_training_footer_resume;

  static const char strategy_flow[] = "MyClub/Match/MenuMatchMenu";
  const uint32_t action = footer_key == 3 ? EXHIBITION_STRATEGY_EDIT
                                          : EXHIBITION_STRATEGY_START;
  __atomic_store_n(&exhibition_strategy_action, action, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_strategy_pending, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_team_select_active, 0, __ATOMIC_RELEASE);
  exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                             strategy_flow);
  debugPrintf("exhibition: Practice Match footer key=%u -> Strategy action=%u\n",
              footer_key, action);
  return 0;
}

static const char *exhibition_cobra_string_data(const void *string_object,
                                                 size_t *length) {
  const unsigned char *object = string_object;
  if (!object || !length)
    return NULL;
  if (object[0] & 1) {
    const char *data = NULL;
    memcpy(length, object + 8, sizeof(*length));
    memcpy(&data, object + 16, sizeof(data));
    return *length < 128 ? data : NULL;
  }
  *length = object[0] >> 1;
  return (const char *)object + 1;
}

// MatchSearching renders two team cards but, unlike TrainingTeamSelect, does
// not register either card with UE's touch dispatcher. The Android shim
// publishes a completed tap here and this game-thread hook consumes it from
// pes_exhibition_search_post_entry(). Values are side+1 so zero remains the
// lock-free "no request" state.
void pes_exhibition_matchmaking_tap(float normalized_x, float normalized_y) {
  if (!__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE) ||
      normalized_y < 0.18f || normalized_y > 0.87f)
    return;

  uint32_t request = 0;
  if (normalized_x >= 0.06f && normalized_x <= 0.48f)
    request = 1;
  else if (normalized_x >= 0.52f && normalized_x <= 0.94f)
    request = 2;
  if (request)
    __atomic_store_n(&exhibition_search_touch_pending, request,
                     __ATOMIC_RELEASE);
}

static uint64_t exhibition_search_focus_now_ms(void) {
  return armTicksToNs(armGetSystemTick()) / 1000000ULL;
}

void pes_exhibition_search_footer(void *window, uint32_t footer_key);

static void exhibition_search_focus_apply(void *window) {
  if (!window || !exhibition_set_pad_key_active)
    return;
  const int footer_focus = exhibition_search_focus_index >= 2;
  const uint32_t focused_key =
      exhibition_search_focus_index == 2
          ? 1
          : exhibition_search_focus_index == 3
                ? 2
                : exhibition_search_focus_index == 4 ? 3 : 0;
  const int matchup_ready = exhibition_matchup_ready();
  for (uint32_t key = 0; key < 4; key++) {
    const int available = key != 0 || matchup_ready;
    const int active = footer_focus ? (available && key == focused_key)
                                    : available;
    exhibition_set_pad_key_active(window, key, active);
  }
}

void pes_exhibition_search_pad_event(uint32_t buttons,
                                     uint32_t previous_buttons) {
  if (competition_frontend_active())
    return;
  if (!__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE))
    return;

  uint32_t direction = 0;
  if (buttons & (1u << 10))
    direction = 1; // up
  else if (buttons & (1u << 11))
    direction = 2; // down
  else if (buttons & (1u << 12))
    direction = 3; // left
  else if (buttons & (1u << 13))
    direction = 4; // right

  const uint64_t now = exhibition_search_focus_now_ms();
  const int team_popup =
      __atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE);
  const int cpu_popup =
      __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE);
  const int settings_popup =
      __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE);
  const int nested_popup =
      __atomic_load_n(&exhibition_nested_popup_open, __ATOMIC_ACQUIRE);
  if (nested_popup) {
    if (!direction) {
      exhibition_popup_focus_direction = 0;
      return;
    }
    const int pressed = (buttons & (1u << (direction + 9))) != 0 &&
                        !(previous_buttons & (1u << (direction + 9)));
    if (direction != exhibition_popup_focus_direction) {
      exhibition_popup_focus_direction = direction;
      exhibition_popup_focus_started_ms = now;
      exhibition_popup_focus_repeat_ms = now;
    } else if (!pressed && now - exhibition_popup_focus_started_ms < 300) {
      return;
    } else if (!pressed && now - exhibition_popup_focus_repeat_ms < 120) {
      return;
    }
    exhibition_popup_focus_repeat_ms = now;
    const uint32_t nested_kind = __atomic_load_n(
        &exhibition_nested_popup_kind, __ATOMIC_ACQUIRE);
    const uint32_t max_index =
        nested_kind == EXHIBITION_NESTED_SHORT_LIST ? 1 : 5;
    if (direction == 1) {
      if (exhibition_popup_focus_index > 0)
        exhibition_popup_focus_index--;
      else if (nested_kind == EXHIBITION_NESTED_LONG_LIST)
        __atomic_store_n(&exhibition_popup_scroll_request, -1,
                         __ATOMIC_RELEASE);
    } else if (direction == 2) {
      if (exhibition_popup_focus_index < max_index)
        exhibition_popup_focus_index++;
      else if (nested_kind == EXHIBITION_NESTED_LONG_LIST)
        __atomic_store_n(&exhibition_popup_scroll_request, 1,
                         __ATOMIC_RELEASE);
    }
    return;
  }
  if (team_popup || cpu_popup || settings_popup) {
    if (!direction) {
      exhibition_popup_focus_direction = 0;
      return;
    }
    const int pressed = (buttons & (1u << (direction + 9))) != 0 &&
                        !(previous_buttons & (1u << (direction + 9)));
    if (direction != exhibition_popup_focus_direction) {
      exhibition_popup_focus_direction = direction;
      exhibition_popup_focus_started_ms = now;
      exhibition_popup_focus_repeat_ms = now;
    } else if (!pressed && now - exhibition_popup_focus_started_ms < 300) {
      return;
    } else if (!pressed && now - exhibition_popup_focus_repeat_ms < 120) {
      return;
    }
    exhibition_popup_focus_repeat_ms = now;
    if (team_popup &&
        __atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE)) {
      const uint32_t item_count = exhibition_custom_team_item_count();
      const uint32_t old_focus = exhibition_popup_focus_index;
      if (direction == 1) {
        if (exhibition_popup_focus_index >= 2)
          exhibition_popup_focus_index -= 2;
      } else if (direction == 2) {
        if (exhibition_popup_focus_index + 2 < item_count)
          exhibition_popup_focus_index += 2;
        else if ((exhibition_popup_focus_index & 1u) &&
                 exhibition_popup_focus_index + 1 < item_count)
          exhibition_popup_focus_index++;
      } else if (direction == 3) {
        if (exhibition_popup_focus_index & 1u)
          exhibition_popup_focus_index--;
      } else if (direction == 4) {
        if (!(exhibition_popup_focus_index & 1u) &&
            exhibition_popup_focus_index + 1 < item_count)
          exhibition_popup_focus_index++;
      }
      if (old_focus != exhibition_popup_focus_index)
        exhibition_team_scroll_offset =
            (exhibition_popup_focus_index / EXHIBITION_TEAM_GRID_PAGE_SIZE) *
            EXHIBITION_TEAM_GRID_PAGE_SIZE;
      return;
    }
    if (settings_popup) {
      const uint32_t first_index = exhibition_match_settings_first_index();
      if (direction == 1 && exhibition_popup_focus_index > first_index)
        exhibition_popup_focus_index--;
      else if (direction == 2 && exhibition_popup_focus_index + 1 < PES_MATCH_SETTINGS_COUNT)
        exhibition_popup_focus_index++;
      else if (direction == 3)
        exhibition_adjust_match_setting(-1);
      else if (direction == 4)
        exhibition_adjust_match_setting(1);
      return;
    }
    if (cpu_popup) {
      if (direction == 1 && exhibition_popup_focus_index > 0)
        exhibition_popup_focus_index--;
      else if (direction == 2 &&
               exhibition_popup_focus_index + 1 <
                   EXHIBITION_CPU_LEVEL_COUNT)
        exhibition_popup_focus_index++;
      return;
    }
    // Bottom buttons are always reached with B. Directional focus stays in
    // the content so a long team/nation list scrolls immediately at row six.
    const uint32_t max_index = 5;
    if (direction == 1) {
      if (exhibition_popup_focus_index > 0)
        exhibition_popup_focus_index--;
      else if (team_popup || cpu_popup)
        __atomic_store_n(&exhibition_popup_scroll_request, -1,
                         __ATOMIC_RELEASE);
    } else if (direction == 2) {
      if (exhibition_popup_focus_index < max_index)
        exhibition_popup_focus_index++;
      else if (team_popup || cpu_popup)
        __atomic_store_n(&exhibition_popup_scroll_request, 1,
                         __ATOMIC_RELEASE);
    }
    return;
  }

  if (!direction) {
    exhibition_search_focus_direction = 0;
    return;
  }
  const int pressed = (buttons & (1u << (direction + 9))) != 0 &&
                      !(previous_buttons & (1u << (direction + 9)));
  if (direction != exhibition_search_focus_direction) {
    exhibition_search_focus_direction = direction;
    exhibition_search_focus_started_ms = now;
    exhibition_search_focus_repeat_ms = now;
  } else if (!pressed && now - exhibition_search_focus_started_ms < 300) {
    return;
  } else if (!pressed && now - exhibition_search_focus_repeat_ms < 120) {
    return;
  }
  exhibition_search_focus_repeat_ms = now;

  uint32_t next = exhibition_search_focus_index;
  if (next < 2) {
    if (direction == 3 || direction == 4)
      next = next == 0 ? 1 : 0;
    else if (direction == 2)
      next = next == 0 ? 2 : 3;
  } else {
    if (direction == 1)
      next = next == 2 ? 0 : 1;
    else if (direction == 3 && next > 2)
      next--;
    else if (direction == 4 && next < 5)
      next++;
  }
  if (next != exhibition_search_focus_index) {
    exhibition_search_focus_index = next;
    exhibition_search_focus_apply(exhibition_search_window);
  }
}

int pes_controller_menu_touch_target(float *normalized_x,
                                     float *normalized_y) {
  float prompt_x = 0.0f;
  float prompt_y = 0.0f;
  if (pes_controller_start_prompt(&prompt_x, &prompt_y)) {
    if (normalized_x)
      *normalized_x = prompt_x;
    if (normalized_y)
      *normalized_y = prompt_y;
    return 1;
  }
  if (__atomic_load_n(&main_menu_graphics_active, __ATOMIC_ACQUIRE))
    return 0;
  if (__atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
      MAIN_MENU_INFO_CLOSED) {
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.18f;
    return 1;
  }
  if (__atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE)) {
    // A is consumed by the custom overlay after this inert synthetic touch.
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.18f;
    return 1;
  }
  if (__atomic_load_n(&main_menu_2p_team_selector_active, __ATOMIC_ACQUIRE)) {
    // Keep the stock menu inert while the two-pad selector consumes A/B
    // directly from each controller.
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.05f;
    return 1;
  }
  if (pes_main_menu_controller_active()) {
    const uint32_t index = pes_main_menu_focus_index();
    if(index==NX_MAIN_MENU_ONLINE_NATIVE) {
      if(normalized_x)*normalized_x=.5f;
      if(normalized_y)*normalized_y=.05f;
      return 1; /* Inert native coordinate; custom confirm queue owns tile 5. */
    }
    if (index >= 4)
      return 0;
    if (normalized_x)
      *normalized_x = (index & 1) ? 0.745f : 0.255f;
    if (normalized_y)
      *normalized_y = index >= 2 ? 0.825f : 0.465f;
    return 1;
  }
  if (!__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE))
    return 0;
  if (__atomic_load_n(&exhibition_nested_popup_open, __ATOMIC_ACQUIRE)) {
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.194f + 0.111f * exhibition_popup_focus_index;
    return 1;
  }
  if (__atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE)) {
    if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE)) {
      // The custom browser handles A on touch release. Send the synthetic tap
      // to the inert header so the native Matchmaking page cannot activate a
      // card or footer underneath it.
      if (normalized_x)
        *normalized_x = 0.50f;
      if (normalized_y)
        *normalized_y = 0.08f;
      return 1;
    }
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.199f + 0.111f * exhibition_popup_focus_index;
    return 1;
  }
  if (__atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE)) {
    // Custom modals consume A after the synthetic touch is released. Aim the
    // touch at the inert title band so the matchmaking page underneath cannot
    // activate anything first.
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.10f;
    return 1;
  }
  if (__atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE)) {
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.10f;
    return 1;
  }
  if (exhibition_search_focus_index < 2) {
    if (normalized_x)
      *normalized_x = exhibition_search_focus_index == 0 ? 0.255f : 0.745f;
    if (normalized_y)
      *normalized_y = 0.47f;
    return 1;
  }
  if (normalized_x)
    *normalized_x = (float[]){0.13f, 0.37f, 0.63f, 0.87f}
                         [exhibition_search_focus_index - 2];
  if (normalized_y)
    *normalized_y = 0.91f;
  return 1;
}

int pes_controller_menu_back_target(float *normalized_x,
                                    float *normalized_y) {
  if (__atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
      MAIN_MENU_INFO_CLOSED) {
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.18f;
    return 1;
  }
  if (__atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE)) {
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.18f;
    return 1;
  }
  if (__atomic_load_n(&main_menu_2p_team_selector_active, __ATOMIC_ACQUIRE)) {
    if (normalized_x)
      *normalized_x = 0.90f;
    if (normalized_y)
      *normalized_y = 0.92f;
    return 1;
  }
  if (!__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE))
    return 0;

  if (normalized_x)
    *normalized_x = 0.50f;
  if (normalized_y)
    *normalized_y = 0.905f;

  if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE)) {
    if (normalized_x)
      *normalized_x = 0.50f;
    if (normalized_y)
      *normalized_y = 0.08f;
    return 1;
  }

  if (!__atomic_load_n(&exhibition_team_picker_open,
                              __ATOMIC_ACQUIRE) &&
             !__atomic_load_n(&exhibition_cpu_level_popup_open,
                              __ATOMIC_ACQUIRE) &&
             !__atomic_load_n(&exhibition_nested_popup_open,
                              __ATOMIC_ACQUIRE)) {
    if (normalized_x)
      *normalized_x = 0.13f;
    if (normalized_y)
      *normalized_y = 0.91f;
  }
  return 1;
}

void pes_controller_menu_back_pressed(void) {
  if (__atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
      MAIN_MENU_INFO_CLOSED) {
    main_menu_info_close();
    return;
  }
  if (__atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE)) {
    main_menu_video_close();
    return;
  }
  if (__atomic_load_n(&main_menu_2p_team_selector_active, __ATOMIC_ACQUIRE)) {
    main_menu_2p_team_selector_close();
    return;
  }
  const uint32_t custom_team_phase =
      __atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE);
  if (custom_team_phase) {
    if (custom_team_phase == EXHIBITION_TEAM_POPUP_TEAM) {
      __atomic_store_n(&exhibition_custom_team_popup,
                       EXHIBITION_TEAM_POPUP_CATEGORY, __ATOMIC_RELEASE);
    } else {
      __atomic_store_n(&exhibition_custom_team_popup,
                       EXHIBITION_TEAM_POPUP_CLOSED, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_team_picker_open, 0, __ATOMIC_RELEASE);
    }
    exhibition_team_scroll_offset = 0;
    exhibition_popup_focus_index = 0;
    exhibition_popup_focus_direction = 0;
    return;
  }
  if (__atomic_exchange_n(&exhibition_cpu_level_popup_open, 0,
                          __ATOMIC_ACQ_REL)) {
    exhibition_popup_focus_index = 0;
    exhibition_popup_focus_direction = 0;
    debugPrintf("exhibition: custom COM Level closed\n");
    return;
  }
  if (__atomic_exchange_n(&exhibition_settings_popup_open, 0,
                          __ATOMIC_ACQ_REL)) {
    __atomic_store_n(&exhibition_settings_hub_mode, 0, __ATOMIC_RELEASE);
    exhibition_settings_match = NULL;
    exhibition_popup_focus_index = 0;
    exhibition_popup_focus_direction = 0;
    debugPrintf("exhibition: custom Match Settings closed\n");
    return;
  }
  if (!__atomic_load_n(&exhibition_nested_popup_open, __ATOMIC_ACQUIRE))
    return;
  // Let the native child consume the synthetic B/UP first. Its callback will
  // clear this state; the timeout is only a safety net for a missing callback.
  __atomic_store_n(&exhibition_nested_back_pending, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_back_started_ms,
                   exhibition_search_focus_now_ms(), __ATOMIC_RELEASE);
}

void pes_controller_title_ready(void *window) {
  __atomic_store_n(&startup_transition_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&startup_prompt_active, 1, __ATOMIC_RELEASE);

  // The Android title layout exposes its graphics/settings shortcut as the
  // c_menu choice in the lower-right corner. Settings is now available from
  // the compact four-tile page, so keep this duplicate entry out of the title
  // screen. PostInitMobile runs after the choice has been constructed.
  void *root = window && exhibition_window_get_window
                   ? exhibition_window_get_window(window)
                   : NULL;
  void *settings_choice = root ? exhibition_find_root_node(root, "c_menu")
                               : NULL;
  if (settings_choice && exhibition_node_set_visible)
    exhibition_node_set_visible(settings_choice, 0, 2);
  debugPrintf("UE4 menu: title ready root=%p c_menu=%p hidden=%u\n", root,
              settings_choice, settings_choice != NULL);
}

int pes_controller_start_prompt(float *normalized_x, float *normalized_y) {
  if (!__atomic_load_n(&startup_prompt_active, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_team_select_active, __ATOMIC_ACQUIRE))
    return 0;
  if (normalized_x)
    *normalized_x = 0.284f;
  if (normalized_y)
    *normalized_y = 0.704f;
  return 1;
}

int pes_controller_startup_transition_active(void) {
  if (__atomic_load_n(&main_menu_controller_active, __ATOMIC_ACQUIRE)) {
    __atomic_store_n(&startup_transition_active, 0, __ATOMIC_RELEASE);
    return 0;
  }
  return __atomic_load_n(&startup_transition_active, __ATOMIC_ACQUIRE) != 0;
}

int pes_controller_selector_rect(float *x, float *y, float *width,
                                 float *height) {
  exhibition_nested_back_expire();
  float rect_x = 0.0f;
  float rect_y = 0.0f;
  float rect_width = 0.0f;
  float rect_height = 0.0f;
  if (__atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
          MAIN_MENU_INFO_CLOSED ||
      __atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE)) {
    return 0;
  } else if (pes_main_menu_controller_active()) {
    const uint32_t index = pes_main_menu_focus_index();
    if (index >= 4)
      return 0;
    rect_x = (index & 1) ? 0.506f : 0.024f;
    rect_y = index >= 2 ? 0.724f : 0.234f;
    rect_width = 0.470f;
    // The stock cards are not equal-height: the top pair are tall hero cards
    // and the bottom pair are compact action cards. Keep the outline inside
    // their rounded corners instead of bleeding into the gutters.
    rect_height = index >= 2 ? 0.212f : 0.456f;
  } else if (__atomic_load_n(&exhibition_searching_active,
                             __ATOMIC_ACQUIRE)) {
    if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE))
      return 0;
    if (__atomic_load_n(&exhibition_nested_popup_open, __ATOMIC_ACQUIRE)) {
      rect_x = 0.225f;
      rect_y = 0.148f + 0.111f * exhibition_popup_focus_index;
      rect_width = 0.550f;
      rect_height = 0.102f;
    } else if (__atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE)) {
      rect_x = 0.225f;
      // Team category rows sit a few pixels higher than COM's value rows.
      rect_y = 0.138f + 0.111f * exhibition_popup_focus_index;
      rect_width = 0.550f;
      rect_height = 0.106f;
    } else if (__atomic_load_n(&exhibition_cpu_level_popup_open,
                               __ATOMIC_ACQUIRE)) {
      rect_x = 0.225f;
      rect_y = 0.148f + 0.111f * exhibition_popup_focus_index;
      rect_width = 0.550f;
      rect_height = 0.102f;
    } else if (__atomic_load_n(&exhibition_settings_popup_open,
                               __ATOMIC_ACQUIRE)) {
      if (__atomic_load_n(&exhibition_settings_hub_mode, __ATOMIC_ACQUIRE)) {
        rect_x = 0.205f;
        rect_y = 0.258f + 0.105f * exhibition_popup_focus_index;
        rect_width = 0.590f;
        rect_height = 0.080f;
      } else {
        static const float settings_y[5] = {0.320f, 0.540f, 0.645f,
                                            0.750f, 0.915f};
        rect_x = exhibition_popup_focus_index >= 2 ? 0.875f : 0.050f;
        rect_y = settings_y[exhibition_popup_focus_index];
        rect_width = exhibition_popup_focus_index >= 2 ? 0.075f : 0.900f;
        rect_height = 0.100f;
      }
    } else {
    const uint32_t index = exhibition_search_focus_index;
    if (index < 2) {
      rect_x = index == 0 ? 0.035f : 0.520f;
      rect_y = 0.205f;
      rect_width = 0.445f;
      rect_height = 0.615f;
    } else if (index < 6) {
      static const float footer_x[4] = {0.024f, 0.250f, 0.505f, 0.760f};
      static const float footer_width[4] = {0.215f, 0.245f, 0.245f,
                                            0.215f};
      rect_x = footer_x[index - 2];
      rect_y = 0.895f;
      rect_width = footer_width[index - 2];
      rect_height = 0.090f;
    } else {
      return 0;
    }
    }
  } else {
    return 0;
  }
  if (x)
    *x = rect_x;
  if (y)
    *y = rect_y;
  if (width)
    *width = rect_width;
  if (height)
    *height = rect_height;
  return 1;
}

int pes_controller_selector_custom_style(void) {
  // Filled rows are most useful on the two long list pickers; the other
  // screens keep the lighter outline-only treatment.
  return __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) !=
             0 ||
         __atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE) != 0;
}

int pes_controller_custom_team_popup_active(void) {
  return __atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_controller_custom_team_popup_scroll(void) {
  return exhibition_team_scroll_offset;
}

uint32_t pes_controller_custom_team_popup_focus(void) {
  return exhibition_popup_focus_index - exhibition_team_scroll_offset;
}

uint32_t pes_controller_custom_team_popup_visible_count(void) {
  const uint32_t count = exhibition_custom_team_item_count();
  if (exhibition_team_scroll_offset >= count)
    return 0;
  const uint32_t remaining = count - exhibition_team_scroll_offset;
  return remaining < EXHIBITION_TEAM_GRID_PAGE_SIZE
             ? remaining
             : EXHIBITION_TEAM_GRID_PAGE_SIZE;
}

const char *pes_controller_custom_team_popup_label(uint32_t index) {
  if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ==
      EXHIBITION_TEAM_POPUP_TEAM) {
    const ExhibitionTeamCategory *category = exhibition_team_category();
    return category && index < category->team_count
               ? exhibition_team_name(category->teams[index])
               : "";
  }
  const ExhibitionTeamCategory *category = exhibition_team_category_at(index);
  return category ? category->label : "";
}

const char *pes_controller_custom_team_popup_icon(uint32_t index) {
  if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ==
      EXHIBITION_TEAM_POPUP_TEAM) {
    const ExhibitionTeamCategory *category = exhibition_team_category();
    return category ? category->icon : "FC";
  }
  const ExhibitionTeamCategory *category = exhibition_team_category_at(index);
  return category ? category->icon : "";
}

uint32_t pes_controller_custom_team_popup_badge(uint32_t index) {
  if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ==
      EXHIBITION_TEAM_POPUP_TEAM) {
    const ExhibitionTeamCategory *category = exhibition_team_category();
    if (!category || index >= category->team_count)
      return 0;
    return main_menu_2p_team_selector_badge_for_team(
        category->teams[index]);
  }
  const ExhibitionTeamCategory *category = exhibition_team_category_at(index);
  return category ? category->badge_slot : 0;
}

const char *pes_controller_custom_team_popup_title(void) {
  if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ==
      EXHIBITION_TEAM_POPUP_TEAM) {
    const ExhibitionTeamCategory *category = exhibition_team_category();
    return category ? category->label : "SELECT TEAM";
  }
  return "SELECT CATEGORY";
}

uint32_t pes_controller_custom_team_popup_page(void) {
  return exhibition_team_scroll_offset / EXHIBITION_TEAM_GRID_PAGE_SIZE;
}

uint32_t pes_controller_custom_team_popup_page_count(void) {
  const uint32_t count = exhibition_custom_team_item_count();
  return count ? (count + EXHIBITION_TEAM_GRID_PAGE_SIZE - 1) /
                     EXHIBITION_TEAM_GRID_PAGE_SIZE
               : 1;
}

int pes_controller_custom_cpu_popup_active(void) {
  return __atomic_load_n(&exhibition_cpu_level_popup_open,
                         __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_controller_custom_cpu_popup_focus(void) {
  return exhibition_popup_focus_index < EXHIBITION_CPU_LEVEL_COUNT
             ? exhibition_popup_focus_index
             : 0;
}

uint32_t pes_controller_custom_cpu_popup_value(void) {
  const uint32_t value = __atomic_load_n(&exhibition_cpu_level_value,
                                         __ATOMIC_ACQUIRE);
  return value < EXHIBITION_CPU_LEVEL_COUNT ? value : 2;
}

uint32_t pes_controller_custom_cpu_popup_count(void) {
  return EXHIBITION_CPU_LEVEL_COUNT;
}

const char *pes_controller_custom_cpu_popup_label(uint32_t index) {
  return index < EXHIBITION_CPU_LEVEL_COUNT
             ? exhibition_cpu_level_labels[index]
             : "";
}

int pes_controller_custom_match_settings_active(void) {
  return __atomic_load_n(&exhibition_settings_popup_open,
                         __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_controller_custom_match_settings_focus(void) {
  const uint32_t first_index = exhibition_match_settings_first_index();
  return exhibition_popup_focus_index >= first_index &&
                 exhibition_popup_focus_index < PES_MATCH_SETTINGS_COUNT
             ? exhibition_popup_focus_index - first_index
             : 0;
}

uint32_t pes_controller_custom_match_settings_count(void) {
  return PES_MATCH_SETTINGS_COUNT - exhibition_match_settings_first_index();
}

const char *pes_controller_custom_match_settings_label(uint32_t index) {
  static const char *const labels[] = {
      "TIME", "MATCH TIME", "OVERTIME", "PENALTIES", "SUBSTITUTIONS", "INJURIES", "BALL", "VAR", "PLAYER CONDITION"};
  const uint32_t native_index =
      index + exhibition_match_settings_first_index();
  if (native_index == 0 && exhibition_match_settings_cpu_level_visible())
    return "COM LEVEL";
  return native_index < PES_MATCH_SETTINGS_COUNT ? labels[native_index] : "";
}

const char *pes_controller_custom_match_settings_value(uint32_t index) {
  // Add the diagnostic duration without replacing any stock option.
  static const char *const match_time_labels[] = {
      "5 MIN", "6 MIN", "7 MIN", "8 MIN", "9 MIN", "10 MIN"};
  index += exhibition_match_settings_first_index();
  if (index == 0 && exhibition_match_settings_cpu_level_visible()) {
    const uint32_t level = __atomic_load_n(&exhibition_cpu_level_value,
                                            __ATOMIC_ACQUIRE);
    return level < EXHIBITION_CPU_LEVEL_COUNT
               ? exhibition_cpu_level_labels[level]
               : exhibition_cpu_level_labels[2];
  }
  if (index == 0)
    return nx_time_preference_label(pes_controller_stadium_time_preference());
  if (index == 1) {
    const uint32_t minutes = __atomic_load_n(&exhibition_settings_match_time,
                                             __ATOMIC_ACQUIRE);
    if (minutes == 3) return "3 MIN";
    return minutes >= 5 && minutes <= 10 ? match_time_labels[minutes - 5]
                                         : "10 MIN";
  }
  if (index == 2)
    return __atomic_load_n(&exhibition_settings_extra_time,
                           __ATOMIC_ACQUIRE)
               ? "ON"
               : "OFF";
  if (index == 3)
    return __atomic_load_n(&exhibition_settings_penalties,
                           __ATOMIC_ACQUIRE)
               ? "ON"
               : "OFF";
  if (index == 4) {
    const uint32_t subs = __atomic_load_n(&exhibition_settings_substitutions, __ATOMIC_ACQUIRE);
    if (subs == 3) return "3";
    if (subs == 4) return "4";
    return "5";
  }
  if (index == 5)
    return __atomic_load_n(&exhibition_settings_injuries, __ATOMIC_ACQUIRE) ? "ON" : "OFF";
  if (index == 6) {
    static const char *const ball_names[10] = {
      "TRIPLETTA", "UNIFORIA EURO", "WE-PES CLASSIC", "REGISTA", "MOMENTO",
      "SPECIAL BRONZE", "SPECIAL SILVER", "SPECIAL GOLD", "SPECIAL BLACK", "METALLIC EDITION"
    };
    const uint32_t bidx = __atomic_load_n(&exhibition_settings_ball_index, __ATOMIC_ACQUIRE) % 10u;
    return ball_names[bidx];
  }
  if (index == 7)
    return __atomic_load_n(&exhibition_settings_var, __ATOMIC_ACQUIRE) ? "ON" : "OFF";
  if (index == 8)
    return __atomic_load_n(&exhibition_settings_player_condition,
                            __ATOMIC_ACQUIRE) == 2u ? "NORMAL" : "RANDOM";
  return "";
}

int pes_controller_custom_video_settings_active(void) {
  return __atomic_load_n(&main_menu_video_settings_open,
                         __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_controller_custom_video_settings_focus(void) {
  return main_menu_video_focus_index < 3 ? main_menu_video_focus_index : 0;
}

uint32_t pes_controller_custom_video_settings_count(void) {
  return 3;
}

const char *pes_controller_custom_video_settings_label(uint32_t index) {
  static const char *const labels[] = {"GRAPHICS", "FRAME RATE", "CUSTOM PLAYLIST"};
  return index < 3 ? labels[index] : "";
}

const char *pes_controller_custom_video_settings_value(uint32_t index) {
  if (index == 0) {
    const uint32_t graphics =
        __atomic_load_n(&main_menu_video_graphics, __ATOMIC_ACQUIRE);
    return graphics >= 2u ? "HIGH" : graphics == 1u ? "STANDARD" : "LOW";
  }
  if (index == 1)
    return __atomic_load_n(&main_menu_video_frame_rate, __ATOMIC_ACQUIRE)
               ? "30 FPS"
               : "60 FPS";
  if (index == 2) return config.custom_playlist ? "ON" : "OFF";
  return "";
}

static void *match_gameplan_resolve_squad(uint32_t reload) {
  if (reload && matchplan_squad_load)
    matchplan_squad_load();
  if (!exhibition_tmpdb_manager_get_instance ||
      !exhibition_squad_edit_get_squad_data)
    return NULL;

  void *manager = exhibition_tmpdb_manager_get_instance();
  void *tmpdb_data = NULL;
  if (manager)
    memcpy(&tmpdb_data, (unsigned char *)manager + 72,
           sizeof(tmpdb_data));
  if (!tmpdb_data)
    return NULL;

  unsigned char *squad_edit = (unsigned char *)tmpdb_data + 0x18360;
  uint32_t side = 0;
  if (__atomic_load_n(&match_gameplan_pause_route, __ATOMIC_ACQUIRE)) {
    const uint32_t owner = __atomic_load_n(&match_pause_owner_pad,
                                            __ATOMIC_ACQUIRE);
    side = owner == 1u ? 1u : 0u;
  } else {
    side = exhibition_get_match_my_side ? exhibition_get_match_my_side() : 0;
  }
  if (side > 1) {
    memcpy(&side, squad_edit + 5312, sizeof(side));
    if (side > 1)
      side = 0;
  }
  return exhibition_squad_edit_get_squad_data(squad_edit, side);
}

static void match_gameplan_refresh_players(uint32_t reload) {
  match_gameplan_player_count = 0;
  match_gameplan_starter_count = 0;
  match_gameplan_bench_count = 0;
  match_gameplan_squad_data = match_gameplan_resolve_squad(reload);
  void *squad_data = match_gameplan_squad_data;
  if (!squad_data || !exhibition_squad_data_get_player_count ||
      !exhibition_squad_data_get_player_by_index)
    return;

  uint32_t count = exhibition_squad_data_get_player_count(squad_data);
  if (count > MATCH_GAMEPLAN_MAX_PLAYERS)
    count = MATCH_GAMEPLAN_MAX_PLAYERS;
  for (uint32_t index = 0; index < count; index++) {
    void *squad_player =
        exhibition_squad_data_get_player_by_index(squad_data, &index);
    if (!squad_player)
      continue;
    MatchGameplanPlayer *entry =
        &match_gameplan_players[match_gameplan_player_count];
    memset(entry, 0, sizeof(*entry));
    memcpy(entry->player_id, squad_player, sizeof(entry->player_id));
    entry->starting = match_squad_data_is_starting
                          ? match_squad_data_is_starting(
                                squad_data, entry->player_id) != 0
                          : index < 11;
    void *player = match_squad_data_get_tmpdb_player
                       ? match_squad_data_get_tmpdb_player(
                             squad_data, entry->player_id)
                       : NULL;
    const char *name = player && match_tmpdb_player_get_name
                           ? match_tmpdb_player_get_name(player)
                           : NULL;
    if (name && name[0]) {
      strncpy(entry->name, name, sizeof(entry->name) - 1);
      entry->name[sizeof(entry->name) - 1] = '\0';
    } else {
      snprintf(entry->name, sizeof(entry->name), "PLAYER %u", index + 1);
    }
    if (entry->starting)
      match_gameplan_starter_count++;
    else
      match_gameplan_bench_count++;
    match_gameplan_player_count++;
  }
  if (!match_gameplan_starter_count && match_gameplan_player_count) {
    match_gameplan_starter_count =
        match_gameplan_player_count < 11 ? match_gameplan_player_count : 11;
    match_gameplan_bench_count =
        match_gameplan_player_count - match_gameplan_starter_count;
    for (uint32_t index = 0; index < match_gameplan_player_count; index++)
      match_gameplan_players[index].starting =
          index < match_gameplan_starter_count;
  }
  match_gameplan_tactics = match_squad_data_get_tactics
                               ? match_squad_data_get_tactics(squad_data) & 1u
                               : 0;
  if (match_gameplan_starter_index >= match_gameplan_starter_count)
    match_gameplan_starter_index = 0;
  if (match_gameplan_bench_index >= match_gameplan_bench_count)
    match_gameplan_bench_index = 0;
}

static MatchGameplanPlayer *match_gameplan_nth_player(uint32_t starting,
                                                       uint32_t wanted) {
  uint32_t seen = 0;
  for (uint32_t index = 0; index < match_gameplan_player_count; index++) {
    MatchGameplanPlayer *entry = &match_gameplan_players[index];
    if ((uint32_t)entry->starting != starting)
      continue;
    if (seen++ == wanted)
      return entry;
  }
  return NULL;
}

static void match_gameplan_swap_selected(void) {
  void *squad_data = match_gameplan_squad_data;
  MatchGameplanPlayer *starter = match_gameplan_nth_player(
      1, match_gameplan_starter_index);
  MatchGameplanPlayer *bench = match_gameplan_nth_player(
      0, match_gameplan_bench_index);
  if (!squad_data || !starter || !bench ||
      !match_squad_data_get_order_no || !match_squad_data_get_member_id ||
      !match_swap_member_info_construct || !match_replace_squad_player)
    return;

  _Alignas(8) unsigned char starter_info[24] = {0};
  _Alignas(8) unsigned char bench_info[24] = {0};
  match_swap_member_info_construct(
      starter_info,
      match_squad_data_get_order_no(squad_data, starter->player_id),
      match_squad_data_get_member_id(squad_data, starter->player_id),
      starter->player_id);
  match_swap_member_info_construct(
      bench_info,
      match_squad_data_get_order_no(squad_data, bench->player_id),
      match_squad_data_get_member_id(squad_data, bench->player_id),
      bench->player_id);
  match_replace_squad_player(squad_data, starter_info, bench_info);
  if (matchplan_squad_save)
    matchplan_squad_save();
  match_gameplan_refresh_players(0);
}

static const char *prematch_gameplan_role_label(uint32_t role) {
  static const char *const labels[] = {
      "GK", "CB", "LB", "RB", "DMF", "CMF", "LMF",
      "RMF", "AMF", "LWF", "RWF", "SS", "CF",
  };
  return role < sizeof(labels) / sizeof(labels[0]) ? labels[role] : "SUB";
}

#include "gameplan_shapes.h"
#include "gameplan_gesture.h"
typedef FnxGameplanShape PrematchFormationPreset;
#define prematch_formation_presets fnx_gameplan_shapes
#define PREMATCH_FORMATION_PRESET_COUNT FNX_GAMEPLAN_SHAPE_COUNT
#define PREMATCH_ROLE_OPTION_COUNT 13u

static void prematch_gameplan_reset_side(PrematchGameplanSide *state) {
  if (!state)
    return;
  memset(state, 0, sizeof(*state));
  state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
  state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
  state->formation_preset = PREMATCH_FORMATION_PRESET_COUNT;
  strcpy(state->formation_label, "--");
}

static void prematch_gameplan_clear_portrait_pending(uint32_t side) {
  if (side > 1)
    return;
  for (uint32_t index = 0; index < PREMATCH_GAMEPLAN_MAX_PLAYERS; index++) {
    const uintptr_t pending = __atomic_exchange_n(
        &exhibition_gameplan_portrait_pending[side][index], 0,
        __ATOMIC_ACQ_REL);
    free((void *)pending);
    exhibition_gameplan_portrait_ids[side][index] = 0;
  }
}

static uint32_t prematch_gameplan_portrait_id(const void *player,
                                              const unsigned char *player_id) {
  uint32_t id = 0;
  // tmpdb::Player stores the common::PlayerId at offset 48; this is the same
  // value consumed by NodeRectPlayer::SetPlayerTexture in the native UI.
  if (player)
    memcpy(&id, (const unsigned char *)player + 48, sizeof(id));
  if (!id && player_id)
    memcpy(&id, player_id, sizeof(id));
  id &= 0xfff7ffffu; // NodeRectPlayer excludes the legacy variation flag.
  if (match_player_id_without_data_flag)
    id = match_player_id_without_data_flag(id);
  else
    id &= 0x8fffffffu;
#if PES_EXPERIMENT_INTER_MIAMI
  // Original EF10 IDs reuse retired PES21 portrait slots populated only in
  // the detachable Inter Miami dt241 package.
  id = experimental_inter_miami_portrait_id(id);
#endif
  return id;
}

// Bounded copies of already-read portraits, independent of renderer ownership.
#define LIVE_PORTRAIT_CACHE_CAPACITY (2u * PREMATCH_GAMEPLAN_MAX_PLAYERS)
static PesPrematchGameplanPortraitPng *live_portrait_cache[LIVE_PORTRAIT_CACHE_CAPACITY];
static uint64_t live_portrait_cache_stamp[LIVE_PORTRAIT_CACHE_CAPACITY];
static uint64_t live_portrait_cache_clock;

static void live_gameplan_cache_portrait(const PesPrematchGameplanPortraitPng *portrait) {
  uint32_t slot = LIVE_PORTRAIT_CACHE_CAPACITY;
  uint32_t empty = LIVE_PORTRAIT_CACHE_CAPACITY;
  uint32_t oldest = 0;
  // Refresh an existing ID in place: repeated pre-match refreshes must not
  // evict the other team's portraits with duplicate copies of the first team.
  for (uint32_t i = 0; i < LIVE_PORTRAIT_CACHE_CAPACITY; ++i) {
    if (live_portrait_cache[i] && live_portrait_cache[i]->portrait_id == portrait->portrait_id) {
      slot = i;
      break;
    }
    if (!live_portrait_cache[i] && empty == LIVE_PORTRAIT_CACHE_CAPACITY) empty = i;
    if (live_portrait_cache_stamp[i] < live_portrait_cache_stamp[oldest]) oldest = i;
  }
  size_t bytes = sizeof(*portrait) + portrait->byte_count;
  PesPrematchGameplanPortraitPng *copy = malloc(bytes);
  if (!copy) return;
  memcpy(copy, portrait, bytes);
  if (slot == LIVE_PORTRAIT_CACHE_CAPACITY)
    slot = empty < LIVE_PORTRAIT_CACHE_CAPACITY ? empty : oldest;
  free(live_portrait_cache[slot]);
  live_portrait_cache[slot] = copy;
  // Refresh recency for existing IDs too. In A-vs-B followed by A-vs-C,
  // a FIFO ring would evict freshly reloaded A portraits instead of old B.
  live_portrait_cache_stamp[slot] = ++live_portrait_cache_clock;
}

#define LIVE_PORTRAIT_READS 4u
typedef struct {
  void *file;
  uint32_t id;
  uint64_t started;
} LivePortraitRead;
static LivePortraitRead live_portrait_reads[LIVE_PORTRAIT_READS];
static uint32_t live_portrait_failed[LIVE_PORTRAIT_CACHE_CAPACITY];
static uint32_t live_portrait_failed_count;

static void live_gameplan_cancel_portraits(void) {
  for (uint32_t i = 0; i < LIVE_PORTRAIT_READS; ++i) {
    if (live_portrait_reads[i].file && exhibition_sys_file_release)
      exhibition_sys_file_release(live_portrait_reads[i].file);
    memset(&live_portrait_reads[i], 0, sizeof(live_portrait_reads[i]));
  }
  live_portrait_failed_count = 0;
}

static void live_gameplan_portrait_failed(uint32_t id) {
  if (live_portrait_failed_count < LIVE_PORTRAIT_CACHE_CAPACITY)
    live_portrait_failed[live_portrait_failed_count++] = id;
}

static void live_gameplan_request_portrait(uint32_t id) {
  if (!id || !exhibition_sys_file_exists || !exhibition_sys_file_read_start ||
      !exhibition_sys_file_busy || !exhibition_sys_file_error ||
      !exhibition_sys_file_error_stop || !exhibition_sys_file_post_wait ||
      !exhibition_sys_file_create || !exhibition_sys_file_release ||
      !exhibition_sys_file_get_body || !exhibition_sys_file_get_size) return;
  for (uint32_t i = 0; i < live_portrait_failed_count; ++i)
    if (live_portrait_failed[i] == id) return;
  uint32_t slot = LIVE_PORTRAIT_READS;
  for (uint32_t i = 0; i < LIVE_PORTRAIT_READS; ++i) {
    if (live_portrait_reads[i].file && live_portrait_reads[i].id == id) return;
    if (!live_portrait_reads[i].file) slot = i;
  }
  if (slot == LIVE_PORTRAIT_READS) return;
  char path[96];
  snprintf(path, sizeof(path), "common/player/%u.png", id);
  int exists = exhibition_sys_file_exists(path);
  if (!exists && (id & 0x0ff00000u)) {
    snprintf(path, sizeof(path), "common/player/%u.png", id & 0x0003ffffu);
    exists = exhibition_sys_file_exists(path);
  }
  if (!exists) {
    live_gameplan_portrait_failed(id);
    debugPrintf("pause-v19: portrait absent id=%u\n", id);
    return;
  }
  void *file = exhibition_sys_file_create(path, 0xc01);
  if (!file) { live_gameplan_portrait_failed(id); return; }
  LivePortraitRead *read = &live_portrait_reads[slot];
  read->file = file;
  read->id = id;
  read->started = armGetSystemTick();
  // FileThread does the read; never SyncRead/SyncFinish on the UI thread.
  // Release uses native cancellation/zombie ownership for unfinished reads.
  exhibition_sys_file_error_stop(file, 0);
  exhibition_sys_file_post_wait(file, 0);
  exhibition_sys_file_read_start(file);
  debugPrintf("pause-v19: portrait queued id=%u path=%s\n", id, path);
}

static void live_gameplan_poll_portraits(void) {
  static const unsigned char png_signature[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
  for (uint32_t i = 0; i < LIVE_PORTRAIT_READS; ++i) {
    LivePortraitRead *read = &live_portrait_reads[i];
    if (!read->file) continue;
    const int error = exhibition_sys_file_error(read->file);
    const int timed_out = armTicksToNs(armGetSystemTick() - read->started) > 5000000000ULL;
    if (!error && !timed_out && exhibition_sys_file_busy(read->file)) continue;
    const void *body = !error && !timed_out ? exhibition_sys_file_get_body(read->file) : NULL;
    size_t size = body ? exhibition_sys_file_get_size(read->file) : 0;
    int valid = body && size >= 8 && size <= PREMATCH_GAMEPLAN_PORTRAIT_MAX_BYTES &&
        memcmp(body, png_signature, 8) == 0;
    PesPrematchGameplanPortraitPng *portrait = valid ? malloc(sizeof(*portrait) + size) : NULL;
    const int loaded = portrait != NULL;
    if (portrait) {
      portrait->portrait_id = read->id;
      portrait->byte_count = (uint32_t)size;
      memcpy(portrait->bytes, body, size);
      live_gameplan_cache_portrait(portrait);
      free(portrait);
    } else {
      live_gameplan_portrait_failed(read->id);
    }
    debugPrintf("pause-v19: portrait completed id=%u ok=%d bytes=%u error=%d timeout=%d\n",
        read->id, loaded, (unsigned int)size, error, timed_out);
    exhibition_sys_file_release(read->file);
    memset(read, 0, sizeof(*read));
    exhibition_gameplan_portrait_retry_tick[0] = 0;
    exhibition_gameplan_portrait_retry_tick[1] = 0;
  }
}

static _Alignas(4) uint32_t match_hud_portrait_requests[2];

void pes_controller_hud_request_portrait(uint32_t side, uint32_t portrait_id) {
  /* Render thread: IDs only. Native files and the CPU LRU have one owner. */
  if (side < 2u && portrait_id)
    __atomic_store_n(&match_hud_portrait_requests[side], portrait_id, __ATOMIC_RELEASE);
}

static void match_hud_process_portrait_requests(void) {
  uint32_t requests[2];
  for (uint32_t side = 0; side < 2u; ++side)
    requests[side] = __atomic_exchange_n(&match_hud_portrait_requests[side], 0u, __ATOMIC_ACQ_REL);
  if (!(requests[0] | requests[1])) return;
  live_gameplan_poll_portraits();
  for (uint32_t side = 0; side < 2u; ++side) {
    const uint32_t portrait_id = requests[side];
    if (!portrait_id) continue;
    int found = 0;
    for (uint32_t i = 0; i < LIVE_PORTRAIT_CACHE_CAPACITY; ++i) {
      const PesPrematchGameplanPortraitPng *cached = live_portrait_cache[i];
      if (!cached || cached->portrait_id != portrait_id) continue;
      const size_t bytes = sizeof(*cached) + cached->byte_count;
      PesPrematchGameplanPortraitPng *copy = malloc(bytes);
      if (!copy) break;
      memcpy(copy, cached, bytes);
      free((void *)__atomic_exchange_n(
          &exhibition_gameplan_portrait_pending[side][0], (uintptr_t)copy,
          __ATOMIC_ACQ_REL));
      live_portrait_cache_stamp[i] = ++live_portrait_cache_clock;
      found = 1;
      break;
    }
    if (!found) live_gameplan_request_portrait(portrait_id);
  }
}

/* Menu portrait requests contain IDs only; file/LRU ownership stays on the
 * game thread. Separate slots avoid HUD requests starving the visible rows. */
static _Alignas(4) uint32_t editor_portrait_requests[2][9];
void pes_controller_editor_request_portrait(uint32_t side, uint32_t slot, uint32_t id) {
  if (side < 2u && slot < 9u && id)
    __atomic_store_n(&editor_portrait_requests[side][slot], id, __ATOMIC_RELEASE);
}
static void editor_process_portrait_requests(void) {
  uint32_t ids[2][9], any=0;
  for (uint32_t side=0;side<2;side++) for (uint32_t slot=0;slot<9;slot++) {
    ids[side][slot]=__atomic_exchange_n(&editor_portrait_requests[side][slot],0,__ATOMIC_ACQ_REL);
    any|=ids[side][slot];
  }
  if (!any) return;
  live_gameplan_poll_portraits();
  for (uint32_t side=0;side<2;side++) for (uint32_t slot=0;slot<9;slot++) {
    const uint32_t id=ids[side][slot];if(!id)continue;
    int found=0;
    for(uint32_t i=0;i<LIVE_PORTRAIT_CACHE_CAPACITY;i++) {
      const PesPrematchGameplanPortraitPng *cached=live_portrait_cache[i];
      if(!cached || cached->portrait_id!=id)continue;
      const size_t bytes=sizeof(*cached)+cached->byte_count;
      PesPrematchGameplanPortraitPng *copy=malloc(bytes);
      if(!copy)break;
      memcpy(copy,cached,bytes);
      free((void *)__atomic_exchange_n(&exhibition_gameplan_portrait_pending[side][30u+slot],
          (uintptr_t)copy,__ATOMIC_ACQ_REL));
      live_portrait_cache_stamp[i]=++live_portrait_cache_clock;
      found=1;break;
    }
    if(!found)live_gameplan_request_portrait(id);
  }
}

static int match_hud_cached_identity(PesStaminaBarSnapshot *bar,
                                     uint32_t team) {
  const uint32_t side = bar->side;
  if (side > 1u) return 0;
  const MatchHudIdentityCache *cached = &match_hud_identity_cache[side];
  const uint64_t now = armGetSystemTick();
  if (cached->team != team || cached->player_no != bar->player_no ||
      !cached->name[0] || !cached->seen_tick ||
      armTicksToNs(now - cached->seen_tick) > 500000000ULL)
    return 0;
  snprintf(bar->name, sizeof(bar->name), "%s", cached->name);
  bar->portrait_id = cached->portrait_id;
  bar->badge = cached->badge;
  bar->shirt_number = cached->shirt_number;
  return 1;
}

static void match_hud_cache_identity(const PesStaminaBarSnapshot *bar,
                                     uint32_t team) {
  MatchHudIdentityCache *cached = &match_hud_identity_cache[bar->side];
  cached->team = team;
  cached->player_no = bar->player_no;
  cached->portrait_id = bar->portrait_id;
  cached->badge = bar->badge;
  cached->shirt_number = bar->shirt_number;
  cached->seen_tick = armGetSystemTick();
  snprintf(cached->name, sizeof(cached->name), "%s", bar->name);
}

static int match_hud_player_info(PesStaminaBarSnapshot *bar) {
  const uint32_t side = bar->side;
  const uint32_t order = bar->player_no % 11u;
  if (side > 1u)
    return 0;
  const uint32_t team = __atomic_load_n(
      side ? &exhibition_away_team_id : &exhibition_home_team_id, __ATOMIC_ACQUIRE);
  if (!match_global_registry_get_instance ||
      !match_global_registry_get_order_info || !match_order_info_get_member_id)
    return match_hud_cached_identity(bar, team);
  const void *registry = match_global_registry_get_instance();
  const void *orders = registry ? match_global_registry_get_order_info(registry, side) : NULL;
  const uint32_t member = orders ? match_order_info_get_member_id(orders, order) : UINT32_MAX;
  if (member >= PREMATCH_GAMEPLAN_MAX_PLAYERS)
    return match_hud_cached_identity(bar, team);
  const LiveGameplanIdentity *identity = &live_gameplan_identity[side][member];
  // The fixture-owned MemberId map is captured before kickoff, including the
  // bench. Do not require disposable tmpdb UI/player copies to exist before
  // using it. Substitutions still resolve the current native order each call.
  if (live_gameplan_identity_team[side] == team &&
      identity->common_player_id && identity->name[0]) {
    snprintf(bar->name, sizeof(bar->name), "%s", identity->name);
    const uint32_t portrait = (uint32_t)(identity->common_player_id >> 32);
    bar->portrait_id = prematch_gameplan_portrait_id(NULL,
                                                   (const unsigned char *)&portrait);
    bar->badge = pes_controller_2p_prematch_hub_badge(side);
    uint32_t shirt = identity->hud_shirt_number;
    if (!shirt && match_hud_resolve_shirt_number)
      shirt = match_hud_resolve_shirt_number(team, portrait);
    bar->shirt_number = shirt;
    match_hud_cache_identity(bar, team);
    return 1;
  }
  if (!exhibition_tmpdb_manager_get_instance || !match_tmpdb_match_get_player)
    return match_hud_cached_identity(bar, team);
  void *manager = exhibition_tmpdb_manager_get_instance();
  void *data = NULL;
  if (manager) memcpy(&data, (const char *)manager + 72, sizeof(data));
  const void *player = data ? match_tmpdb_match_get_player(
      (const char *)data + 0x4b38, &side, &member) : NULL;
  if (!player) return match_hud_cached_identity(bar, team);
  const char *name = match_tmpdb_player_get_name ? match_tmpdb_player_get_name(player) : NULL;
  if (!name || !name[0]) return match_hud_cached_identity(bar, team);
  snprintf(bar->name, sizeof(bar->name), "%s", name);
  bar->portrait_id = prematch_gameplan_portrait_id(player, NULL);
  bar->badge = pes_controller_2p_prematch_hub_badge(side);
  uint32_t pid = 0;
  uint64_t full_id = 0;
  if (player) {
    memcpy(&full_id, (const unsigned char *)player + 44, sizeof(full_id));
    pid = (uint32_t)(full_id >> 32);
  }
  uint32_t fallback_shirt = match_hud_resolve_shirt_number
      ? match_hud_resolve_shirt_number(team, pid) : 0u;
  if (!fallback_shirt && match_hud_uniform_number)
    fallback_shirt = match_hud_uniform_number((const char *)player + 44, &team);
  bar->shirt_number = fallback_shirt;
  match_hud_cache_identity(bar, team);
  return 1;
}

static int prematch_gameplan_load_portrait(uint32_t side, uint32_t index,
                                           uint32_t portrait_id) {
  // Live editor runs on the native UI thread. Missing SyncRead assets (v11:
  // common/player/65533.png) never complete, preventing custom activation.
  // Do not issue synchronous portrait IO while opening/using the live editor.
  if (side > 1 || index >= PREMATCH_GAMEPLAN_MAX_PLAYERS) return 0;
  if (live_gameplan_open_requested || live_gameplan_window) {
    for (uint32_t i = 0; i < LIVE_PORTRAIT_CACHE_CAPACITY; ++i) {
      const PesPrematchGameplanPortraitPng *cached = live_portrait_cache[i];
      if (!cached || cached->portrait_id != portrait_id) continue;
      size_t bytes = sizeof(*cached) + cached->byte_count;
      void *copy = malloc(bytes);
      if (!copy) return 0;
      memcpy(copy, cached, bytes);
      free((void *)__atomic_exchange_n(&exhibition_gameplan_portrait_pending[side][index],
          (uintptr_t)copy, __ATOMIC_ACQ_REL));
      return 1;
    }
    live_gameplan_request_portrait(portrait_id);
    return 0;
  }
  if (side > 1 || index >= PREMATCH_GAMEPLAN_MAX_PLAYERS || !portrait_id ||
      !exhibition_sys_file_create || !exhibition_sys_file_sync_read ||
      !exhibition_sys_file_get_body || !exhibition_sys_file_get_size ||
      !exhibition_sys_file_release)
    return 0;
  char path[96];
  uint32_t file_id = portrait_id;
  snprintf(path, sizeof(path), "common/player/%u.png", file_id);
  // Never issue a synchronous read for a missing AAsset. On Switch/Ryujinx
  // that request can wait forever and prevent the custom Game Plan opening.
  // Resolve the variation fallback up front when the existence API is
  // available; otherwise retain the legacy read-and-validate path below.
  if (exhibition_sys_file_exists) {
    int exists = exhibition_sys_file_exists(path);
    if (!exists && (portrait_id & 0x0ff00000u)) {
      file_id = portrait_id & 0x0003ffffu;
      snprintf(path, sizeof(path), "common/player/%u.png", file_id);
      exists = exhibition_sys_file_exists(path);
    }
    if (!exists) {
      debugPrintf(
          "native 2P Game Plan: portrait missing id=%u; using blank fallback\n",
          portrait_id);
      return 0;
    }
  }
  void *file = exhibition_sys_file_create(path, 0xc01);
  const void *body = NULL;
  size_t size = 0;
  if (file && exhibition_sys_file_sync_read(file)) {
    body = exhibition_sys_file_get_body(file);
    size = exhibition_sys_file_get_size(file);
  }
  static const unsigned char png_signature[8] = {
      0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  int valid = body && size >= sizeof(png_signature) &&
              size <= PREMATCH_GAMEPLAN_PORTRAIT_MAX_BYTES &&
              memcmp(body, png_signature, sizeof(png_signature)) == 0;
  if (!valid && file_id == portrait_id && (portrait_id & 0x0ff00000u)) {
    if (file)
      exhibition_sys_file_release(file);
    file_id = portrait_id & 0x0003ffffu;
    snprintf(path, sizeof(path), "common/player/%u.png", file_id);
    file = exhibition_sys_file_create(path, 0xc01);
    body = NULL;
    size = 0;
    if (file && exhibition_sys_file_sync_read(file)) {
      body = exhibition_sys_file_get_body(file);
      size = exhibition_sys_file_get_size(file);
    }
    valid = body && size >= sizeof(png_signature) &&
            size <= PREMATCH_GAMEPLAN_PORTRAIT_MAX_BYTES &&
            memcmp(body, png_signature, sizeof(png_signature)) == 0;
  }
  if (!valid) {
    if (file)
      exhibition_sys_file_release(file);
    return 0;
  }
  PesPrematchGameplanPortraitPng *portrait =
      malloc(sizeof(*portrait) + size);
  if (!portrait) {
    exhibition_sys_file_release(file);
    return 0;
  }
  portrait->portrait_id = portrait_id;
  portrait->byte_count = (uint32_t)size;
  memcpy(portrait->bytes, body, size);
  live_gameplan_cache_portrait(portrait);
  exhibition_sys_file_release(file);
  const uintptr_t previous = __atomic_exchange_n(
      &exhibition_gameplan_portrait_pending[side][index], (uintptr_t)portrait,
      __ATOMIC_ACQ_REL);
  free((void *)previous);
  debugPrintf("native 2P Game Plan: portrait side=%u slot=%u id=%u file=%u "
              "bytes=%u\n",
              side, index, portrait_id, file_id, (unsigned int)size);
  return 1;
}

static void prematch_gameplan_load_portraits(uint32_t side) {
  if (side > 1)
    return;
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  for (uint32_t index = 0; index < state->player_count; index++) {
    const uint32_t portrait_id = state->players[index].portrait_id;
    if (exhibition_gameplan_portrait_ids[side][index] == portrait_id)
      continue;
    if (!portrait_id) {
      exhibition_gameplan_portrait_ids[side][index] = 0;
      continue;
    }
    // Keep the slot retryable when the archive is not ready yet. This is
    // common during the first frame after the native match-plan is created.
    if (prematch_gameplan_load_portrait(side, index, portrait_id))
      exhibition_gameplan_portrait_ids[side][index] = portrait_id;
  }
  for (uint32_t index = state->player_count;
       index < PREMATCH_GAMEPLAN_MAX_PLAYERS; index++)
    exhibition_gameplan_portrait_ids[side][index] = 0;
}

static void exhibition_gameplan_reset(void) {
  live_gameplan_cancel_portraits();
  live_gameplan_window = NULL;
  __atomic_store_n(&exhibition_gameplan_custom_active, 0,
                   __ATOMIC_RELEASE);
  for (uint32_t side = 0; side < 2; side++) {
    prematch_gameplan_clear_portrait_pending(side);
    exhibition_gameplan_portrait_retry_tick[side] = 0;
    __atomic_store_n(&exhibition_gameplan_custom_action[side], 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_gameplan_raw_buttons[side], 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_gameplan_raw_axis_x[side], 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_gameplan_raw_axis_y[side], 0,
                     __ATOMIC_RELEASE);
    prematch_gameplan_reset_side(&exhibition_gameplan_sides[side]);
  }
}

static void *prematch_gameplan_resolve_squad(uint32_t side) {
  if (side > 1 || !exhibition_tmpdb_manager_get_instance ||
      !exhibition_squad_edit_get_squad_data)
    return NULL;
  void *manager = exhibition_tmpdb_manager_get_instance();
  void *tmpdb_data = NULL;
  if (manager)
    memcpy(&tmpdb_data, (unsigned char *)manager + 72,
           sizeof(tmpdb_data));
  if (!tmpdb_data)
    return NULL;
  return exhibition_squad_edit_get_squad_data(
      (unsigned char *)tmpdb_data + 0x18360, side);
}

static PrematchGameplanPlayer *prematch_gameplan_nth_player(
    PrematchGameplanSide *state, uint32_t starting, uint32_t wanted) {
  if (!state)
    return NULL;
  uint32_t seen = 0;
  for (uint32_t index = 0; index < state->player_count; index++) {
    PrematchGameplanPlayer *player = &state->players[index];
    if ((uint32_t)player->starting != starting)
      continue;
    if (seen++ == wanted)
      return player;
  }
  return NULL;
}

static const PrematchGameplanPlayer *prematch_gameplan_nth_player_const(
    const PrematchGameplanSide *state, uint32_t starting, uint32_t wanted) {
  return prematch_gameplan_nth_player((PrematchGameplanSide *)state,
                                      starting, wanted);
}

static void prematch_gameplan_sort_players(PrematchGameplanSide *state) {
  for (uint32_t index = 1; index < state->player_count; index++) {
    PrematchGameplanPlayer value = state->players[index];
    uint32_t target = index;
    while (target) {
      const PrematchGameplanPlayer *previous = &state->players[target - 1];
      const int value_first = value.starting != previous->starting
                                  ? value.starting > previous->starting
                                  : value.order_no < previous->order_no;
      if (!value_first)
        break;
      state->players[target] = *previous;
      target--;
    }
    state->players[target] = value;
  }
}

static uint32_t prematch_gameplan_layout_lane(uint32_t role) {
  if (role == 0)
    return 0; // GK
  if (role <= 3)
    return 1; // back line
  if (role == 4)
    return 2; // holding midfield
  if (role <= 7)
    return 3; // central/wide midfield
  if (role == 8)
    return 4; // attacking midfield
  if (role <= 12)
    return 5; // front line
  return 6;
}

static void prematch_gameplan_stabilize_pitch_layout(
    PrematchGameplanSide *state) {
  if (!state || !state->field_count)
    return;
  uint32_t known = 0;
  for (uint32_t index = 0; index < state->field_count; index++) {
    const PrematchGameplanPlayer *player =
        prematch_gameplan_nth_player_const(state, 1, index);
    if (player && player->role <= 12)
      known++;
  }
  if (known * 2u < state->field_count)
    return;

  static const uint8_t lane_y[6] = {250, 202, 154, 108, 60, 12};
  for (uint32_t lane = 0; lane < 6; lane++) {
    PrematchGameplanPlayer *players[PREMATCH_GAMEPLAN_MAX_PLAYERS];
    uint32_t count = 0;
    for (uint32_t index = 0; index < state->field_count; index++) {
      PrematchGameplanPlayer *player =
          prematch_gameplan_nth_player(state, 1, index);
      if (player && prematch_gameplan_layout_lane(player->role) == lane)
        players[count++] = player;
    }
    for (uint32_t index = 1; index < count; index++) {
      PrematchGameplanPlayer *value = players[index];
      uint32_t target = index;
      while (target &&
             (players[target - 1]->pitch_x > value->pitch_x ||
              (players[target - 1]->pitch_x == value->pitch_x &&
               players[target - 1]->order_no > value->order_no))) {
        players[target] = players[target - 1];
        target--;
      }
      players[target] = value;
    }
    for (uint32_t index = 0; index < count; index++) {
      players[index]->pitch_x =
          count == 1 ? 128u : (uint8_t)(8u + (239u * index) / (count - 1u));
      players[index]->pitch_y = lane_y[lane];
    }
  }
}

static uint32_t prematch_gameplan_team_spirit(const void *squad_data,
                                               uint32_t tactics) {
  if (!squad_data || !match_squad_data_calc_chemistry)
    return 0;
  float chemistry = match_squad_data_calc_chemistry(squad_data, &tactics);
  if (!(chemistry >= 0.0f))
    return 0;
  if (chemistry > 99.0f)
    chemistry = 99.0f;
  return (uint32_t)(chemistry + 0.5f);
}

static void prematch_gameplan_build_formation_label(
    PrematchGameplanSide *state) {
  uint32_t defenders = 0;
  uint32_t midfielders = 0;
  uint32_t forwards = 0;
  for (uint32_t index = 0; index < state->field_count; index++) {
    const PrematchGameplanPlayer *player =
        prematch_gameplan_nth_player_const(state, 1, index);
    if (!player || player->role == 0)
      continue;
    if (player->role <= 3)
      defenders++;
    else if (player->role <= 8)
      midfielders++;
    else if (player->role <= 12)
      forwards++;
  }
  if (defenders + midfielders + forwards)
    snprintf(state->formation_label, sizeof(state->formation_label),
             "%s%u-%u-%u", state->custom_shape[state->tactics & 1u] ? "CUSTOM " : "",
             defenders, midfielders, forwards);
  else
    strcpy(state->formation_label, "--");
}

static void prematch_gameplan_detect_preset(PrematchGameplanSide *state) {
  state->formation_preset = PREMATCH_FORMATION_PRESET_COUNT;
  if (state->custom_shape[state->tactics & 1u]) return;
  if (state->field_count != 11)
    return;
  for (uint32_t preset = 0; preset < PREMATCH_FORMATION_PRESET_COUNT;
       preset++) {
    const PrematchFormationPreset *shape = &prematch_formation_presets[preset];
    uint32_t used = 0;
    for (uint32_t slot = 0; slot < 11; slot++) {
      const uint8_t x = (uint8_t)((shape->x[slot] * 255u + 52u) / 105u);
      const uint8_t y = (uint8_t)(255u - (shape->y[slot] * 255u + 24u) / 48u);
      for (uint32_t index = 0; index < 11; index++) {
        const PrematchGameplanPlayer *player =
            prematch_gameplan_nth_player_const(state, 1, index);
        if (!(used & (1u << index)) && player &&
            player->role == shape->role[slot] &&
            player->pitch_x == x && player->pitch_y == y) {
          used |= 1u << index;
          break;
        }
      }
    }
    if (used == 0x7ffu) {
      state->formation_preset = preset;
      snprintf(state->formation_label, sizeof(state->formation_label),
               "%s", shape->label);
      return;
    }
  }
}

static void live_gameplan_lock_substitutions(uint32_t side, int commit) {
  if (side > 1 || !live_squad_reservation_info) return;
  void *squad = exhibition_gameplan_sides[side].squad_data;
  if (!squad) return;
  for (uint32_t i = 0; i < 6; ++i) {
    const uint8_t *info = live_squad_reservation_info(squad, i);
    if (info && info[0] < PREMATCH_GAMEPLAN_MAX_PLAYERS &&
        info[1] < PREMATCH_GAMEPLAN_MAX_PLAYERS && (commit || info[3]))
      live_substitution_locked[side] |= 1ULL << info[1];
  }
}

static int live_gameplan_change_substitution(uint32_t side, uint32_t field,
                                            uint32_t bench) {
  if (side > 1 || field >= PREMATCH_GAMEPLAN_MAX_PLAYERS ||
      bench >= PREMATCH_GAMEPLAN_MAX_PLAYERS ||
      (live_substitution_locked[side] & (1ULL << bench))) return 0;
  void *squad = exhibition_gameplan_sides[side].squad_data;
  if (!squad || !live_squad_can_reserve || !live_squad_reserve) return 0;
  // The displayed starter may still be a native bench member. Cancel its
  // pending pair before validating the replacement against native eligibility.
  uint32_t slot = 6, original_out = field, previous_in = field;
  if (live_squad_reservation_info && live_squad_cancel_reservation) {
    for (uint32_t i = 0; i < 6; ++i) {
      const uint8_t *info = live_squad_reservation_info(squad, i);
      if (info && !info[3] && info[0] == field &&
          info[1] < PREMATCH_GAMEPLAN_MAX_PLAYERS) {
        if (live_substitution_locked[side] & (1ULL << info[1])) return 0;
        slot = i; original_out = info[1]; previous_in = info[0];
        break;
      }
    }
  }
  if (slot < 6) {
    live_squad_cancel_reservation(squad, slot);
    if (bench == original_out) return 1; // undo, including at the substitution limit
  }
  const int allowed = live_squad_can_reserve(squad, original_out, bench);
  const int reserved = allowed && live_squad_reserve(squad, original_out, bench);
  if (!reserved && slot < 6) {
    // A rejected edit must leave the user's previous pending choice intact.
    const int restored = live_squad_reserve(squad, original_out, previous_in);
    debugPrintf("pause-v20: restore pending side=%u restored=%d\n", side, restored);
  }
  debugPrintf("pause-v20: pending side=%u field=%u out=%u in=%u accepted=%d\n",
      side, field, original_out, bench, reserved);
  return reserved;
}

static void live_gameplan_project_reservations(PrematchGameplanSide *state) {
  if (!state || !state->squad_data || !live_squad_reserved_member) return;
  uint64_t projected = 0;
  for (uint32_t i = 0; i < state->player_count; ++i) {
    if (projected & (1ULL << i)) continue;
    PrematchGameplanPlayer *a = &state->players[i];
    const uint32_t other = live_squad_reserved_member(state->squad_data, a->member_id);
    if (other >= PREMATCH_GAMEPLAN_MAX_PLAYERS || other == a->member_id) continue;
    for (uint32_t j = i + 1; j < state->player_count; ++j) {
      PrematchGameplanPlayer *b = &state->players[j];
      if (b->member_id != other || a->starting == b->starting || (projected & (1ULL << j))) continue;
      // Project native pending changes onto the custom pitch/bench. This is
      // presentation only: do not ReplaceSquadPlayer and bypass substitution
      // limits, or mutate the live native order before a stoppage/resume.
      const uint32_t order = a->order_no;
      const uint8_t starting = a->starting, role = a->role, x = a->pitch_x, y = a->pitch_y;
      a->order_no = b->order_no; a->starting = b->starting;
      a->role = b->role; a->pitch_x = b->pitch_x; a->pitch_y = b->pitch_y;
      b->order_no = order; b->starting = starting;
      b->role = role; b->pitch_x = x; b->pitch_y = y;
      projected |= (1ULL << i) | (1ULL << j);
      break;
    }
  }
}

static void prematch_gameplan_refresh_side(uint32_t side) {
  if (side > 1)
    return;
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  state->player_count = 0;
  state->field_count = 0;
  state->bench_count = 0;
  state->squad_data = prematch_gameplan_resolve_squad(side);
  void *squad_data = state->squad_data;
  if (!squad_data || !exhibition_squad_data_get_player_count ||
      !exhibition_squad_data_get_player_by_index)
    return;

  state->tactics = match_squad_data_get_tactics
                       ? match_squad_data_get_tactics(squad_data) & 1u
                       : 0;
  TmpdbFormationValue formation = {0};
  const int have_formation = match_squad_data_get_formation != NULL;
  if (have_formation && !state->default_formation_valid) {
    for (uint32_t tactic = 0; tactic < 2; tactic++)
      state->default_formation[tactic] = match_squad_data_get_formation(squad_data, tactic);
    state->default_formation_valid = 1;
  }
  if (have_formation)
    formation = match_squad_data_get_formation(squad_data, state->tactics);
  if (match_squad_data_get_settings)
    state->settings = match_squad_data_get_settings(squad_data);
  else {
    memset(&state->settings, 0xff, sizeof(state->settings));
    state->settings.bytes[50] = 0;
    state->settings.bytes[51] = 0;
  }
  state->auto_substitute = state->settings.bytes[50] != 0;
  state->auto_offside = state->settings.bytes[51] != 0;

  uint32_t count = exhibition_squad_data_get_player_count(squad_data);
  uint32_t native_position_count = 0;
  if (count > PREMATCH_GAMEPLAN_MAX_PLAYERS)
    count = PREMATCH_GAMEPLAN_MAX_PLAYERS;
  for (uint32_t index = 0; index < count; index++) {
    void *squad_player =
        exhibition_squad_data_get_player_by_index(squad_data, &index);
    if (!squad_player)
      continue;
    PrematchGameplanPlayer *entry =
        &state->players[state->player_count];
    memset(entry, 0, sizeof(*entry));
    memcpy(entry->player_id, squad_player, sizeof(entry->player_id));
    entry->order_no = match_squad_data_get_order_no
                          ? match_squad_data_get_order_no(squad_data,
                                                          entry->player_id)
                          : index;
    entry->member_id = match_squad_data_get_member_id
                           ? match_squad_data_get_member_id(squad_data,
                                                            entry->player_id)
                           : index;
    entry->starting = match_squad_data_is_starting
                          ? match_squad_data_is_starting(
                                squad_data, entry->player_id) != 0
                          : index < 11;
    void *player = match_squad_data_get_tmpdb_player
                       ? match_squad_data_get_tmpdb_player(
                             squad_data, entry->player_id)
                       : NULL;
    const char *name = player && match_tmpdb_player_get_name
                           ? match_tmpdb_player_get_name(player)
                           : NULL;
    // Do not override the native NORMAL/INCREASED choice unconditionally.
    // A live home player may carry its populated identity only in INCREASED.
    if ((!name || !name[0]) && live_squad_player_get_player && match_tmpdb_player_get_name) {
      for (uint32_t parameter = 0; parameter < 2; ++parameter) {
        void *candidate = live_squad_player_get_player(squad_player, parameter);
        const char *candidate_name = candidate ? match_tmpdb_player_get_name(candidate) : NULL;
        if (candidate_name && candidate_name[0]) {
          player = candidate;
          name = candidate_name;
          break;
        }
      }
    }
    if ((live_gameplan_open_requested || live_gameplan_window) && index < 2)
      debugPrintf("pause-v14: side=%u index=%u member=%u player=%p name=%s\n",
          side, index, entry->member_id, player, name && name[0] ? name : "<missing>");
    if (name && name[0]) {
      strncpy(entry->name, name, sizeof(entry->name) - 1);
      entry->name[sizeof(entry->name) - 1] = '\0';
    } else {
      snprintf(entry->name, sizeof(entry->name), "PLAYER %u", index + 1);
    }

    static const uint8_t fallback_pitch_x[11] = {
        128, 32, 96, 160, 224, 48, 128, 208, 48, 128, 208,
    };
    static const uint8_t fallback_pitch_y[11] = {
        238, 190, 190, 190, 190, 125, 125, 125, 55, 55, 55,
    };
    if (entry->starting && entry->order_no < 11) {
      entry->pitch_x = fallback_pitch_x[entry->order_no];
      entry->pitch_y = fallback_pitch_y[entry->order_no];
    }

    uint32_t role = 13;
    if (match_squad_data_get_player_role_position)
      role = match_squad_data_get_player_role_position(
          squad_data, entry->member_id, entry->player_id, &state->tactics);
    if (entry->starting && entry->order_no < 11 && have_formation) {
      if (match_formation_get_role)
        role = match_formation_get_role(&formation, entry->order_no, 0);
      if (match_formation_get_position) {
        const uint8_t *position = match_formation_get_position(
            &formation, entry->order_no, 0);
        if (position) {
          const uint32_t raw_y = position[0] > 48 ? 48 : position[0];
          const uint32_t raw_x = position[1] > 105 ? 105 : position[1];
          entry->pitch_x = (uint8_t)((raw_x * 255u + 52u) / 105u);
          entry->pitch_y =
              (uint8_t)(255u - (raw_y * 255u + 24u) / 48u);
          native_position_count++;
        }
      }
    }
    if (role > 12)
      role = 13;
    entry->role = (uint8_t)role;
    /* Native PlayerDataInfo::GetCondition reads the low three bits of the
     * tmpdb Player byte at +247. NodeRectIconCondition maps 4..0 to the
     * five up/right/down arrows; unexpected values stay neutral. */
    entry->condition = player ?
        ((const uint8_t *)player)[247] & 7u : 2u;
    if (entry->condition > 4u) entry->condition = 2u;
    if (player && exhibition_get_player_overall) {
      uint32_t overall_position = role <= 12 ? role : 13;
      entry->overall =
          exhibition_player_overall(player, &overall_position, 2);
    }
    entry->portrait_id = prematch_gameplan_portrait_id(player,
                                                       entry->player_id);
    if (player && match_tmpdb_player_get_data) {
      uint32_t preferred_foot = 0;
      uint32_t shot_power = 0;
      // PlayerBase::GetData(42) is the native preferred-foot field. Ability
      // 12 maps to the native kick_power data label (36).
      match_tmpdb_player_get_data(player, 42u, &preferred_foot);
      match_tmpdb_player_get_data(player, 36u, &shot_power);
      entry->preferred_foot = preferred_foot ? 1u : 0u;
      entry->shot_power = shot_power;
    }
    if (entry->starting)
      state->field_count++;
    else
      state->bench_count++;
    state->player_count++;
  }

  if (!state->field_count && state->player_count) {
    state->field_count = state->player_count < 11
                             ? state->player_count
                             : 11;
    state->bench_count = state->player_count - state->field_count;
    for (uint32_t index = 0; index < state->player_count; index++)
      state->players[index].starting = index < state->field_count;
  }
  if (live_gameplan_window || live_gameplan_open_requested) {
    live_gameplan_lock_substitutions(side, 0);
    live_gameplan_project_reservations(state);
  }
  prematch_gameplan_sort_players(state);
  // Preserve the native Attacking/Defensive coordinates whenever the team
  // supplies a usable formation. The old unconditional lane pass flattened
  // both tactics into the same visual shape.
  if (native_position_count * 2u < state->field_count)
    prematch_gameplan_stabilize_pitch_layout(state);
  if (state->field_focus >= state->field_count)
    state->field_focus = 0;
  if (state->bench_focus >= state->bench_count)
    state->bench_focus = 0;
  if (state->selected_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD &&
      state->selected_index >= state->field_count)
    state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
  if (state->selected_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
      state->selected_index >= state->bench_count)
    state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
  if (state->selected_area == PREMATCH_GAMEPLAN_NO_SELECTION)
    state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;

  state->team_power = match_squad_data_get_team_power
                          ? match_squad_data_get_team_power(squad_data)
                          : 0;
  state->team_spirit =
      prematch_gameplan_team_spirit(squad_data, state->tactics);
  prematch_gameplan_build_formation_label(state);
  prematch_gameplan_detect_preset(state);
  prematch_gameplan_load_portraits(side);
}

static uint32_t prematch_gameplan_position_member(
    const PrematchGameplanSide *state, uint32_t row) {
  if (!state || row >= PES_PREMATCH_GAMEPLAN_POSITION_COUNT)
    return 0xffu;
  return fnx_gameplan_role_member(state->settings.bytes, row);
}

static const PrematchGameplanPlayer *prematch_gameplan_find_member(
    const PrematchGameplanSide *state, uint32_t member_id) {
  if (!state || member_id == 0xffu)
    return NULL;
  for (uint32_t index = 0; index < state->player_count; index++) {
    if (state->players[index].member_id == member_id)
      return &state->players[index];
  }
  return NULL;
}

static uint32_t prematch_gameplan_picker_count(
    const PrematchGameplanSide *state) {
  if (!state)
    return 0;
  if (state->position_focus < 6)
    return state->field_count;
  uint32_t count = 1;
  for (uint32_t index = 0; index < state->field_count; index++) {
    const PrematchGameplanPlayer *player =
        prematch_gameplan_nth_player_const(state, 1, index);
    if (player && player->role != 0)
      count++;
  }
  return count;
}

static const PrematchGameplanPlayer *prematch_gameplan_picker_player(
    const PrematchGameplanSide *state, uint32_t picker_index) {
  if (!state)
    return NULL;
  if (state->position_focus < 6)
    return prematch_gameplan_nth_player_const(state, 1, picker_index);
  if (!picker_index)
    return NULL;
  uint32_t seen = 1;
  for (uint32_t index = 0; index < state->field_count; index++) {
    const PrematchGameplanPlayer *player =
        prematch_gameplan_nth_player_const(state, 1, index);
    if (!player || player->role == 0)
      continue;
    if (seen++ == picker_index)
      return player;
  }
  return NULL;
}

static void prematch_gameplan_open_position_picker(
    PrematchGameplanSide *state) {
  if (!state)
    return;
  state->position_picker_open = 1;
  state->position_picker_focus = 0;
  const uint32_t assigned = prematch_gameplan_position_member(
      state, state->position_focus);
  const uint32_t count = prematch_gameplan_picker_count(state);
  for (uint32_t index = 0; index < count; index++) {
    const PrematchGameplanPlayer *player =
        prematch_gameplan_picker_player(state, index);
    const uint32_t member_id = player ? player->member_id : 0xffu;
    if (member_id == assigned) {
      state->position_picker_focus = index;
      break;
    }
  }
}

static int prematch_gameplan_snapshot(uint32_t side, GameplanPreset *out);
static int prematch_gameplan_save_preset(uint32_t side, uint32_t slot);
static void prematch_gameplan_save_and_refresh(uint32_t side) {
  if (side > 1)
    return;
  exhibition_save_matchplan_sides(1u << side);
  prematch_gameplan_refresh_side(side);
  if (native_office_plan_editor() && !live_gameplan_window)
    prematch_gameplan_save_preset(side, ML_CURRENT_PLAN_SLOT);
}

// A failed validation must not leave a UI-only substitution behind. SquadData
// has owning vectors, so use its native deep-copy lifecycle for rollback.
static int master_league_office_lineup_valid(uint32_t side,void *squad) {
  if(side!=0u || !ml_frontend_plan_editor() || !squad || live_gameplan_window ||
      !exhibition_common_get_crypt_key || !exhibition_squad_data_get_player_count ||
      !exhibition_squad_data_get_player_by_index || !match_squad_data_get_member_id ||
      !match_squad_data_get_order_no)return 0;
  const MasterLeague *career=ml_frontend_career();
  uint32_t native[40],count=0u;uint8_t shirts[40];
  if(!career || !ml_frontend_roster(career->settings.club,native,shirts,&count) ||
      count<18u || count>40u || exhibition_squad_data_get_player_count(squad)!=count)return 0;
  uint64_t seen=0u;uint32_t orders=0u,members=0u;
  const uint32_t crypt=exhibition_common_get_crypt_key();
  for(uint32_t i=0;i<count;i++) {
    const void *key=exhibition_squad_data_get_player_by_index(squad,&i);
    if(!key)return 0;
    uint32_t id=0u;memcpy(&id,(const unsigned char *)key+4u,4u);id^=crypt;
    uint32_t at=0u;while(at<count && native[at]!=id)at++;
    if(at==count || (seen&(1ULL<<at)))return 0;
    seen|=1ULL<<at;
    const uint32_t order=match_squad_data_get_order_no(squad,key),member=match_squad_data_get_member_id(squad,key);
    if(order==0xffu && member==0xffu)continue;
    if(order>=18u || member>=18u || (orders&(1u<<order)) || (members&(1u<<member)))return 0;
    orders|=1u<<order;members|=1u<<member;
  }
  return seen==((1ULL<<count)-1u) && orders==0x3ffffu && members==0x3ffffu;
}
static int prematch_gameplan_replace_player(
    uint32_t side, void *squad_data, const void *field_player_id,
    const void *bench_player_id) {
  if (side > 1u || live_gameplan_window || !squad_data ||
      !field_player_id || !bench_player_id ||
      !match_squad_data_get_order_no || !match_squad_data_get_member_id ||
      !match_swap_member_info_construct || !match_replace_squad_player ||
      !match_squad_data_copy_construct || !match_squad_data_copy_assign ||
      !match_squad_data_destruct) {
    debugPrintf("ml-v5-diag: substitute rejected before native replacement side=%u live=%u squad=%p\n",side,live_gameplan_window!=NULL,squad_data);
    return exhibition_prematch_commit_refused("swap-bindings", side,
        UINT32_MAX, live_gameplan_window != NULL, 0u);
  }
  const uint32_t field_order = match_squad_data_get_order_no(squad_data, field_player_id);
  const uint32_t bench_order = match_squad_data_get_order_no(squad_data, bench_player_id);
  const uint32_t field_member = match_squad_data_get_member_id(squad_data, field_player_id);
  const uint32_t bench_member = match_squad_data_get_member_id(squad_data, bench_player_id);
  if (field_order >= 18u || field_member >= 18u ||
      !((bench_order < 18u && bench_member < 18u) ||
        (bench_order == 0xffu && bench_member == 0xffu)) ||
      field_order == bench_order || field_member == bench_member) {
    debugPrintf("ml-v5-diag: substitute invalid registration side=%u field=%u/%u bench=%u/%u\n",side,field_order,field_member,bench_order,bench_member);
    return exhibition_prematch_commit_refused("swap-registration", side,
        field_member, bench_order, bench_member);
  }
  debugPrintf("ml-v5-diag: substitute native begin side=%u field=%u/%u bench=%u/%u\n",side,field_order,field_member,bench_order,bench_member);
  _Alignas(8) unsigned char before[EXHIBITION_PRE_STRATEGY_SQUAD_SNAPSHOT_BYTES] = {0};
  _Alignas(8) unsigned char field_info[24] = {0}, bench_info[24] = {0};
  match_squad_data_copy_construct(before, squad_data);
  match_swap_member_info_construct(field_info, field_order, field_member, field_player_id);
  match_swap_member_info_construct(bench_info, bench_order, bench_member, bench_player_id);
  match_replace_squad_player(squad_data, field_info, bench_info);
#ifdef DEBUG_LOG
  debugPrintf("ml-v5-diag: substitute native returned side=%u new-orders=%u/%u; checking lineup\n",side,
      match_squad_data_get_order_no(squad_data,field_player_id),match_squad_data_get_order_no(squad_data,bench_player_id));
#endif
  const int committed =
      match_squad_data_get_order_no(squad_data, field_player_id) == bench_order &&
      match_squad_data_get_order_no(squad_data, bench_player_id) == field_order &&
      (manager_dummy_plan_editor() ? manager_league_office_lineup_valid(side,squad_data)
       : ml_frontend_plan_editor() ? master_league_office_lineup_valid(side,squad_data)
                                 : exhibition_sync_prematch_lineup(side, squad_data));
  if (!committed) {
    if (match_squad_data_get_order_no(squad_data, field_player_id) != bench_order ||
        match_squad_data_get_order_no(squad_data, bench_player_id) != field_order)
      exhibition_prematch_commit_refused("native-replace", side, field_member,
          match_squad_data_get_order_no(squad_data, bench_player_id), field_order);
    match_squad_data_copy_assign(squad_data, before);
    debugPrintf("prematch-lineup-v3: replacement rolled back side=%u "
                "field=%u/%u bench=%u/%u\n", side, field_order, field_member,
                bench_order, bench_member);
  }
  match_squad_data_destruct(before);
  debugPrintf("ml-v5-diag: substitute complete side=%u committed=%u\n",side,committed);
  return committed;
}

static void prematch_gameplan_store_formation(void *squad, uint32_t tactics,
                                             const TmpdbFormationValue *formation) {
  if (!squad || tactics > 1 || !match_squad_data_set_formation ||
      !match_formation_copy_assign)
    return;
  // Audited SquadData::GetFormation reads +0x1cc with 0x90 tactics stride.
  // SetFormation only updates roles. Copy the owning Formation as well so
  // refresh and SaveSquadData retain coordinates, isolated per side/tactics.
  match_formation_copy_assign((unsigned char *)squad + 0x1cc + tactics * 0x90,
                              formation);
  match_squad_data_set_formation(squad, tactics, formation);
}

// Native longitudinal coordinate: own goal 0, opponent goal 48; width 0..105.
// Midfield includes the standard AMF preset at 34. Central attack allows only SS/CF.
static uint32_t prematch_gameplan_zone_role(uint32_t current,uint32_t x,uint32_t y,uint32_t cycle){
  return fnx_gameplan_zone_role(current,x,y,cycle);
}

static void prematch_gameplan_reset_default(uint32_t side) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (!state->default_formation_valid || !state->squad_data ||
      !match_formation_get_role || !match_squad_data_set_player_role_position ||
      !match_formation_copy_assign || !match_squad_data_set_formation) return;
  const TmpdbFormationValue *formation = &state->default_formation[state->tactics & 1u];
  prematch_gameplan_store_formation(state->squad_data, state->tactics, formation);
  for (uint32_t i = 0; i < state->field_count; i++) {
    const PrematchGameplanPlayer *player = prematch_gameplan_nth_player_const(state, 1, i);
    if (player && player->order_no < 11)
      match_squad_data_set_player_role_position(state->squad_data,
          match_formation_get_role(formation, player->order_no, 0), player->member_id, &state->tactics);
  }
  state->custom_shape[state->tactics & 1u] = 0;
  state->selected_area = state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
  prematch_gameplan_save_and_refresh(side);
}

static void prematch_gameplan_cycle_role(uint32_t side) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (state->substitute_area != PES_PREMATCH_GAMEPLAN_AREA_FIELD ||
      state->position_dragging || !state->squad_data ||
      !match_squad_data_get_formation || !match_squad_data_set_formation ||
      !match_formation_set_role || !match_squad_data_set_player_role_position)
    return;
  PrematchGameplanPlayer *player =
      prematch_gameplan_nth_player(state, 1, state->field_focus);
  if (!player || player->order_no >= 11 || player->role == 0)
    return;
  const uint32_t role = prematch_gameplan_zone_role(player->role,
      (player->pitch_x * 105u + 127u) / 255u,
      ((255u - player->pitch_y) * 48u + 127u) / 255u, 1);
  if (role == player->role) return;
  TmpdbFormationValue formation =
      match_squad_data_get_formation(state->squad_data, state->tactics);
  match_formation_set_role(&formation, player->order_no, role, 0);
  prematch_gameplan_store_formation(state->squad_data, state->tactics, &formation);
  match_squad_data_set_player_role_position(
      state->squad_data, role, player->member_id, &state->tactics);
  state->custom_shape[state->tactics & 1u] = 1;
  prematch_gameplan_save_and_refresh(side);
}

static void prematch_gameplan_apply_preset(uint32_t side) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (!state->squad_data || state->field_count != 11 ||
      state->formation_preset >= PREMATCH_FORMATION_PRESET_COUNT ||
      !match_squad_data_get_formation || !match_squad_data_set_formation ||
      !match_formation_set_position || !match_formation_set_role ||
      !match_squad_data_set_player_role_position)
    return;
  const PrematchFormationPreset *preset =
      &prematch_formation_presets[state->formation_preset];
  TmpdbFormationValue formation =
      match_squad_data_get_formation(state->squad_data, state->tactics);
  uint32_t assigned[11];
  uint32_t used = 0;
  // Prefer each player's current role, then its line and nearby position.
  // Squad order is not a role index (teams use different native slot orders).
  for (uint32_t slot = 0; slot < 11; slot++) {
    uint32_t best = PREMATCH_GAMEPLAN_NO_SELECTION;
    uint32_t best_score = UINT32_MAX;
    for (uint32_t index = 0; index < 11; index++) {
      const PrematchGameplanPlayer *player =
          prematch_gameplan_nth_player_const(state, 1, index);
      if (!player || player->order_no >= 11 || (used & (1u << index)))
        continue;
      const int dx = (int)player->pitch_x -
                     (int)((preset->x[slot] * 255u + 52u) / 105u);
      const int dy = (int)player->pitch_y -
                     (int)(255u - (preset->y[slot] * 255u + 24u) / 48u);
      uint32_t score = (uint32_t)(dx * dx + dy * dy);
      if (player->role != preset->role[slot])
        score += 200000u;
      if (prematch_gameplan_layout_lane(player->role) !=
          prematch_gameplan_layout_lane(preset->role[slot]))
        score += 400000u;
      if ((player->role == 0) != (slot == 0))
        score += 1000000u;
      if (score < best_score) {
        best = index;
        best_score = score;
      }
    }
    if (best == PREMATCH_GAMEPLAN_NO_SELECTION)
      return;
    assigned[slot] = best;
    used |= 1u << best;
  }
  for (uint32_t slot = 0; slot < 11; slot++) {
    const PrematchGameplanPlayer *player =
        prematch_gameplan_nth_player_const(state, 1, assigned[slot]);
    const uint8_t position[2] = {preset->y[slot], preset->x[slot]};
    match_formation_set_position(&formation, player->order_no, position, 0);
    match_formation_set_role(&formation, player->order_no, preset->role[slot], 0);
  }
  prematch_gameplan_store_formation(state->squad_data, state->tactics, &formation);
  for (uint32_t slot = 0; slot < 11; slot++) {
    const PrematchGameplanPlayer *player =
        prematch_gameplan_nth_player_const(state, 1, assigned[slot]);
    match_squad_data_set_player_role_position(
        state->squad_data, preset->role[slot], player->member_id,
        &state->tactics);
  }
  state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
  state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
  state->custom_shape[state->tactics & 1u] = 0;
  prematch_gameplan_save_and_refresh(side);
}

static void prematch_gameplan_drag_field(uint32_t side, uint32_t buttons,
                                         int32_t axis_x, int32_t axis_y,
                                         uint64_t now) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (!state->squad_data || !match_squad_data_set_formation ||
      !match_squad_data_get_formation || !match_formation_get_position ||
      !match_formation_set_position || !match_formation_set_role ||
      !match_squad_data_set_player_role_position || !match_formation_copy_assign || !state->field_count)
    return;
  PrematchGameplanPlayer *player =
      prematch_gameplan_nth_player(state, 1, state->position_drag_index);
  if (!player || player->order_no >= 11)
    return;
  float dx = (float)axis_x / 32767.0f;
  float dy = (float)axis_y / 32767.0f;
  if (!axis_x)
    dx = ((buttons & PES_GAMEPLAN_BUTTON_RIGHT) != 0) -
         ((buttons & PES_GAMEPLAN_BUTTON_LEFT) != 0);
  if (!axis_y)
    dy = ((buttons & PES_GAMEPLAN_BUTTON_DOWN) != 0) -
         ((buttons & PES_GAMEPLAN_BUTTON_UP) != 0);
  fnx_gameplan_drag(&state->position_drag_x,&state->position_drag_y,player->role==0,dx,dy,
      armTicksToNs(now-state->position_drag_update_tick)/1000000ULL);
  state->position_drag_update_tick=now;
  // Invert and scale the overlay coordinates back into native Vector2C.
  const uint8_t position[2] = {
      (uint8_t)((255.0f - state->position_drag_y) * 48.0f / 255.0f + 0.5f),
      (uint8_t)(state->position_drag_x * 105.0f / 255.0f + 0.5f)};
  TmpdbFormationValue formation =
      match_squad_data_get_formation(state->squad_data, state->tactics);
  const uint8_t *previous =
      match_formation_get_position(&formation, player->order_no, 0);
  if (!previous || memcmp(position, previous, sizeof(position)) == 0)
    return;
  match_formation_set_position(&formation, player->order_no, position, 0);
  const uint32_t role = prematch_gameplan_zone_role(player->role, position[1], position[0], 0);
  match_formation_set_role(&formation, player->order_no, role, 0);
  prematch_gameplan_store_formation(state->squad_data, state->tactics,
                                 &formation);
  if (role != player->role)
    match_squad_data_set_player_role_position(state->squad_data, role, player->member_id, &state->tactics);
  player->role = (uint8_t)role;
  player->pitch_x = (uint8_t)((position[1] * 255u + 52u) / 105u);
  player->pitch_y = (uint8_t)(255u - (position[0] * 255u + 24u) / 48u);
  state->formation_preset = PREMATCH_FORMATION_PRESET_COUNT;
  state->custom_shape[state->tactics & 1u] = 1;
  prematch_gameplan_build_formation_label(state);
  state->position_drag_dirty = 1;
}

static void prematch_gameplan_finish_drag(uint32_t side) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  /* Bounded release evidence for device-only hold failures; never log per
   * frame or include player identity. Distinguish a tap from a held move. */
  static uint32_t live_drag_notes;
  if (live_gameplan_window && state->position_dragging > 0u &&
      state->position_dragging < 3u && live_drag_notes < 16u) {
    char note[192];
    ++live_drag_notes;
    snprintf(note, sizeof(note),
        "v126 side=%u gesture=%u moved=%u slot=%u hold_ms=%llu axes=%d,%d pitch=%u,%u",
        side, state->position_dragging, state->position_drag_dirty,
        state->position_drag_index,
        (unsigned long long)(armTicksToNs(armGetSystemTick() - state->position_drag_tick) / 1000000u),
        (int)__atomic_load_n(&exhibition_gameplan_raw_axis_x[side], __ATOMIC_ACQUIRE),
        (int)__atomic_load_n(&exhibition_gameplan_raw_axis_y[side], __ATOMIC_ACQUIRE),
        (unsigned)state->position_drag_x, (unsigned)state->position_drag_y);
    scene_runtime_note("gameplan drag", note);
  }
  state->position_dragging = 0;
  if (state->position_drag_dirty) {
    state->position_drag_dirty = 0;
    prematch_gameplan_save_and_refresh(side);
  }
}

static void prematch_gameplan_apply_position(uint32_t side) {
  if (side > 1)
    return;
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  const PrematchGameplanPlayer *player = prematch_gameplan_picker_player(
      state, state->position_picker_focus);
  const uint32_t member_id = player ? player->member_id : 0xffu;
  const uint32_t row = state->position_focus;
  if (row == 0 && player && match_squad_data_set_captain) {
    match_squad_data_set_captain(state->squad_data, member_id);
  } else if (row >= 1 && row <= 5 && player &&
             match_squad_data_set_piece_taker) {
    match_squad_data_set_piece_taker(state->squad_data,
                                     fnx_gameplan_taker_kind(row),
                                     member_id);
  } else if (row >= 6 && row <= 8 &&
             match_squad_data_set_attacker) {
    match_squad_data_set_attacker(state->squad_data, row - 6, member_id);
  } else {
    state->position_picker_open = 0;
    return;
  }
  state->position_picker_open = 0;
  prematch_gameplan_save_and_refresh(side);
}

static void prematch_gameplan_swap(uint32_t side) {
  if (side > 1)
    return;
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  uint32_t field_index = state->field_focus;
  uint32_t bench_index = state->bench_focus;
  if (state->selected_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD)
    field_index = state->selected_index;
  else if (state->selected_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH)
    bench_index = state->selected_index;
  PrematchGameplanPlayer *field =
      prematch_gameplan_nth_player(state, 1, field_index);
  PrematchGameplanPlayer *bench =
      prematch_gameplan_nth_player(state, 0, bench_index);
  if (!state->squad_data || !field || !bench ||
      !match_squad_data_get_order_no || !match_squad_data_get_member_id ||
      !match_swap_member_info_construct || !match_replace_squad_player)
    return;

  char field_name[sizeof(field->name)];
  char bench_name[sizeof(bench->name)];
  memcpy(field_name, field->name, sizeof(field_name));
  memcpy(bench_name, bench->name, sizeof(bench_name));
  char note[160];
  snprintf(note,sizeof(note),"v67 bench confirmation side=%u live=%u office=%u field-order=%u bench-order=%u",
      side,live_gameplan_window!=NULL,native_office_plan_editor()!=0,
      match_squad_data_get_order_no(state->squad_data,field->player_id),
      match_squad_data_get_order_no(state->squad_data,bench->player_id));
  scene_runtime_note("prematch",note);
  if (live_gameplan_window) {
    // Native in-match drag uses reservation, not immediate roster replacement.
    // CanReserved / SetMemberChangeReserved enforce the game's substitution rules.
    const uint32_t out = match_squad_data_get_member_id(state->squad_data, field->player_id);
    const uint32_t in = match_squad_data_get_member_id(state->squad_data, bench->player_id);
    const int reserved = live_gameplan_change_substitution(side, out, in);
    if (!reserved)
      return;
  } else {
    /* Training data-sync can overwrite raw Match after the hub has admitted
     * its selected SquadData. Kick Off already repairs this boundary, but a
     * bench edit validates the raw records earlier and otherwise rolls the
     * native replacement back. Rebuild/rebind BEFORE changing either key;
     * keep the edited SquadData and never reload the native editor here.
     * A career-office edit has no playable Match and keeps its own policy. */
    if (!native_office_plan_editor() && !exhibition_rebase_prepared_matchplan()) {
      scene_runtime_note("prematch", "v67 bench edit source rebuild refused; selection retained");
      return;
    }
    if (!prematch_gameplan_replace_player(side, state->squad_data,
                                          field->player_id, bench->player_id))
      return;
  }
  state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
  state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
  prematch_gameplan_save_and_refresh(side);
  scene_runtime_note("prematch","v67 bench edit accepted; native lineup refreshed");
  debugPrintf("native 2P Game Plan: side=%u swapped %s <-> %s\n",
              side, field_name, bench_name);
}

static void prematch_gameplan_swap_bench(uint32_t side, uint32_t first_index,
                                        uint32_t second_index) {
  /* A reserve outside the match eighteen has OrderNo/MemberId 0xff. Put
   * the registered bench member first, whichever direction the user chose,
   * so the existing native transaction can register the reserve in that slot.
   * Match registration is fixed after kickoff; never turn this into a live
   * replacement or admit an unregistered reserve through Pause. */
  if (side > 1u || first_index == second_index || live_gameplan_window)
    return;
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  PrematchGameplanPlayer *first =
      prematch_gameplan_nth_player(state, 0u, first_index);
  PrematchGameplanPlayer *second =
      prematch_gameplan_nth_player(state, 0u, second_index);
  if (!state->squad_data || !first || !second ||
      !match_squad_data_get_order_no || !match_squad_data_get_member_id)
    return;
  const uint32_t first_order = match_squad_data_get_order_no(state->squad_data, first->player_id);
  const uint32_t second_order = match_squad_data_get_order_no(state->squad_data, second->player_id);
  if (first_order < 11u || second_order < 11u)
    return;
  const uint32_t focus_order = second_order < 18u ? second_order : first_order;
  if (first_order >= 18u) {
    if (second_order >= 18u)
      return; // Two unregistered reserves do not have native bench slots.
    PrematchGameplanPlayer *temporary = first;
    first = second;
    second = temporary;
  }
  if (!native_office_plan_editor() && !exhibition_rebase_prepared_matchplan())
    return;
  if (!prematch_gameplan_replace_player(side, state->squad_data,
                                        first->player_id, second->player_id))
    return;
  state->selected_area = state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
  state->bench_focus = focus_order - 11u;
  prematch_gameplan_save_and_refresh(side);
}

static void prematch_gameplan_swap_field(uint32_t side, uint32_t first_index,
                                         uint32_t second_index) {
  if (side > 1 || first_index == second_index)
    return;
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  PrematchGameplanPlayer *first =
      prematch_gameplan_nth_player(state, 1, first_index);
  PrematchGameplanPlayer *second =
      prematch_gameplan_nth_player(state, 1, second_index);
  if (!state->squad_data || !first || !second ||
      first->order_no >= 11 || second->order_no >= 11 ||
      !match_squad_data_get_formation || !match_formation_get_position ||
      !match_formation_set_position || !match_squad_data_set_formation ||
      !match_formation_get_role || !match_formation_set_role ||
      !match_squad_data_set_player_role_position)
    return;
  TmpdbFormationValue formation =
      match_squad_data_get_formation(state->squad_data, state->tactics);
  const uint8_t *first_pos =
      match_formation_get_position(&formation, first->order_no, 0);
  const uint8_t *second_pos =
      match_formation_get_position(&formation, second->order_no, 0);
  if (!first_pos || !second_pos)
    return;
  uint16_t first_packed = 0;
  uint16_t second_packed = 0;
  memcpy(&first_packed, first_pos, sizeof(first_packed));
  memcpy(&second_packed, second_pos, sizeof(second_packed));
  match_formation_set_position(&formation, first->order_no, &second_packed, 0);
  match_formation_set_position(&formation, second->order_no, &first_packed, 0);
  if (match_formation_get_role) {
    const uint32_t first_role =
        match_formation_get_role(&formation, first->order_no, 0);
    const uint32_t second_role =
        match_formation_get_role(&formation, second->order_no, 0);
    if (match_formation_set_role) {
      match_formation_set_role(&formation, first->order_no, second_role, 0);
      match_formation_set_role(&formation, second->order_no, first_role, 0);
    }
    if (match_squad_data_set_player_role_position) {
      match_squad_data_set_player_role_position(
          state->squad_data, second_role, first->member_id,
          &state->tactics);
      match_squad_data_set_player_role_position(
          state->squad_data, first_role, second->member_id,
          &state->tactics);
    }
  }
  prematch_gameplan_store_formation(state->squad_data, state->tactics,
                                 &formation);
  state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
  state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
  prematch_gameplan_save_and_refresh(side);
}

static void prematch_gameplan_move_field(PrematchGameplanSide *state,
                                          uint32_t action) {
  if (!state || !state->field_count)
    return;
  const PrematchGameplanPlayer *current =
      prematch_gameplan_nth_player_const(state, 1, state->field_focus);
  if (!current)
    return;
  uint32_t best = PREMATCH_GAMEPLAN_NO_SELECTION;
  uint64_t best_score = UINT64_MAX;
  for (uint32_t index = 0; index < state->field_count; index++) {
    if (index == state->field_focus)
      continue;
    const PrematchGameplanPlayer *candidate =
        prematch_gameplan_nth_player_const(state, 1, index);
    if (!candidate)
      continue;
    const int dx = (int)candidate->pitch_x - (int)current->pitch_x;
    const int dy = (int)candidate->pitch_y - (int)current->pitch_y;
    int forward = 0;
    int lateral = 0;
    if (action == PES_PAUSE_INPUT_LEFT) {
      forward = -dx;
      lateral = dy;
    } else if (action == PES_PAUSE_INPUT_RIGHT) {
      forward = dx;
      lateral = dy;
    } else if (action == PES_PAUSE_INPUT_UP) {
      forward = -dy;
      lateral = dx;
    } else {
      forward = dy;
      lateral = dx;
    }
    // Keep a broad directional cone so sparse formations can cross lanes.
    if (forward <= 3)
      continue;
    const int abs_lateral = abs(lateral);
    if (abs_lateral > forward * 3)
      continue;
#if PES_EXPERIMENT_INTER_MIAMI
    // The imported EF10 formation has tightly packed central coordinates;
    // penalize lateral drift so LEFT from Messi reaches the aligned winger.
    const uint64_t lateral_weight = 4u;
#else
    const uint64_t lateral_weight = 1u;
#endif
    const uint64_t score = (uint64_t)forward * (uint64_t)forward +
                           lateral_weight * (uint64_t)abs_lateral *
                               (uint64_t)abs_lateral;
    if (score < best_score) {
      best_score = score;
      best = index;
    }
  }
  if (best != PREMATCH_GAMEPLAN_NO_SELECTION) {
    state->field_focus = best;
  } else if (action == PES_PAUSE_INPUT_RIGHT) {
    // The console page treats the pitch and substitution list as one
    // horizontal work area. The bench is drawn to the right of the pitch,
    // so only the right edge hands focus to that list.
    if (state->bench_count) {
      state->substitute_area = PES_PREMATCH_GAMEPLAN_AREA_BENCH;
      if (state->bench_focus >= state->bench_count)
        state->bench_focus = state->bench_count - 1;
      return;
    }
  }
}

static void prematch_gameplan_toggle_formation_setting(uint32_t side,
                                                        uint32_t row) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (!state->squad_data)
    return;
  if (row == 0 && match_squad_data_set_tactics) {
    state->tactics ^= 1u;
    match_squad_data_set_tactics(state->squad_data, state->tactics);
  } else if (row == 1 && match_squad_data_set_settings) {
    state->settings.bytes[51] = state->settings.bytes[51] ? 0 : 1;
    match_squad_data_set_settings(state->squad_data, &state->settings);
  } else if (row == 2 && match_squad_data_set_settings) {
    state->settings.bytes[50] = state->settings.bytes[50] ? 0 : 1;
    match_squad_data_set_settings(state->squad_data, &state->settings);
  } else {
    return;
  }
  prematch_gameplan_save_and_refresh(side);
}

static uint32_t prematch_gameplan_team_id(uint32_t side) {
  return __atomic_load_n(side ? &exhibition_away_team_id
                              : &exhibition_home_team_id, __ATOMIC_ACQUIRE);
}

static const char *prematch_gameplan_identity_scope(void) {
#if PES_PLAYER_MIGRATION_CANARY
  return (const char *)exhibition_player_migration_build_id;
#else
  return "0000000000000000";
#endif
}

static int prematch_gameplan_read_preset(uint32_t side, uint32_t slot,
                                        GameplanPreset *preset) {
  if (side > 1u || !preset) return 0;
  const uint32_t team = prematch_gameplan_team_id(side);
  uint32_t canonical = 1;
  if (manager_dummy_plan_editor()) {
    if (!manager_dummy_preset_read(team,slot,preset) ||
        !manager_league_native_plan_shape_valid(preset)) return 0;
  } else if (ml_frontend_match_active()) {
    if (!ml_frontend_preset_read(team, slot, preset)) return 0;
  } else if (!gameplan_preset_read_scoped(team, slot, preset,
               prematch_gameplan_identity_scope(), &canonical)) return 0;
  /* Legacy V1 IDs include session-specific bytes. Only the later exact roster
   * check may accept them; a new key must never be used to guess old IDs. */
  if (!canonical) return 1;
  if (!exhibition_common_get_crypt_key) return 0;
  const PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  const uint32_t key = exhibition_common_get_crypt_key();
  for (uint32_t i=0; i<preset->player_count; i++) {
    uint32_t wanted; memcpy(&wanted, preset->players[i].player_id, sizeof(wanted));
    int found=0;
    for (uint32_t j=0; j<state->player_count; j++) {
      uint32_t encoded; memcpy(&encoded, state->players[j].player_id+4, sizeof(encoded));
      if ((encoded ^ key) != wanted) continue;
      memcpy(preset->players[i].player_id, state->players[j].player_id, 16u);
      found=1; break;
    }
    if (!found) return 0;
  }
  return 1;
}

static void prematch_gameplan_refresh_preset_slots(uint32_t side) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  GameplanPreset preset;
  for (uint32_t slot = 0; slot < GAMEPLAN_PRESET_SLOTS; ++slot)
    state->preset_exists[slot] =
        manager_dummy_plan_editor()
        ? manager_dummy_preset_read(prematch_gameplan_team_id(side),slot,&preset) != 0
        : ml_frontend_match_active()
        ? ml_frontend_preset_read(prematch_gameplan_team_id(side), slot, &preset) != 0
        : gameplan_preset_slot_present(prematch_gameplan_team_id(side), slot);
}

static int prematch_gameplan_snapshot(uint32_t side, GameplanPreset *out) {
  if (side > 1u || !out) return 0;
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (live_gameplan_window || !state->squad_data ||
      !match_squad_data_get_formation || !match_squad_data_get_settings ||
      state->player_count < 11u || state->player_count > GAMEPLAN_PRESET_MAX_PLAYERS) return 0;
  GameplanPreset preset = {0};
  preset.team_id = prematch_gameplan_team_id(side);
  preset.player_count = state->player_count;
  preset.tactics = state->tactics & 1u;
  uint32_t reserve_order = state->player_count < 18u ? state->player_count : 18u;
  for (uint32_t i = 0; i < state->player_count; ++i) {
    memcpy(preset.players[i].player_id, state->players[i].player_id,
           sizeof(preset.players[i].player_id));
    // Native unregistered reserves all report 0xff; use distinct file-only
    // orders after the registered 18 without inventing native MemberIds.
    preset.players[i].order_no = (uint8_t)(state->players[i].order_no == 0xffu
        ? reserve_order++ : state->players[i].order_no);
  }
  for (uint32_t tactic = 0; tactic < 2u; ++tactic) {
    const TmpdbFormationValue formation = match_squad_data_get_formation(
        state->squad_data, tactic);
    memcpy(preset.formation[tactic], &formation, sizeof(formation));
  }
  const TmpdbMatchPlanSettingsValue settings =
      match_squad_data_get_settings(state->squad_data);
  memcpy(preset.settings, settings.bytes, sizeof(preset.settings));
  if (!manager_league_native_plan_snapshot_members(side,&preset)) return 0;
  *out = preset;
  return gameplan_preset_valid(out);
}

static int prematch_gameplan_save_preset(uint32_t side, uint32_t slot) {
  GameplanPreset preset;
  if (!prematch_gameplan_snapshot(side, &preset)) return 0;
  if (!exhibition_common_get_crypt_key) return 0;
  const uint32_t key = exhibition_common_get_crypt_key();
  for (uint32_t i=0; i<preset.player_count; i++) {
    uint32_t encoded; memcpy(&encoded, preset.players[i].player_id+4, sizeof(encoded));
    const uint32_t native_id = encoded ^ key;
    if (!native_id) return 0;
    memset(preset.players[i].player_id, 0, sizeof(preset.players[i].player_id));
    memcpy(preset.players[i].player_id, &native_id, sizeof(native_id));
  }
  if (manager_dummy_plan_editor()) {
    if (!manager_league_native_plan_shape_valid(&preset)) return 0;
    return slot == MANAGER_LEAGUE_CURRENT_PLAN_SLOT ? manager_dummy_store_current_plan(&preset)
        : manager_dummy_preset_write(preset.team_id,slot,&preset);
  }
  if (ml_frontend_match_active()) {
    return slot == ML_CURRENT_PLAN_SLOT ? ml_frontend_store_current_plan(&preset)
        : ml_frontend_preset_write(preset.team_id, slot, &preset);
  }
  return gameplan_preset_write_scoped(preset.team_id, slot, &preset,
                                     prematch_gameplan_identity_scope());
}

static int prematch_gameplan_restore(uint32_t side, const GameplanPreset *saved) {
  if (side > 1u) return 0;
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (live_gameplan_window || !state->squad_data ||
      !match_swap_member_info_construct || !match_replace_squad_player ||
      !match_squad_data_get_order_no || !match_squad_data_get_member_id ||
      !match_squad_data_set_formation || !match_formation_copy_assign ||
      !match_squad_data_set_settings || !match_squad_data_set_tactics ||
      !match_squad_data_copy_construct || !match_squad_data_copy_assign ||
      !match_squad_data_destruct)
    return 0;
  if (!saved || !gameplan_preset_valid(saved) ||
      saved->team_id != prematch_gameplan_team_id(side) ||
      saved->player_count != state->player_count) return 0;
  const GameplanPreset preset = *saved;
  /* Validate the entire roster before touching the native squad. A removed
   * or migrated player leaves the currently selected plan intact. */
  for (uint32_t i = 0; i < preset.player_count; ++i) {
    int found = 0;
    for (uint32_t j = 0; j < state->player_count; ++j)
      if (memcmp(preset.players[i].player_id, state->players[j].player_id,
                 sizeof(preset.players[i].player_id)) == 0) {
        found = 1;
        break;
      }
    if (!found) return 0;
  }
  /* Loading a saved lineup crosses the same late Training data-sync boundary
   * as a manual bench confirmation. Repair the selected Match before the
   * first replacement, retaining both edited squads. Office plans have no
   * playable Match, while live substitutions never enter this restore. */
  const int office = native_office_plan_editor();
  if (!office && !exhibition_rebase_prepared_matchplan()) return 0;
  _Alignas(8) unsigned char before[EXHIBITION_PRE_STRATEGY_SQUAD_SNAPSHOT_BYTES] = {0};
  match_squad_data_copy_construct(before, state->squad_data);
  const uint32_t registered = preset.player_count < 18u ? preset.player_count : 18u;
  for (uint32_t order = 0; order < registered; ++order) {
    const GameplanPresetPlayer *wanted = NULL;
    PrematchGameplanPlayer *current = NULL, *target = NULL;
    for (uint32_t i = 0; i < preset.player_count; ++i)
      if (preset.players[i].order_no == order) wanted = &preset.players[i];
    for (uint32_t i = 0; i < state->player_count; ++i) {
      PrematchGameplanPlayer *player = &state->players[i];
      if (player->order_no == order) current = player;
      if (wanted && memcmp(player->player_id, wanted->player_id,
                            sizeof(player->player_id)) == 0) target = player;
    }
    if (!wanted || !current || !target) goto restore_failed;
    if (current == target) continue;
    if (!prematch_gameplan_replace_player(
            side, state->squad_data, current->player_id, target->player_id)) {
      debugPrintf("native 2P Game Plan: preset order commit failed side=%u "
                  "order=%u target=%u\n", side, order, target->order_no);
      goto restore_failed;
    }
    prematch_gameplan_refresh_side(side);
  }
  for (uint32_t tactic = 0; tactic < 2u; ++tactic) {
    TmpdbFormationValue formation;
    memcpy(&formation, preset.formation[tactic], sizeof(formation));
    prematch_gameplan_store_formation(state->squad_data, tactic, &formation);
    if (match_formation_get_role &&
        match_squad_data_set_player_role_position)
      for (uint32_t i = 0; i < state->player_count; ++i)
        if (state->players[i].order_no < 11u)
          match_squad_data_set_player_role_position(state->squad_data,
              match_formation_get_role(&formation,
                  state->players[i].order_no, 0),
              state->players[i].member_id, &tactic);
  }
  TmpdbMatchPlanSettingsValue settings = {0};
  memcpy(settings.bytes, preset.settings, sizeof(preset.settings));
  if (!manager_league_native_plan_rekey_settings(side,&preset,&settings)) goto restore_failed;
  match_squad_data_set_settings(state->squad_data, &settings);
  match_squad_data_set_tactics(state->squad_data, preset.tactics);
  if (office) {
    prematch_gameplan_save_and_refresh(side);
  } else {
    if (!exhibition_save_matchplan_sides(1u << side)) goto restore_failed;
    prematch_gameplan_refresh_side(side);
  }
  match_squad_data_destruct(before);
  return 1;
restore_failed:
  /* A later replacement or settings failure must not leave a partially
   * loaded preset behind, including formations and native member bindings. */
  match_squad_data_copy_assign(state->squad_data, before);
  prematch_gameplan_refresh_side(side);
  if (!office && !exhibition_save_matchplan_sides(1u << side))
    scene_runtime_note("prematch", "v124 preset rollback publication refused");
  match_squad_data_destruct(before);
  return 0;
}

#include "manager_league_native_restore.inc"

static int prematch_gameplan_load_preset(uint32_t side, uint32_t slot) {
  GameplanPreset preset;
  return prematch_gameplan_read_preset(side, slot, &preset) &&
      (manager_dummy_plan_editor() ? manager_league_native_plan_restore(side,&preset)
                                   : prematch_gameplan_restore(side, &preset));
}

static int local_rematch_allowed(void) {
  return local_rematch_transition_abi_ok &&
      __atomic_load_n(&local_rematch_valid, __ATOMIC_ACQUIRE) &&
      !competition_frontend_cup_match_active() &&
      !competition_frontend_league_match_active() && !ml_frontend_match_active() &&
      !manager_dummy_plan_editor();
}

static void local_rematch_capture(void) {
  __atomic_store_n(&local_rematch_valid, 0, __ATOMIC_RELEASE);
  if (competition_frontend_cup_match_active() ||
      competition_frontend_league_match_active() || ml_frontend_match_active() ||
      manager_dummy_plan_editor() || !local_rematch_session || !pes_controller_native_pad_lab_active()) return;
  prematch_gameplan_refresh_side(0);
  prematch_gameplan_refresh_side(1);
  GameplanPreset plans[2];
  if (!prematch_gameplan_snapshot(0, &plans[0]) ||
      !prematch_gameplan_snapshot(1, &plans[1])) return;
  memcpy(local_rematch_plan, plans, sizeof(plans));
  local_rematch_two_player = pes_controller_native_pad_lab_two_player();
  __atomic_store_n(&local_rematch_valid, 1, __ATOMIC_RELEASE);
}

// A new pre-match session must not inherit the previous live editor's route,
// consumed substitution locks or pause heartbeat. This is not used by the
// in-match editor reset, which must retain its live reservations.
static void exhibition_gameplan_begin_prematch(void) {
  exhibition_gameplan_reset();
  result_exit_confirm_clear(&match_result_top_menu_confirm);
  live_gameplan_open_requested = 0;
  memset(live_substitution_locked, 0, sizeof(live_substitution_locked));
  __atomic_store_n(&match_gameplan_pause_route, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_seen_tick, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&match_gameplan_seen_tick, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&live_gameplan_returning_to_pause, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE, __ATOMIC_RELEASE);
}

static int exhibition_prematch_editor_owned(void) {
  return __atomic_load_n(&main_menu_2p_prematch_hub_active, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&main_menu_2p_prematch_bootstrap_mode, __ATOMIC_ACQUIRE) ==
          MAIN_MENU_2P_PREMATCH_BOOT_HUB;
}

/* SetupDataFromTmpdbMatch populates an existing plan; it is not a new-fixture
 * reset. In particular it retains player eligibility/leaving flags and all
 * MemberChangeInfo entries. The stock pre-match flow also calls the native
 * SetSquadMode utility (Init + mode 11 + owner) before loading SquadEdit.
 * Reproduce those lifetimes once, before the first setup/load of a fixture.
 * Never use this for a prepared-plan reopen/rebase or the live Pause loader. */
static int exhibition_gameplan_init_fixture(void *data) {
  if (!data || live_gameplan_window ||
      __atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE) ||
      !exhibition_matchplan_common_init || !exhibition_matchplan_additional_construct ||
      !exhibition_squad_edit_begin_mode)
    return exhibition_prematch_commit_refused("fixture-init-bindings",
        UINT32_MAX, UINT32_MAX, 0u, 1u);
  for (uint32_t side = 0; side < 2u; ++side) {
    /* Audited native Data constructor: CommonDataInfo +0x14/stride 0x218,
     * AdditionalDataInfo +0x448/stride 0x340. AdditionalDataInfo has borrowed
     * player refs and inline values only; reconstruct it through the native
     * constructor, which initializes six changes and forty player infos.
     * Its Init method alone skips both arrays and leaves them stale. */
    unsigned char *common = (unsigned char *)data + 0x14u + side * 0x218u;
    unsigned char *additional = (unsigned char *)data + 0x448u + side * 0x340u;
    exhibition_matchplan_common_init(common);
    exhibition_matchplan_additional_construct(additional);
  }
  exhibition_squad_edit_begin_mode(11u, 0u);
  scene_runtime_note("prematch", "v66 new fixture: native plan eligibility, reservations and editor mode initialized");
  return 1;
}

static int exhibition_gameplan_prepare_matchplan(void) {
  debugPrintf("native 2P Game Plan: prepare begin\\n");
  const int plan_ready =
      __atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE) != 0;
  if (!plan_ready && !exhibition_refresh_selected_tmpdb()) {
    debugPrintf("native 2P Game Plan: selected matchup refresh failed\n");
    return 0;
  }

  void *data = exhibition_matchplan_get_instance
                   ? exhibition_matchplan_get_instance()
                   : NULL;
  if (!data && exhibition_matchplan_create_instance) {
    data = exhibition_matchplan_create_instance();
    debugPrintf("native 2P Game Plan: created matchPlan data=%p\n", data);
  }
  if (!data || !exhibition_matchplan_setup_tmpdb) {
    debugPrintf("native 2P Game Plan: matchPlan unavailable data=%p "
                "get=%p create=%p setup=%p\n",
                data, exhibition_matchplan_get_instance,
                exhibition_matchplan_create_instance,
                exhibition_matchplan_setup_tmpdb);
    return 0;
  }

  if (!plan_ready) {
    if (!exhibition_gameplan_init_fixture(data)) return 0;
    const uint32_t strategy_mode = 2;
    memcpy((unsigned char *)data + 8, &strategy_mode,
           sizeof(strategy_mode));
    exhibition_matchplan_setup_tmpdb(data);
    native_lab_assign_matchplan_pads(data);
    exhibition_apply_cpu_level(
        __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE), NULL);
    exhibition_apply_match_settings(NULL);
    exhibition_apply_selected_uniforms(NULL);
  } else {
    native_lab_assign_matchplan_pads(data);
  }

  // Only the first bootstrap needs a load. Re-loading an already prepared
  // match plan overwrites edits made by the custom Game Plan page.
  if (!plan_ready) {
    /* The native loader returns false when GetMatchMySide is NONE. A result
     * teardown can leave different user ids in Match than the current local
     * Parameter; bind HOME immediately before the native conversion. */
    void *match = exhibition_get_tmpdb_match();
    void *parameter = exhibition_online_parameter_get_instance
        ? exhibition_online_parameter_get_instance() : NULL;
    void *common = NULL;
    if (parameter) memcpy(&common,(const unsigned char *)parameter+8,sizeof(common));
    const uint32_t user = common && exhibition_parameter_common_get_user_id
        ? exhibition_parameter_common_get_user_id(common) : 0u;
    if (!match || !exhibition_tmpdb_match_set_user_id || !exhibition_get_match_my_side ||
        !matchplan_squad_load) return 0;
    exhibition_tmpdb_match_set_user_id(match,0u,user);
    const uint32_t owner=exhibition_get_match_my_side();
    const int loaded=owner==0u && matchplan_squad_load();
    if (!loaded) {
      char note[128];snprintf(note,sizeof(note),"v62 native squad load refused: owner=%u user=%u",owner,user);
      scene_runtime_note("prematch",note);
      return 0;
    }
  }
  debugPrintf("native 2P Game Plan: before squad stats\\n");
  exhibition_refresh_squad_player_stats();
  debugPrintf("native 2P Game Plan: after squad stats\\n");
  if (!plan_ready && !manager_league_native_plan_seed()) return 0;
  prematch_gameplan_refresh_side(0);
  prematch_gameplan_refresh_side(1);
  if (exhibition_gameplan_sides[0].field_count!=11u ||
      exhibition_gameplan_sides[1].field_count!=11u) {
    debugPrintf("native 2P Game Plan: incomplete squads HOME=%u AWAY=%u\n",
                exhibition_gameplan_sides[0].field_count,
                exhibition_gameplan_sides[1].field_count);
    return 0;
  }
  __atomic_store_n(&exhibition_plan_ready, 1, __ATOMIC_RELEASE);
  if (manager_league_plan_restore_pending && manager_dummy_plan_editor()) {
    if (!prematch_gameplan_load_preset(0u,MANAGER_LEAGUE_CURRENT_PLAN_SLOT)) return 0;
    manager_league_plan_restore_pending=0u;
  }
  if (master_league_plan_restore_pending && ml_frontend_match_active()) {
    if (!prematch_gameplan_load_preset(0u, ML_CURRENT_PLAN_SLOT)) return 0;
    master_league_plan_restore_pending=0u;
  }
  return 1;
}

static int exhibition_gameplan_open_custom(void) {
  debugPrintf("native 2P Game Plan: open requested\\n");
  exhibition_gameplan_begin_prematch();
  debugPrintf("native 2P Game Plan: reset done\\n");
  if (!exhibition_gameplan_prepare_matchplan()) {
    // The hub stays visible on failure. Require a neutral input frame so the
    // A press used to open Game Plan cannot leave its controls disarmed.
    __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0,
                     __ATOMIC_RELEASE);
    main_menu_2p_prematch_hub_input_armed[0] = 0;
    main_menu_2p_prematch_hub_input_armed[1] = 0;
    __atomic_store_n(&main_menu_2p_prematch_hub_page_focus, 0,
                     __ATOMIC_RELEASE);
    debugPrintf("native 2P Game Plan: open failed; hub remains usable\n");
    debugPrintf("native 2P Game Plan: squad initialization unavailable\n");
    return 0;
  }
  for (uint32_t side = 0; side < 2; side++) {
    PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
    state->page = PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
    state->root_focus = 0;
    state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
    state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
  }
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  main_menu_2p_prematch_hub_input_armed[0] = 0;
  main_menu_2p_prematch_hub_input_armed[1] = 0;
  __atomic_store_n(&exhibition_hub_squad_state,1u,__ATOMIC_RELEASE);
  __atomic_store_n(&local_rematch_handoff_cover,0u,__ATOMIC_RELEASE);
  main_menu_2p_prematch_hub_cache_lineups();
  __atomic_store_n(&exhibition_gameplan_custom_active, 1,
                   __ATOMIC_RELEASE);
  debugPrintf("native 2P Game Plan: custom split page opened HOME=%u AWAY=%u\n",
              exhibition_gameplan_sides[0].player_count,
              exhibition_gameplan_sides[1].player_count);
  return 1;
}

static void prematch_gameplan_process_root(uint32_t side, uint32_t action) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (live_gameplan_window && action == PES_PAUSE_INPUT_BACK) {
    state->waiting = !state->waiting;
    if (state->waiting && (pes_controller_exhibition_single_controller_mode() ||
        exhibition_gameplan_sides[1u - side].waiting)) {
      void *window = live_gameplan_window;
      live_gameplan_lock_substitutions(0, 1);
      if (!pes_controller_exhibition_single_controller_mode())
        live_gameplan_lock_substitutions(1, 1);
      exhibition_save_matchplan_sides(pes_controller_exhibition_single_controller_mode() ? 1u : 3u);
      // Publish the opaque Pause cover before taking down the editor. Native
      // Footer/WindowMobile animate for several frames before Pause is ready.
      __atomic_store_n(&pause_editor_transition_tick, armGetSystemTick(), __ATOMIC_RELEASE);
      __atomic_store_n(&live_gameplan_returning_to_pause, 1, __ATOMIC_RELEASE);
      live_gameplan_cancel_portraits();
      __atomic_store_n(&exhibition_gameplan_custom_active, 0, __ATOMIC_RELEASE);
      live_gameplan_window = NULL;
      // Original Back commits match-plan reservations and returns to Pause.
      if (live_gameplan_footer) live_gameplan_footer(window, 1u);
    }
    return;
  }
  if (state->waiting) {
    if (action == PES_PAUSE_INPUT_BACK)
      state->waiting = 0;
    return;
  }
  if (action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_UP) {
    state->root_focus = state->root_focus
                            ? state->root_focus - 1
                            : PES_PREMATCH_GAMEPLAN_ACTION_COUNT - 1;
  } else if (action == PES_PAUSE_INPUT_RIGHT ||
             action == PES_PAUSE_INPUT_DOWN) {
    state->root_focus =
        (state->root_focus + 1) % PES_PREMATCH_GAMEPLAN_ACTION_COUNT;
  } else if (action == PES_PAUSE_INPUT_BACK && side == 0) {
    if (native_office_plan_editor()) {
      /* Career office edits are permanent. Use the shared canonical preset
       * adapter, then tear down the bootstrap without ever starting Strategy. */
      if (!prematch_gameplan_save_preset(0u, ML_CURRENT_PLAN_SLOT)) {
        state->page = PES_PREMATCH_GAMEPLAN_PAGE_PRESET;
        snprintf(state->preset_status,sizeof(state->preset_status),
                 "%s SAVE FAILED - BACK AND RETRY",
                 manager_dummy_plan_editor() ? "MANAGER" : "CAREER");
        return;
      }
      __atomic_store_n(&main_menu_2p_selector_postbootstrap_host, 1u, __ATOMIC_RELEASE);
      main_menu_2p_team_selector_close();
      return;
    }
    // Commit both sides before handing the hub back to the frontend. Stock
    // Strategy only reloads the local HOME side on some Exhibition builds.
    exhibition_save_matchplan_sides(3u);
    exhibition_publish_prepared_matchplan();
    main_menu_2p_prematch_hub_cache_lineups();
    __atomic_store_n(&exhibition_gameplan_custom_active, 0,
                     __ATOMIC_RELEASE);
    main_menu_2p_prematch_hub_input_armed[0] = 0;
    main_menu_2p_prematch_hub_input_armed[1] = 0;
    debugPrintf("native 2P Game Plan: back -> prematch hub\n");
  } else if (action == PES_PAUSE_INPUT_BACK && side == 1) {
    // P2 may finish first, but only P1 owns the shared Back-to-hub action.
    state->waiting = 1;
    debugPrintf("native 2P Game Plan: P2 waiting for opponent\n");
  } else if (action == PES_PAUSE_INPUT_DECIDE) {
    if (state->root_focus == 0) {
      state->page = PES_PREMATCH_GAMEPLAN_PAGE_SUBSTITUTE;
      state->substitute_area = PES_PREMATCH_GAMEPLAN_AREA_FIELD;
      state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
      state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
    } else if (state->root_focus == 1) {
      state->page = PES_PREMATCH_GAMEPLAN_PAGE_FORMATION;
      state->formation_focus = 0;
    } else if (state->root_focus == 2) {
      if (live_gameplan_window)
        return; // Native live substitutions cannot be replaced by a preset.
      state->page = PES_PREMATCH_GAMEPLAN_PAGE_PRESET;
      state->preset_step = 0u;
      state->preset_action = 0u;
      state->preset_focus = 0u;
      state->preset_status[0] = '\0';
      prematch_gameplan_refresh_preset_slots(side);
    } else {
      state->page = PES_PREMATCH_GAMEPLAN_PAGE_POSITIONS;
      state->position_focus = 0;
      state->position_picker_open = 0;
    }
  }
}

static void prematch_gameplan_process_substitute(uint32_t side,
                                                  uint32_t action) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (state->position_dragging && state->position_dragging != 3u &&
      (action == PES_PAUSE_INPUT_UP || action == PES_PAUSE_INPUT_DOWN ||
       action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_RIGHT))
    return;
  if (action == PES_PAUSE_INPUT_BACK) {
    if (state->position_dragging) {
      prematch_gameplan_finish_drag(side);
      return;
    }
    if (state->selected_area != PREMATCH_GAMEPLAN_NO_SELECTION) {
      state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
      state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
    } else {
      state->page = PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
    }
    return;
  }
  if (action == PES_PAUSE_INPUT_ROLE) {
    // Y cycles the focused on-field player's role immediately, matching the
    // console shortcut without forcing a second modal over the pitch.
    prematch_gameplan_cycle_role(side);
    return;
  }
  if (action == PES_PAUSE_INPUT_DECIDE) {
    // A is also the console drag modifier. A pending hold is resolved by the
    // raw pad event on release; do not turn the initial press into a swap.
    if (state->position_dragging)
      return;
    const uint32_t current =
        state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD
            ? state->field_focus
            : state->bench_focus;
    if (state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
        pes_controller_gameplan_bench_locked(side, current)) return;
    if (!prematch_gameplan_nth_player(
            state, state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD,
            current))
      return;
    if (state->selected_area == state->substitute_area &&
        state->selected_index == current) {
      state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
      state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
      return;
    }
    if (state->selected_area == PREMATCH_GAMEPLAN_NO_SELECTION ||
        state->selected_area == state->substitute_area) {
      if (state->selected_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD &&
          state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD) {
        prematch_gameplan_swap_field(side, state->selected_index, current);
        return;
      }
      if (state->selected_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
          state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH) {
        prematch_gameplan_swap_bench(side, state->selected_index, current);
        return;
      }
      state->selected_area = state->substitute_area;
      state->selected_index = current;
    } else {
      prematch_gameplan_swap(side);
    }
    return;
  }
  if (state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD) {
    if (action == PES_PAUSE_INPUT_UP || action == PES_PAUSE_INPUT_DOWN ||
        action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_RIGHT)
      prematch_gameplan_move_field(state, action);
  } else if (state->bench_count &&
             (action == PES_PAUSE_INPUT_UP ||
              action == PES_PAUSE_INPUT_DOWN ||
              action == PES_PAUSE_INPUT_LEFT ||
              action == PES_PAUSE_INPUT_RIGHT)) {
    if (action == PES_PAUSE_INPUT_LEFT) {
      if (state->field_count)
        state->substitute_area = PES_PREMATCH_GAMEPLAN_AREA_FIELD;
      return;
    }
    const int previous = action == PES_PAUSE_INPUT_UP ||
                         action == PES_PAUSE_INPUT_LEFT;
    state->bench_focus = previous
                             ? (state->bench_focus
                                    ? state->bench_focus - 1
                                    : state->bench_count - 1)
                             : (state->bench_focus + 1) % state->bench_count;
  }
}

static void prematch_gameplan_process_formation(uint32_t side,
                                                 uint32_t action) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (state->formation_picker_open) {
    if (action == PES_PAUSE_INPUT_BACK) {
      state->formation_picker_open = 0;
    } else if (action == PES_PAUSE_INPUT_UP || action == PES_PAUSE_INPUT_LEFT) {
      state->formation_picker_focus = state->formation_picker_focus
          ? state->formation_picker_focus - 1 : PREMATCH_FORMATION_PRESET_COUNT;
    } else if (action == PES_PAUSE_INPUT_DOWN || action == PES_PAUSE_INPUT_RIGHT) {
      state->formation_picker_focus = (state->formation_picker_focus + 1) % (PREMATCH_FORMATION_PRESET_COUNT + 1);
    } else if (action == PES_PAUSE_INPUT_DECIDE) {
      if (state->formation_picker_focus == PREMATCH_FORMATION_PRESET_COUNT)
        prematch_gameplan_reset_default(side);
      else {
        state->formation_preset = state->formation_picker_focus;
        prematch_gameplan_apply_preset(side);
      }
      state->formation_picker_open = 0;
    }
    return;
  }
  if (action == PES_PAUSE_INPUT_BACK) {
    state->page = PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
  } else if (action == PES_PAUSE_INPUT_UP) {
    state->formation_focus = state->formation_focus
                                 ? state->formation_focus - 1
                                 : PES_PREMATCH_FORMATION_ROW_COUNT - 1;
  } else if (action == PES_PAUSE_INPUT_DOWN) {
    state->formation_focus =
        (state->formation_focus + 1) % PES_PREMATCH_FORMATION_ROW_COUNT;
  } else if (action == PES_PAUSE_INPUT_LEFT ||
             action == PES_PAUSE_INPUT_RIGHT ||
             action == PES_PAUSE_INPUT_DECIDE) {
    if (state->formation_focus == 1 &&
        (action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_RIGHT)) {
      const uint32_t count = PREMATCH_FORMATION_PRESET_COUNT;
      state->formation_preset = action == PES_PAUSE_INPUT_LEFT
                                    ? (state->formation_preset &&
                                       state->formation_preset < count
                                           ? state->formation_preset - 1
                                           : count - 1)
                                    : (state->formation_preset < count
                                           ? (state->formation_preset + 1) % count
                                           : 0);
      prematch_gameplan_apply_preset(side);
    } else if (state->formation_focus >= 2) {
      prematch_gameplan_toggle_formation_setting(
          side, state->formation_focus - 1);
    } else if (state->formation_focus == 1 &&
               action == PES_PAUSE_INPUT_DECIDE) {
      state->formation_picker_focus = state->formation_preset < PREMATCH_FORMATION_PRESET_COUNT
          ? state->formation_preset : 0;
      state->formation_picker_open = 1;
    } else {
      prematch_gameplan_toggle_formation_setting(side, state->formation_focus);
    }
  }
}

static void prematch_gameplan_finish_preset(uint32_t side) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  const uint32_t slot = state->preset_target_slot;
  const int success = !live_gameplan_window && (state->preset_action == 0u
      ? prematch_gameplan_save_preset(side, slot)
      : prematch_gameplan_load_preset(side, slot));
  state->preset_step = success ? 3u : 4u;
  state->preset_focus = 0u;
  snprintf(state->preset_status, sizeof(state->preset_status),
      success ? (state->preset_action ? "PRESET %u LOADED" : "PRESET %u SAVED")
      : (state->preset_action ? "PRESET %u COULD NOT BE LOADED" : "PRESET %u COULD NOT BE SAVED"), slot + 1u);
  prematch_gameplan_refresh_preset_slots(side);
}

static void prematch_gameplan_process_preset(uint32_t side,
                                              uint32_t action) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (state->preset_step >= 3u) {
    if (action == PES_PAUSE_INPUT_BACK || action == PES_PAUSE_INPUT_DECIDE) {
      const int success = state->preset_step == 3u;
      state->preset_step = success ? 0u : 1u;
      state->preset_focus = success ? state->preset_action : state->preset_target_slot;
      state->preset_status[0] = '\0';
    }
    return;
  }
  if (state->preset_step == 2u) {
    /* Each controller owns its own modal. Do not let navigation leak into
     * the slot list, nor let cancelling load/save modify the current plan. */
    if (action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_UP)
      state->preset_focus = 0u;
    else if (action == PES_PAUSE_INPUT_RIGHT || action == PES_PAUSE_INPUT_DOWN)
      state->preset_focus = 1u;
    else if (action == PES_PAUSE_INPUT_BACK || action == PES_PAUSE_INPUT_DECIDE) {
      const uint32_t slot = state->preset_target_slot;
      const int accept = action == PES_PAUSE_INPUT_DECIDE && !state->preset_focus;
      state->preset_step = 1u;
      state->preset_focus = slot;
      if (!accept) return;
      prematch_gameplan_finish_preset(side);
    }
    return;
  }
  if (action == PES_PAUSE_INPUT_BACK) {
    if (state->preset_step) {
      state->preset_step = 0u;
      state->preset_focus = state->preset_action;
      state->preset_status[0] = '\0';
    } else {
      state->page = PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
    }
  } else if (action == PES_PAUSE_INPUT_LEFT ||
             action == PES_PAUSE_INPUT_RIGHT ||
             action == PES_PAUSE_INPUT_UP ||
             action == PES_PAUSE_INPUT_DOWN) {
    const uint32_t count = state->preset_step ? GAMEPLAN_PRESET_SLOTS : 2u;
    const int previous = action == PES_PAUSE_INPUT_LEFT ||
                         action == PES_PAUSE_INPUT_UP;
    state->preset_focus = previous
        ? (state->preset_focus + count - 1u) % count
        : (state->preset_focus + 1u) % count;
  } else if (action == PES_PAUSE_INPUT_DECIDE) {
    if (!state->preset_step) {
      state->preset_action = state->preset_focus;
      state->preset_focus = 0u;
      state->preset_step = 1u;
      state->preset_status[0] = '\0';
    } else if (live_gameplan_window) {
      snprintf(state->preset_status, sizeof(state->preset_status),
               "PRESETS AVAILABLE BEFORE KICKOFF");
    } else {
      state->preset_target_slot = state->preset_focus;
      if (!state->preset_action && !state->preset_exists[state->preset_focus]) {
        /* A new slot has nothing to overwrite. Complete it directly. */
        prematch_gameplan_finish_preset(side);
        return;
      }
      if (state->preset_action && !state->preset_exists[state->preset_focus]) {
        state->preset_step = 4u; state->preset_focus = 0u;
        snprintf(state->preset_status, sizeof(state->preset_status), "THIS PRESET SLOT IS EMPTY");
        return;
      }
      /* Only overwrite needs save confirmation. Loading replaces the current
       * unsaved plan, so it always asks before applying a stored slot. */
      state->preset_step = 2u;
      state->preset_focus = 1u;
      state->preset_status[0] = '\0';
    }
  }
}

static void prematch_gameplan_process_positions(uint32_t side,
                                                 uint32_t action) {
  PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
  if (state->position_picker_open) {
    const uint32_t count = prematch_gameplan_picker_count(state);
    if (action == PES_PAUSE_INPUT_BACK) {
      state->position_picker_open = 0;
    } else if (count &&
               (action == PES_PAUSE_INPUT_UP ||
                action == PES_PAUSE_INPUT_LEFT)) {
      state->position_picker_focus = state->position_picker_focus
                                         ? state->position_picker_focus - 1
                                         : count - 1;
    } else if (count &&
               (action == PES_PAUSE_INPUT_DOWN ||
                action == PES_PAUSE_INPUT_RIGHT)) {
      state->position_picker_focus =
          (state->position_picker_focus + 1) % count;
    } else if (action == PES_PAUSE_INPUT_DECIDE) {
      prematch_gameplan_apply_position(side);
    }
    return;
  }
  if (action == PES_PAUSE_INPUT_BACK) {
    state->page = PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
  } else if (action == PES_PAUSE_INPUT_UP) {
    state->position_focus = state->position_focus
                                ? state->position_focus - 1
                                : PES_PREMATCH_GAMEPLAN_POSITION_COUNT - 1;
  } else if (action == PES_PAUSE_INPUT_DOWN) {
    state->position_focus =
        (state->position_focus + 1) % PES_PREMATCH_GAMEPLAN_POSITION_COUNT;
  } else if (action == PES_PAUSE_INPUT_DECIDE) {
    prematch_gameplan_open_position_picker(state);
  }
}

static void exhibition_gameplan_process_pending(void) {
  if (!pes_controller_custom_prematch_gameplan_active())
    return;
  live_gameplan_poll_portraits();
  const uint64_t now = armGetSystemTick();
  for (uint32_t side = 0; side < 2; side++) {
    const uint64_t retry_tick = exhibition_gameplan_portrait_retry_tick[side];
    if (!retry_tick ||
        armTicksToNs(now - retry_tick) >= 500000000ULL) {
      exhibition_gameplan_portrait_retry_tick[side] = now;
      prematch_gameplan_load_portraits(side);
    }
    uint32_t action = __atomic_exchange_n(
        &exhibition_gameplan_custom_action[side], 0, __ATOMIC_ACQ_REL);
    // Low byte: current buttons. The next two bytes latch press/release
    // edges until consumed, even if HID polls more often than the game thread.
    const uint32_t packet = __atomic_fetch_and(
        &exhibition_gameplan_raw_buttons[side], 0xffu, __ATOMIC_ACQ_REL);
    if (side == 1 && pes_controller_exhibition_single_controller_mode())
      continue;
    PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
    const uint32_t sample = packet & 0xffu;
    const uint32_t pressed = (packet >> 8) & 0xffu;
    const uint32_t released = (packet >> 16) & 0xffu;
    const int connected = (sample & PES_GAMEPLAN_BUTTON_CONNECTED) != 0;
    const int page_substitute =
        state->page == PES_PREMATCH_GAMEPLAN_PAGE_SUBSTITUTE;
    /* HID reports a held analog/D-pad direction once. Keep a long reserve
     * list scrollable without requiring a new neutral-to-down edge for
     * every row. Only the bench owns repeat; field dragging uses raw axes. */
    uint32_t bench_direction = 0u;
    if (connected && page_substitute &&
        state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
        (!state->position_dragging || state->position_dragging == 3u) &&
        !(sample & PES_GAMEPLAN_BUTTON_B)) {
      if (sample & PES_GAMEPLAN_BUTTON_UP) bench_direction = PES_PAUSE_INPUT_UP;
      else if (sample & PES_GAMEPLAN_BUTTON_DOWN) bench_direction = PES_PAUSE_INPUT_DOWN;
    }
    if (!bench_direction) {
      state->bench_repeat_direction = 0u;
      state->bench_repeat_at_ns = 0u;
    } else {
      const uint64_t now_ns = armTicksToNs(now);
      if (bench_direction != state->bench_repeat_direction) {
        state->bench_repeat_direction = bench_direction;
        state->bench_repeat_at_ns = now_ns + 320000000ULL;
        if (!action) action = bench_direction;
      } else if (now_ns >= state->bench_repeat_at_ns) {
        state->bench_repeat_at_ns = now_ns + 100000000ULL;
        /* A fresh tap retains wrap navigation. A continuous hold stops at
         * the last/first reserve instead of cycling past the wanted player. */
        if (!action && state->bench_count &&
            (bench_direction == PES_PAUSE_INPUT_UP ? state->bench_focus > 0u
             : state->bench_focus + 1u < state->bench_count))
          action = bench_direction;
      }
    }
    if (!connected) {
      if (state->position_dragging == 3u) {
        state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
        state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
      }
      prematch_gameplan_finish_drag(side);
      continue;
    } else if (action == PES_PAUSE_INPUT_CONDITION) {
      state->condition_mode ^= 1u;
      continue;
    } else if (page_substitute) {
      /* A held on a reserve carries that reserve through the ordinary
       * snapped player cursor. It must not become a field-coordinate drag
       * after crossing from the bench onto the pitch. A short tap still
       * selects once; a field-first confirmation on the bench still uses
       * the existing immediate swap path below. */
      if ((pressed & PES_GAMEPLAN_BUTTON_A) &&
          !(sample & PES_GAMEPLAN_BUTTON_B) && !state->position_dragging &&
          state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
          state->selected_area != PES_PREMATCH_GAMEPLAN_AREA_FIELD &&
          !pes_controller_gameplan_bench_locked(side, state->bench_focus)) {
        prematch_gameplan_process_substitute(side, PES_PAUSE_INPUT_DECIDE);
        if (state->selected_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
            state->selected_index == state->bench_focus) {
          state->position_dragging = 3u; // bench carry, never a position edit
          state->position_drag_dirty = 0u;
        }
        action = 0u;
      }
      if (state->position_dragging == 3u) {
        if (action == PES_PAUSE_INPUT_BACK) {
          prematch_gameplan_finish_drag(side);
          state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
          state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
          continue;
        }
        if (action == PES_PAUSE_INPUT_UP || action == PES_PAUSE_INPUT_DOWN ||
            action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_RIGHT)
          prematch_gameplan_process_substitute(side, action);
        if ((released & PES_GAMEPLAN_BUTTON_A) ||
            !(sample & PES_GAMEPLAN_BUTTON_A)) {
          prematch_gameplan_finish_drag(side);
          if (state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD ||
              (state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
               state->selected_area == PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
               state->selected_index != state->bench_focus))
            prematch_gameplan_process_substitute(side, PES_PAUSE_INPUT_DECIDE);
        }
        continue;
      }
      if (state->substitute_area == PES_PREMATCH_GAMEPLAN_AREA_FIELD) {
      // Field A belongs entirely to the gesture. The normal DECIDE press is
      // used by menu rows/bench, and must never also select on this page.
      if (action == PES_PAUSE_INPUT_DECIDE)
        action = 0;
      if (action == PES_PAUSE_INPUT_BACK && state->position_dragging) {
        prematch_gameplan_finish_drag(side);
        continue;
      }
      if ((pressed & PES_GAMEPLAN_BUTTON_A) &&
          !(sample & PES_GAMEPLAN_BUTTON_B) && !state->position_dragging) {
        state->position_drag_index = state->field_focus;
        state->position_dragging = 2; // hold candidate
        state->position_drag_tick = now;
        state->position_drag_update_tick = now;
        state->position_drag_dirty = 0;
        const PrematchGameplanPlayer *player =
            prematch_gameplan_nth_player_const(
                state, 1, state->position_drag_index);
        if (player) {
          state->position_drag_x = (float)player->pitch_x;
          state->position_drag_y = (float)player->pitch_y;
        }
      }
      if (state->position_dragging == 2 &&
          state->selected_area != PES_PREMATCH_GAMEPLAN_AREA_BENCH &&
          (sample & PES_GAMEPLAN_BUTTON_A)) {
        const uint64_t held_ns = armTicksToNs(now - state->position_drag_tick);
        if (held_ns >= FNX_GAMEPLAN_HOLD_MS * 1000000ULL) {
          state->position_dragging = 1;
          state->position_drag_update_tick = now;
          state->selected_area = PREMATCH_GAMEPLAN_NO_SELECTION;
          state->selected_index = PREMATCH_GAMEPLAN_NO_SELECTION;
        }
      }
      if (state->position_dragging == 1 &&
          (sample & PES_GAMEPLAN_BUTTON_A)) {
        const int32_t ax = __atomic_load_n(&exhibition_gameplan_raw_axis_x[side],
                                           __ATOMIC_ACQUIRE);
        const int32_t ay = __atomic_load_n(&exhibition_gameplan_raw_axis_y[side],
                                           __ATOMIC_ACQUIRE);
        prematch_gameplan_drag_field(side, sample, ax, ay, now);
      }
      if (state->position_dragging)
        action = 0;
      if (((released & PES_GAMEPLAN_BUTTON_A) ||
           !(sample & PES_GAMEPLAN_BUTTON_A)) &&
          state->position_dragging == 2) {
        state->position_dragging = 0;
        prematch_gameplan_process_substitute(side, PES_PAUSE_INPUT_DECIDE);
      } else if (((released & PES_GAMEPLAN_BUTTON_A) ||
                  !(sample & PES_GAMEPLAN_BUTTON_A)) &&
                 state->position_dragging == 1) {
        prematch_gameplan_finish_drag(side);
      }
      }
    }
    if (!action)
      continue;
    if (state->page == PES_PREMATCH_GAMEPLAN_PAGE_ROOT)
      prematch_gameplan_process_root(side, action);
    else if (state->page == PES_PREMATCH_GAMEPLAN_PAGE_SUBSTITUTE)
      prematch_gameplan_process_substitute(side, action);
    else if (state->page == PES_PREMATCH_GAMEPLAN_PAGE_FORMATION)
      prematch_gameplan_process_formation(side, action);
    else if (state->page == PES_PREMATCH_GAMEPLAN_PAGE_PRESET)
      prematch_gameplan_process_preset(side, action);
    else if (state->page == PES_PREMATCH_GAMEPLAN_PAGE_POSITIONS)
      prematch_gameplan_process_positions(side, action);
  }
}

uint32_t pes_controller_custom_prematch_gameplan_page(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].page
                 : PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
}

uint32_t pes_controller_custom_prematch_gameplan_root_focus(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].root_focus : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_field_count(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].field_count : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_bench_count(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].bench_count : 0;
}

static const PrematchGameplanPlayer *prematch_gameplan_public_player(
    uint32_t pad, uint32_t starting, uint32_t index) {
  return pad < 2 ? prematch_gameplan_nth_player_const(
                       &exhibition_gameplan_sides[pad], starting != 0, index)
                 : NULL;
}

const char *pes_controller_custom_prematch_gameplan_player_name(
    uint32_t pad, uint32_t starting, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, starting, index);
  return player ? player->name : "";
}

int pes_controller_gameplan_bench_locked(uint32_t pad, uint32_t index) {
  const PrematchGameplanPlayer *p = prematch_gameplan_public_player(pad, 0, index);
  return live_gameplan_window && p && p->member_id < PREMATCH_GAMEPLAN_MAX_PLAYERS &&
      (live_substitution_locked[pad] & (1ULL << p->member_id)) != 0;
}

const char *pes_controller_custom_prematch_gameplan_player_role(
    uint32_t pad, uint32_t starting, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, starting, index);
  return player ? prematch_gameplan_role_label(player->role) : "";
}

uint32_t pes_controller_custom_prematch_gameplan_player_condition(
    uint32_t pad, uint32_t starting, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, starting, index);
  return player ? player->condition : 2u;
}

int pes_controller_custom_prematch_gameplan_condition_mode(uint32_t pad) {
  return pad < 2 && exhibition_gameplan_sides[pad].condition_mode != 0;
}

uint32_t pes_controller_custom_prematch_gameplan_player_overall(
    uint32_t pad, uint32_t starting, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, starting, index);
  return player ? player->overall : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_player_portrait_id(
    uint32_t pad, uint32_t starting, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, starting, index);
  return player ? player->portrait_id : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_player_preferred_foot(
    uint32_t pad, uint32_t starting, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, starting, index);
  return player ? player->preferred_foot : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_player_shot_power(
    uint32_t pad, uint32_t starting, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, starting, index);
  return player ? player->shot_power : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_player_pitch_x(
    uint32_t pad, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, 1, index);
  return player ? player->pitch_x : 128;
}

uint32_t pes_controller_custom_prematch_gameplan_player_pitch_y(
    uint32_t pad, uint32_t index) {
  const PrematchGameplanPlayer *player =
      prematch_gameplan_public_player(pad, 1, index);
  return player ? player->pitch_y : 128;
}

uint32_t pes_controller_custom_prematch_gameplan_substitute_area(
    uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].substitute_area : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_substitute_focus(
    uint32_t pad, uint32_t area) {
  if (pad > 1)
    return 0;
  return area == PES_PREMATCH_GAMEPLAN_AREA_BENCH
             ? exhibition_gameplan_sides[pad].bench_focus
             : exhibition_gameplan_sides[pad].field_focus;
}

uint32_t pes_controller_custom_prematch_gameplan_drag_state(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].position_dragging : 0;
}

int pes_controller_custom_prematch_gameplan_substitute_selected(
    uint32_t pad, uint32_t area, uint32_t index) {
  return pad < 2 && exhibition_gameplan_sides[pad].selected_area == area &&
         exhibition_gameplan_sides[pad].selected_index == index;
}

uint32_t pes_controller_custom_prematch_gameplan_formation_focus(
    uint32_t pad) {
  if (pad > 1) return 0;
  const PrematchGameplanSide *state = &exhibition_gameplan_sides[pad];
  return state->formation_picker_open ? state->formation_picker_focus : state->formation_focus;
}

uint32_t pes_controller_custom_prematch_gameplan_formation_picker_active(uint32_t pad) {
  return pad < 2 && exhibition_gameplan_sides[pad].formation_picker_open;
}

uint32_t pes_controller_custom_prematch_gameplan_formation_row_count(uint32_t pad) {
  return pes_controller_custom_prematch_gameplan_formation_picker_active(pad)
      ? 5u : PES_PREMATCH_FORMATION_ROW_COUNT;
}

uint32_t pes_controller_custom_prematch_gameplan_formation_scroll(uint32_t pad) {
  if (!pes_controller_custom_prematch_gameplan_formation_picker_active(pad)) return 0;
  const uint32_t focus = exhibition_gameplan_sides[pad].formation_picker_focus;
  const uint32_t last = PREMATCH_FORMATION_PRESET_COUNT + 1u - 5u;
  const uint32_t start = focus > 2u ? focus - 2u : 0u;
  return start < last ? start : last;
}

uint32_t pes_controller_custom_prematch_gameplan_formation_option_active(uint32_t pad, uint32_t row) {
  if (pad > 1 || row >= PREMATCH_FORMATION_PRESET_COUNT) return 0;
  const PrematchGameplanSide *state = &exhibition_gameplan_sides[pad];
  return !state->custom_shape[state->tactics & 1u] && state->formation_preset == row;
}

const char *pes_controller_custom_prematch_gameplan_formation_value(
    uint32_t pad, uint32_t row) {
  if (pad > 1)
    return "";
  const PrematchGameplanSide *state = &exhibition_gameplan_sides[pad];
  if (state->formation_picker_open)
    return row < PREMATCH_FORMATION_PRESET_COUNT ? prematch_formation_presets[row].label : "RESET DEFAULT";
  if (row == 0)
    return state->tactics ? "< DEFENSIVE >" : "< ATTACKING >";
  if (row == 1) {
    if (state->formation_preset < PREMATCH_FORMATION_PRESET_COUNT)
      return prematch_formation_presets[state->formation_preset].label;
    return state->formation_label;
  }
  if (row == 2)
    return state->auto_offside ? "< ON >" : "< OFF >";
  if (row == 3)
    return state->auto_substitute ? "< ON >" : "< OFF >";
  return "";
}

const char *pes_controller_custom_prematch_gameplan_formation_label(
    uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].formation_label : "--";
}

uint32_t pes_controller_custom_prematch_gameplan_team_power(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].team_power : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_team_spirit(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].team_spirit : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_preset_step(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].preset_step : 0u;
}

uint32_t pes_controller_custom_prematch_gameplan_preset_target_slot(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].preset_target_slot : 0u;
}

uint32_t pes_controller_custom_prematch_gameplan_preset_focus(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].preset_focus : 0u;
}

uint32_t pes_controller_custom_prematch_gameplan_preset_action(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].preset_action : 0u;
}

int pes_controller_custom_prematch_gameplan_preset_exists(uint32_t pad,
                                                          uint32_t slot) {
  return pad < 2 && slot < GAMEPLAN_PRESET_SLOTS &&
      exhibition_gameplan_sides[pad].preset_exists[slot] != 0;
}

const char *pes_controller_custom_prematch_gameplan_preset_status(uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].preset_status : "";
}

uint32_t pes_controller_custom_prematch_gameplan_position_focus(
    uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].position_focus : 0;
}

const char *pes_controller_custom_prematch_gameplan_position_label(
    uint32_t row) {
  static const char *const labels[PES_PREMATCH_GAMEPLAN_POSITION_COUNT] = {
      "CAPTAIN",          "RIGHT CORNER KICK", "LEFT CORNER KICK",
      "LONG FREE KICK",   "SHORT FREE KICK",  "PENALTY KICK",
      "SET-PIECE ATTACKER 1", "SET-PIECE ATTACKER 2",
      "SET-PIECE ATTACKER 3",
  };
  return row < PES_PREMATCH_GAMEPLAN_POSITION_COUNT ? labels[row] : "";
}

const char *pes_controller_custom_prematch_gameplan_position_value(
    uint32_t pad, uint32_t row) {
  if (pad > 1 || row >= PES_PREMATCH_GAMEPLAN_POSITION_COUNT)
    return "";
  const PrematchGameplanSide *state = &exhibition_gameplan_sides[pad];
  const PrematchGameplanPlayer *player = prematch_gameplan_find_member(
      state, prematch_gameplan_position_member(state, row));
  return player ? player->name : "NONE";
}

uint32_t pes_controller_custom_prematch_gameplan_position_portrait_id(uint32_t pad, uint32_t row) {
  if (pad > 1 || row >= PES_PREMATCH_GAMEPLAN_POSITION_COUNT) return 0;
  const PrematchGameplanSide *state = &exhibition_gameplan_sides[pad];
  const PrematchGameplanPlayer *player = prematch_gameplan_find_member(
      state, prematch_gameplan_position_member(state, row));
  return player ? player->portrait_id : 0;
}

const char *pes_controller_custom_prematch_gameplan_position_role(uint32_t pad, uint32_t row) {
  if (pad > 1 || row >= PES_PREMATCH_GAMEPLAN_POSITION_COUNT) return "";
  const PrematchGameplanSide *state = &exhibition_gameplan_sides[pad];
  const PrematchGameplanPlayer *player = prematch_gameplan_find_member(
      state, prematch_gameplan_position_member(state, row));
  return player ? prematch_gameplan_role_label(player->role) : "";
}

int pes_controller_custom_prematch_gameplan_position_picker_active(
    uint32_t pad) {
  return pad < 2 && exhibition_gameplan_sides[pad].position_picker_open;
}

int pes_controller_custom_prematch_gameplan_waiting(uint32_t pad) {
  return pad < 2 && exhibition_gameplan_sides[pad].waiting;
}

uint32_t pes_controller_custom_prematch_gameplan_position_picker_focus(
    uint32_t pad) {
  return pad < 2 ? exhibition_gameplan_sides[pad].position_picker_focus : 0;
}

int pes_controller_custom_prematch_gameplan_position_picker_assigned(
    uint32_t pad, uint32_t index) {
  if (pad > 1)
    return 0;
  const PrematchGameplanSide *state = &exhibition_gameplan_sides[pad];
  const PrematchGameplanPlayer *player =
      prematch_gameplan_picker_player(state, index);
  if (!player)
    return 0;
  return player->member_id ==
         prematch_gameplan_position_member(state, state->position_focus);
}

uint32_t pes_controller_custom_prematch_gameplan_position_picker_count(
    uint32_t pad) {
  return pad < 2
             ? prematch_gameplan_picker_count(&exhibition_gameplan_sides[pad])
             : 0;
}

const char *pes_controller_custom_prematch_gameplan_position_picker_name(
    uint32_t pad, uint32_t index) {
  if (pad > 1)
    return "";
  const PrematchGameplanPlayer *player = prematch_gameplan_picker_player(
      &exhibition_gameplan_sides[pad], index);
  return player ? player->name : "NONE";
}

const char *pes_controller_custom_prematch_gameplan_position_picker_role(
    uint32_t pad, uint32_t index) {
  if (pad > 1)
    return "";
  const PrematchGameplanPlayer *player = prematch_gameplan_picker_player(
      &exhibition_gameplan_sides[pad], index);
  return player ? prematch_gameplan_role_label(player->role) : "-";
}

uint32_t pes_controller_custom_prematch_gameplan_position_picker_overall(
    uint32_t pad, uint32_t index) {
  if (pad > 1)
    return 0;
  const PrematchGameplanPlayer *player = prematch_gameplan_picker_player(
      &exhibition_gameplan_sides[pad], index);
  return player ? player->overall : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_position_picker_portrait_id(
    uint32_t pad, uint32_t index) {
  if (pad > 1)
    return 0;
  const PrematchGameplanPlayer *player = prematch_gameplan_picker_player(
      &exhibition_gameplan_sides[pad], index);
  return player ? player->portrait_id : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_position_picker_preferred_foot(
    uint32_t pad, uint32_t index) {
  if (pad > 1)
    return 0;
  const PrematchGameplanPlayer *player = prematch_gameplan_picker_player(
      &exhibition_gameplan_sides[pad], index);
  return player ? player->preferred_foot : 0;
}

uint32_t pes_controller_custom_prematch_gameplan_position_picker_shot_power(
    uint32_t pad, uint32_t index) {
  if (pad > 1)
    return 0;
  const PrematchGameplanPlayer *player = prematch_gameplan_picker_player(
      &exhibition_gameplan_sides[pad], index);
  return player ? player->shot_power : 0;
}

PesPrematchGameplanPortraitPng *
pes_controller_custom_prematch_gameplan_take_portrait_png(uint32_t pad,
                                                           uint32_t index) {
  if (pad > 1 || index >= PREMATCH_GAMEPLAN_MAX_PLAYERS)
    return NULL;
  return (PesPrematchGameplanPortraitPng *)__atomic_exchange_n(
      &exhibition_gameplan_portrait_pending[pad][index], 0,
      __ATOMIC_ACQ_REL);
}

int pes_controller_custom_info_popup_active(void) {
  return __atomic_load_n(&match_postmatch_custom_active,
                         __ATOMIC_ACQUIRE) != 0 ||
         __atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
             MAIN_MENU_INFO_CLOSED;
}

int pes_controller_mini_soccer_rules_active(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  return __atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) ==
      MAIN_MENU_INFO_MINI_SOCCER;
#else
  return 0;
#endif
}

const char *pes_controller_custom_info_popup_title(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (pes_controller_mini_soccer_rules_active()) return "MINI SOCCER 6V6";
#endif
  if (__atomic_load_n(&match_pause_custom_active, __ATOMIC_ACQUIRE)) {
    const uint32_t page =
        __atomic_load_n(&match_pause_custom_page, __ATOMIC_ACQUIRE);
    if (page == MATCH_PAUSE_PAGE_GAMEPLAN)
      return "GAME PLAN";
    if (page == MATCH_PAUSE_PAGE_SUBSTITUTION)
      return "SUBSTITUTION";
    if (page == MATCH_PAUSE_PAGE_FORMATION)
      return "FORMATION";
    return "PAUSE MENU";
  }
  if (__atomic_load_n(&match_postmatch_custom_active, __ATOMIC_ACQUIRE)) {
    const uint32_t page = __atomic_load_n(&match_postmatch_custom_page,
                                           __ATOMIC_ACQUIRE);
    if (page == MATCH_POSTMATCH_PAGE_GAMEPLAN)
      return "GAME PLAN";
    if (page == MATCH_POSTMATCH_PAGE_SUBSTITUTION)
      return "SUBSTITUTION";
    if (page == MATCH_POSTMATCH_PAGE_FORMATION)
      return "FORMATION";
    return "POST MATCH";
  }
  const uint32_t popup =
      __atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE);
  if (popup == MAIN_MENU_INFO_CREDITS)
    return "CREDITS";
  if (popup == MAIN_MENU_INFO_TWO_PLAYER)
    return "2 PLAYER";
  if (popup == MAIN_MENU_INFO_PLAYLIST)
    return "CUSTOM PLAYLIST";
  if (popup == MAIN_MENU_INFO_KICKOFF)
    return "KICK OFF NOT READY";
  return "";
}

uint32_t pes_controller_custom_info_popup_line_count(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (pes_controller_mini_soccer_rules_active()) return 5;
#endif
  if (__atomic_load_n(&match_pause_custom_active, __ATOMIC_ACQUIRE)) {
    const uint32_t page =
        __atomic_load_n(&match_pause_custom_page, __ATOMIC_ACQUIRE);
    return page == MATCH_PAUSE_PAGE_ROOT ? 5 : 4;
  }
  if (__atomic_load_n(&match_postmatch_custom_active, __ATOMIC_ACQUIRE))
    return 4;
  const uint32_t popup =
      __atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE);
  if (popup == MAIN_MENU_INFO_CREDITS)
    return 3;
  if (popup == MAIN_MENU_INFO_TWO_PLAYER)
    return 3;
  if (popup == MAIN_MENU_INFO_PLAYLIST)
    return 5;
  if (popup == MAIN_MENU_INFO_KICKOFF)
    return 3;
  return 0;
}

const char *pes_controller_custom_info_popup_line(uint32_t index) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (pes_controller_mini_soccer_rules_active()) {
    static const char *const rules[] = {
      "EXPERIMENTAL - OFFLINE VS COM",
      "1 KEEPER + 5 PLAYERS PER TEAM",
      "55.75 X 48.17 M - MINI ARENA",
      "FIXED LINEUP FOR THIS PROTOTYPE",
      "FIXED CORNER SHAPE - NATIVE MATCH RULES"
    };
    return index < 5u ? rules[index] : "";
  }
#endif
  if (__atomic_load_n(&match_pause_custom_active, __ATOMIC_ACQUIRE)) {
    const uint32_t page =
        __atomic_load_n(&match_pause_custom_page, __ATOMIC_ACQUIRE);
    if (page == MATCH_PAUSE_PAGE_GAMEPLAN) {
      static const char *const normal[] = {
          "  SUBSTITUTION", "  FORMATION", "  RETURN TO PAUSE"};
      static const char *const focused[] = {
          "> SUBSTITUTION", "> FORMATION", "> RETURN TO PAUSE"};
      if (index < 3) {
        const uint32_t focus = __atomic_load_n(&match_gameplan_focus,
                                                __ATOMIC_ACQUIRE);
        return index == focus ? focused[index] : normal[index];
      }
      return index == 3 ? "A SELECT" : "";
    }
    if (page == MATCH_PAUSE_PAGE_SUBSTITUTION) {
      static char starter_line[64];
      static char bench_line[64];
      const MatchGameplanPlayer *starter = match_gameplan_nth_player(
          1, match_gameplan_starter_index);
      const MatchGameplanPlayer *bench = match_gameplan_nth_player(
          0, match_gameplan_bench_index);
      if (index == 0) {
        snprintf(starter_line, sizeof(starter_line), "%c STARTER: < %s >",
                 match_gameplan_focus == 0 ? '>' : ' ',
                 starter ? starter->name : "UNAVAILABLE");
        return starter_line;
      }
      if (index == 1) {
        snprintf(bench_line, sizeof(bench_line), "%c BENCH: < %s >",
                 match_gameplan_focus == 1 ? '>' : ' ',
                 bench ? bench->name : "UNAVAILABLE");
        return bench_line;
      }
      if (index == 2)
        return "LEFT / RIGHT: CHOOSE PLAYER";
      return index == 3 ? "A SWAP   B BACK" : "";
    }
    if (page == MATCH_PAUSE_PAGE_FORMATION) {
      if (index == 0)
        return match_gameplan_focus == 0
                   ? "> FORMATION MODE"
                   : "  FORMATION MODE";
      if (index == 1)
        return match_gameplan_tactics ? "< DEFENSIVE >" : "< OFFENSIVE >";
      if (index == 2)
        return "LEFT / RIGHT: CHANGE";
      return index == 3 ? "A APPLY   B BACK" : "";
    }
    static const char *const normal[] = {
        "  GAME PLAN", "  GENERAL SETTINGS", "  CAMERA SETTINGS",
        "  BACK TO HOME"};
    static const char *const focused[] = {
        "> GAME PLAN", "> GENERAL SETTINGS", "> CAMERA SETTINGS",
        "> BACK TO HOME"};
    if (index < 4) {
      const uint32_t focus = __atomic_load_n(&match_pause_custom_focus,
                                              __ATOMIC_ACQUIRE);
      return index == focus ? focused[index] : normal[index];
    }
    return index == 4 ? "A SELECT" : "";
  }
  if (__atomic_load_n(&match_postmatch_custom_active, __ATOMIC_ACQUIRE)) {
    const uint32_t page = __atomic_load_n(&match_postmatch_custom_page,
                                           __ATOMIC_ACQUIRE);
    if (page == MATCH_POSTMATCH_PAGE_ROOT) {
      static const char *const normal[] = {
          "  GAME PLAN", "  BACK TO MAIN MENU"};
      static const char *const focused[] = {
          "> GAME PLAN", "> BACK TO MAIN MENU"};
      if (index < 2) {
        const uint32_t focus = __atomic_load_n(&match_postmatch_custom_focus,
                                                __ATOMIC_ACQUIRE);
        return index == focus ? focused[index] : normal[index];
      }
      return index == 2 ? "A SELECT" : "";
    }
    if (page == MATCH_POSTMATCH_PAGE_GAMEPLAN) {
      static const char *const normal[] = {
          "  SUBSTITUTION", "  FORMATION", "  RETURN TO RESULT"};
      static const char *const focused[] = {
          "> SUBSTITUTION", "> FORMATION", "> RETURN TO RESULT"};
      if (index < 3)
        return index == match_gameplan_focus ? focused[index]
                                              : normal[index];
      return index == 3 ? "A SELECT" : "";
    }
    if (page == MATCH_POSTMATCH_PAGE_SUBSTITUTION) {
      static char starter_line[64];
      static char bench_line[64];
      const MatchGameplanPlayer *starter = match_gameplan_nth_player(
          1, match_gameplan_starter_index);
      const MatchGameplanPlayer *bench = match_gameplan_nth_player(
          0, match_gameplan_bench_index);
      if (index == 0) {
        snprintf(starter_line, sizeof(starter_line), "%c STARTER: < %s >",
                 match_gameplan_focus == 0 ? '>' : ' ',
                 starter ? starter->name : "UNAVAILABLE");
        return starter_line;
      }
      if (index == 1) {
        snprintf(bench_line, sizeof(bench_line), "%c BENCH: < %s >",
                 match_gameplan_focus == 1 ? '>' : ' ',
                 bench ? bench->name : "UNAVAILABLE");
        return bench_line;
      }
      if (index == 2)
        return "LEFT / RIGHT: CHOOSE PLAYER";
      return index == 3 ? "A SWAP   B BACK" : "";
    }
    if (page == MATCH_POSTMATCH_PAGE_FORMATION) {
      if (index == 0)
        return "> FORMATION MODE";
      if (index == 1)
        return match_gameplan_tactics ? "< DEFENSIVE >" : "< OFFENSIVE >";
      if (index == 2)
        return "LEFT / RIGHT: CHANGE";
      return index == 3 ? "A APPLY   B BACK" : "";
    }
  }
  const uint32_t popup =
      __atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE);
  if (popup == MAIN_MENU_INFO_CREDITS) {
    static const char *const lines[] = {
        "Port & Mod By Ibnuard",
        "Support : androswitch.vercel.app",
        "Version: " PES_NX_VERSION,
    };
    return index < 3 ? lines[index] : "";
  }
  if (popup == MAIN_MENU_INFO_PLAYLIST) {
    static const char *const lines[] = {
        "Put your MP3 files in:",
        "sdmc:/switch/pes21_nx/playlist/",
        "Tracks play in filename order, in menus only.",
        "Switch OFF then ON to reload the folder.",
        "Use real MP3 audio; renaming AAC/M4A is not conversion.",
    };
    return index < 5 ? lines[index] : "";
  }
  if (popup == MAIN_MENU_INFO_KICKOFF)
    return player_commentary_failure_line(index);
  if (popup == MAIN_MENU_INFO_TWO_PLAYER) {
    const uint32_t connected =
        pes_controller_native_hid_connected_mask();
    if (index == 0)
      return (connected & 1u) ? "PLAYER 1: READY (HOME)"
                              : "PLAYER 1: CONNECT CONTROLLER";
    if (index == 1)
      return (connected & 2u) ? "PLAYER 2: READY (AWAY)"
                              : "PLAYER 2: CONNECT CONTROLLER";
    return index == 2 ? "Pair both pads, close this message, then retry" : "";
  }
  return "";
}

int pes_controller_menu_scroll_request(void) {
  return __atomic_exchange_n(&exhibition_popup_scroll_request, 0,
                             __ATOMIC_ACQ_REL);
}

static void main_menu_activate_choice(uint32_t choice);
static _Alignas(4) uint32_t main_menu_confirm_pending;

void pes_controller_menu_tap(float normalized_x, float normalized_y) {
  if (pes_controller_start_prompt(NULL, NULL)) {
    // The first A is the start-screen confirmation. Clear this one-shot
    // state after the synthetic touch is delivered so later A presses can
    // activate tiles and settings.
    __atomic_store_n(&startup_transition_active, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&startup_prompt_active, 0, __ATOMIC_RELEASE);
    debugPrintf("input: startup prompt accepted via controller A\n");
    return;
  }
  if (__atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
      MAIN_MENU_INFO_CLOSED)
    return;
  if (__atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE)) {
    const uint64_t opened = __atomic_load_n(&main_menu_video_opened_ms,
                                             __ATOMIC_ACQUIRE);
    const uint64_t now = main_menu_focus_now_ms();
    // The A release that opened Settings must not immediately flip Graphics.
    if (!opened || now < opened || now - opened >= 140)
      main_menu_video_adjust(2);
    return;
  }
  if (pes_main_menu_controller_active()) {
    __atomic_store_n(&main_menu_confirm_pending,
                     pes_main_menu_focus_index() + 1u, __ATOMIC_RELEASE);
    return;
  }
  if (__atomic_load_n(&exhibition_nested_popup_open, __ATOMIC_ACQUIRE)) {
    // Keep the child modal active after a value selection. B is the explicit
    // close action, matching the Switch flow instead of jumping to the parent.
    return;
  }
  const uint64_t popup_opened = __atomic_load_n(
      &exhibition_custom_popup_opened_ms, __ATOMIC_ACQUIRE);
  const uint64_t tap_now = exhibition_search_focus_now_ms();
  if (popup_opened && tap_now >= popup_opened &&
      tap_now - popup_opened < 140 &&
      (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ||
       __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) ||
       __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE)))
    return;
  if (__atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE)) {
    const uint32_t phase =
        __atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE);
    if (phase == EXHIBITION_TEAM_POPUP_CATEGORY &&
        exhibition_popup_focus_index < MAIN_MENU_2P_LEAGUE_COUNT) {
      exhibition_team_category_index = exhibition_popup_focus_index;
      __atomic_store_n(&exhibition_custom_team_popup,
                       EXHIBITION_TEAM_POPUP_TEAM, __ATOMIC_RELEASE);
      exhibition_popup_focus_index = 0;
      exhibition_team_scroll_offset = 0;
      exhibition_popup_focus_direction = 0;
      const ExhibitionTeamCategory *category = exhibition_team_category();
      debugPrintf("exhibition: custom category=%u %s\n",
                  exhibition_team_category_index,
                  category ? category->label : "(invalid)");
      return;
    }
    const ExhibitionTeamCategory *category = exhibition_team_category();
    if (phase == EXHIBITION_TEAM_POPUP_TEAM && category &&
        exhibition_popup_focus_index < category->team_count) {
      const uint32_t side =
          __atomic_load_n(&exhibition_select_side, __ATOMIC_ACQUIRE);
      const uint32_t team_id = category->teams[exhibition_popup_focus_index];
      exhibition_select_team(side, team_id);
      __atomic_store_n(&exhibition_plan_ready, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_search_refresh_pending, 1,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_custom_team_popup,
                       EXHIBITION_TEAM_POPUP_CLOSED, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_team_picker_open, 0, __ATOMIC_RELEASE);
      debugPrintf("exhibition: custom selected side=%u team=%u\n", side,
                  team_id);
    }
    exhibition_team_scroll_offset = 0;
    exhibition_popup_focus_index = 0;
    exhibition_popup_focus_direction = 0;
    return;
  }
  if (__atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE)) {
    uint32_t level = exhibition_popup_focus_index;
    if (level >= EXHIBITION_CPU_LEVEL_COUNT)
      level = 2;
    exhibition_apply_cpu_level(level, NULL);
    debugPrintf("exhibition: custom COM level applied=%u\n", level);
    return;
  }
  if (__atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE)) {
    exhibition_adjust_match_setting(1);
    return;
  }
  if (__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE) &&
      !__atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE) &&
      !__atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) &&
      !__atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE) &&
      exhibition_search_focus_index < 2)
    pes_exhibition_matchmaking_tap(normalized_x, normalized_y);
}

int pes_controller_menu_physical_tap(float normalized_x,
                                     float normalized_y) {
  if(nx_loading_active())return 1;
  if (pes_controller_start_prompt(NULL, NULL)) {
    // A physical tap on the launch prompt follows the same one-shot path as
    // controller A. The game's original touch stream still receives the tap.
    __atomic_store_n(&startup_transition_active, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&startup_prompt_active, 0, __ATOMIC_RELEASE);
    debugPrintf("input: startup prompt accepted via physical tap at %.3f,%.3f\n",
                normalized_x, normalized_y);
    return 0;
  }
  if (__atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
      MAIN_MENU_INFO_CLOSED) {
    if (normalized_y >= 0.68f && normalized_y <= 0.80f &&
        normalized_x >= 0.36f && normalized_x <= 0.64f)
      main_menu_info_close();
    return 0;
  }
  if (__atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE)) {
    if (normalized_y >= 0.68f && normalized_y <= 0.78f) {
      if (normalized_x >= 0.61f && normalized_x <= 0.78f)
        main_menu_video_close();
      else if (normalized_x >= 0.41f && normalized_x <= 0.59f)
        main_menu_video_apply_current();
      else if (normalized_x >= 0.22f && normalized_x <= 0.39f)
        main_menu_video_adjust(2);
      return 0;
    }
    if (normalized_x >= 0.126f && normalized_x <= 0.874f &&
        normalized_y >= 0.402f && normalized_y < 0.659f) {
      int index = (int)floorf((normalized_y - 0.402f) / 0.09f);
      if (index < 0)
        index = 0;
      if (index > 2)
        index = 2;
      main_menu_video_focus_index = (uint32_t)index;
      main_menu_video_focus_direction = 0;
      main_menu_video_adjust(2);
    }
    return 0;
  }
    if (pes_main_menu_controller_active()) {
      if (normalized_x >= 0.050f && normalized_x <= 0.457f &&
          normalized_y >= 0.327f && normalized_y <= 0.858f) {
        uint32_t row=nx_menu_hit_row(normalized_y,main_menu_native_to_visual(main_menu_focus_index));
      main_menu_apply_focus(main_menu_visual_to_native(row));
    }
    // Custom tiles consume touch locally. Never replay these coordinates
    // against the unrelated native tile grid or an invisible native dialog.
    return 0;
  }
  if (__atomic_load_n(&exhibition_nested_popup_open, __ATOMIC_ACQUIRE)) {
    // Keep the custom focus aligned with a physical row selection while the
    // native child applies its value/checkmark.
    if (normalized_y >= 0.130f && normalized_y < 0.860f) {
      // The row centers are about .199, .310, ... in the 720p viewport.
      int index = (int)floorf((normalized_y - 0.199f) / 0.111f + 0.5f);
      const uint32_t nested_kind = __atomic_load_n(
          &exhibition_nested_popup_kind, __ATOMIC_ACQUIRE);
      const int max_index =
          nested_kind == EXHIBITION_NESTED_SHORT_LIST ? 1 : 5;
      if (index < 0)
        index = 0;
      if (index > max_index)
        index = max_index;
      exhibition_popup_focus_index = (uint32_t)index;
      exhibition_popup_focus_direction = 0;
      debugPrintf("exhibition: physical nested row focus=%d y=%.3f\n",
                  index, normalized_y);
    }
    (void)normalized_x;
    return 0;
  }
  if (__atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE)) {
    if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE)) {
      if (normalized_x >= 0.17f && normalized_x <= 0.40f &&
          normalized_y >= 0.83f && normalized_y <= 0.93f) {
        pes_controller_menu_back_pressed();
        return 1;
      }
      if (normalized_x >= 0.170f && normalized_x <= 0.830f &&
          normalized_y >= 0.170f && normalized_y < 0.790f) {
        int row = (int)floorf((normalized_y - 0.190f) / 0.145f);
        int column = normalized_x >= 0.50f ? 1 : 0;
        if (row < 0)
          row = 0;
        if (row > 3)
          row = 3;
        const uint32_t index = exhibition_team_scroll_offset +
                               (uint32_t)(row * 2 + column);
        if (index < exhibition_custom_team_item_count()) {
          exhibition_popup_focus_index = index;
          exhibition_popup_focus_direction = 0;
          debugPrintf("exhibition: physical custom grid focus=%u y=%.3f\n",
                      index, normalized_y);
          pes_controller_menu_tap(normalized_x, normalized_y);
        }
      }
      return 1;
    }
    // Keep native taps intact, but mirror the visible row for the overlay.
    // Ignore the scrollbar strip so dragging it never jumps the selector.
    if (normalized_x >= 0.225f && normalized_x <= 0.800f &&
        normalized_y >= 0.130f && normalized_y < 0.860f) {
      int index = (int)floorf((normalized_y - 0.199f) / 0.111f + 0.5f);
      if (index < 0)
        index = 0;
      if (index > 5)
        index = 5;
      exhibition_popup_focus_index = (uint32_t)index;
      exhibition_popup_focus_direction = 0;
      debugPrintf("exhibition: physical team row focus=%d y=%.3f\n", index,
                  normalized_y);
    }
    return 0;
  }
  if (__atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE)) {
    if (normalized_y >= 0.81f && normalized_y <= 0.91f) {
      if (normalized_x >= 0.53f && normalized_x <= 0.76f)
        pes_controller_menu_back_pressed();
      else if (normalized_x >= 0.24f && normalized_x <= 0.50f)
        pes_controller_menu_tap(normalized_x, normalized_y);
      return 1;
    }
    if (normalized_x >= 0.24f && normalized_x <= 0.76f &&
        normalized_y >= 0.195f && normalized_y < 0.750f) {
      int index = (int)floorf((normalized_y - 0.205f) / 0.077f);
      if (index < 0)
        index = 0;
      if (index >= (int)EXHIBITION_CPU_LEVEL_COUNT)
        index = (int)EXHIBITION_CPU_LEVEL_COUNT - 1;
      exhibition_popup_focus_index = (uint32_t)index;
      exhibition_popup_focus_direction = 0;
      pes_controller_menu_tap(normalized_x, normalized_y);
    }
    return 1;
  }
  if (!__atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE))
    return 0;

  const uint32_t settings_count =
      pes_controller_custom_match_settings_count();
  const uint32_t visible_count = settings_count < 5u ? settings_count : 5u;
  const uint32_t focus = pes_controller_custom_match_settings_focus();
  const uint32_t start_index = focus >= visible_count
      ? focus - visible_count + 1u : 0u;
  // Match the shared five-row General Settings viewport in overlay.c.
  const float settings_row_y = 0.225f;
  const float settings_row_step = 0.108f;
  if (normalized_y >= 0.81f && normalized_y <= 0.91f) {
    if (normalized_x >= 0.55f && normalized_x <= 0.80f)
      pes_controller_menu_back_pressed();
    else if (normalized_x >= 0.20f && normalized_x <= 0.49f)
      pes_controller_menu_tap(normalized_x, normalized_y);
    return 1;
  }
  if (normalized_x >= 0.18f && normalized_x <= 0.82f &&
      normalized_y >= settings_row_y &&
      normalized_y < settings_row_y +
                          settings_row_step * visible_count) {
    int index = (int)floorf((normalized_y - settings_row_y) /
                            settings_row_step);
    if (index < 0)
      index = 0;
    if (index >= (int)visible_count)
      index = (int)visible_count - 1;
    exhibition_popup_focus_index =
        start_index + (uint32_t)index + exhibition_match_settings_first_index();
    exhibition_popup_focus_direction = 0;
    pes_controller_menu_tap(normalized_x, normalized_y);
  }
  return 1;
}

void pes_controller_menu_physical_swipe(float start_x, float start_y,
                                         float end_x, float end_y) {
  if (!__atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE))
    return;
  if (start_x < 0.225f || start_x > 0.800f || end_x < 0.225f ||
      end_x > 0.800f)
    return;
  const float dy = end_y - start_y;
  if (fabsf(dy) < 0.08f)
    return;

  if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE)) {
    const uint32_t count = exhibition_custom_team_item_count();
    const uint32_t page_count =
        count ? (count + EXHIBITION_TEAM_GRID_PAGE_SIZE - 1) /
                    EXHIBITION_TEAM_GRID_PAGE_SIZE
              : 1;
    uint32_t page = exhibition_team_scroll_offset /
                    EXHIBITION_TEAM_GRID_PAGE_SIZE;
    if (dy < 0.0f && page + 1 < page_count)
      page++;
    else if (dy > 0.0f && page > 0)
      page--;
    else
      return;
    const uint32_t local = exhibition_popup_focus_index %
                           EXHIBITION_TEAM_GRID_PAGE_SIZE;
    exhibition_team_scroll_offset = page * EXHIBITION_TEAM_GRID_PAGE_SIZE;
    exhibition_popup_focus_index = exhibition_team_scroll_offset + local;
    if (exhibition_popup_focus_index >= count)
      exhibition_popup_focus_index = count - 1;
    exhibition_popup_focus_direction = 0;
    return;
  }

  // Native scrolling owns the content offset. Pin the custom focus to the
  // edge exposed by the gesture so it remains useful after large jumps.
  exhibition_popup_focus_index = dy < 0.0f ? 5u : 0u;
  exhibition_popup_focus_direction = 0;
  debugPrintf("exhibition: team list swipe dy=%.3f focus=%u\n", dy,
              exhibition_popup_focus_index);
}

static void exhibition_open_team_picker(void *window, uint32_t side) {
  if (!window || side >= 2 ||
      !__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE))
    return;

  if (__atomic_exchange_n(&exhibition_team_picker_open, 1,
                          __ATOMIC_ACQ_REL))
    return;
  __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_back_pending, 0, __ATOMIC_RELEASE);
  exhibition_popup_focus_index = 0;
  exhibition_popup_focus_direction = 0;
  exhibition_team_scroll_offset = 0;
  exhibition_team_category_index = 0;
  __atomic_store_n(&exhibition_custom_team_popup,
                   EXHIBITION_TEAM_POPUP_CATEGORY, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_custom_popup_opened_ms,
                   exhibition_search_focus_now_ms(), __ATOMIC_RELEASE);

  const uint32_t selected_team =
      side == 0
          ? __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE)
          : __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE);
  __atomic_store_n(&exhibition_select_side, side, __ATOMIC_RELEASE);
  debugPrintf("exhibition: custom team browser side=%u current=%u "
              "categories=%u\n",
              side, selected_team, MAIN_MENU_2P_LEAGUE_COUNT);
}

void pes_exhibition_search_touch(void *window, const void *touch_info) {
  if (!window || !touch_info ||
      !__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE)) {
    if (exhibition_search_touch_original)
      exhibition_search_touch_original(window, touch_info);
    return;
  }
  if (__atomic_load_n(&exhibition_custom_team_popup, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE))
    return;

  uint32_t action = UINT32_MAX;
  uint32_t side = UINT32_MAX;
  memcpy(&action, (const unsigned char *)touch_info + 4, sizeof(action));
  memcpy(&side, (const unsigned char *)touch_info + 8, sizeof(side));
  if (action != 0 || side >= 2) {
    if (exhibition_search_touch_original)
      exhibition_search_touch_original(window, touch_info);
    return;
  }

  exhibition_open_team_picker(window, side);
}

void pes_exhibition_search_child(void *window, const void *child_name,
                                 uint32_t selected_value) {
  size_t length = 0;
  const char *name = exhibition_cobra_string_data(child_name, &length);
  if (!name)
    return;

  // A nested settings child is a visible Switch modal, not a completed
  // selection. Keep its custom focus alive across the native child callback;
  // the explicit B path clears it after the modal is dismissed.
  const int nested_popup =
      __atomic_load_n(&exhibition_nested_popup_open, __ATOMIC_ACQUIRE);

  static const char team_select_name[] = "menuTeamSelect";
  static const char cpu_level_name[] = "popupSelectCpuLevel";
  static const char match_setting_name[] = "menuMatchSetting";
  static const char uniform_name[] = "menuSquadEditBaseChild";
  if (length == sizeof(uniform_name) - 1 &&
      memcmp(name, uniform_name, sizeof(uniform_name) - 1) == 0) {
    __atomic_store_n(&main_menu_2p_native_uniform_window, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_native_uniform_closing, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_native_uniform_init_complete, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_native_uniform_init_ticks, 0,
                     __ATOMIC_RELEASE);
    // If the player reopened Kits before the asynchronous native close
    // callback arrived, queue a fresh child for the next game-thread tick.
    if (pes_controller_2p_prematch_hub_active() &&
        pes_controller_2p_prematch_hub_page() ==
            MAIN_MENU_2P_PREMATCH_PAGE_KITS)
      __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 2,
                       __ATOMIC_RELEASE);
    debugPrintf("native 2P prematch: native Kits renderer closed\n");
    return;
  }
  const int nested_back =
      __atomic_load_n(&exhibition_nested_back_pending, __ATOMIC_ACQUIRE);
  if (nested_back) {
    __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_back_pending, 0, __ATOMIC_RELEASE);
    exhibition_popup_focus_index = 0;
    exhibition_popup_focus_direction = 0;
    // Native implementations may report the parent callback for a child
    // dismissal. Keep Match Settings open and release only nested focus.
    if (length == sizeof(match_setting_name) - 1 &&
        memcmp(name, match_setting_name, sizeof(match_setting_name) - 1) == 0) {
      debugPrintf("exhibition: nested Match Settings child dismissed by B\n");
      return;
    }
  }
  if (length == sizeof(team_select_name) - 1 &&
      memcmp(name, team_select_name, sizeof(team_select_name) - 1) == 0) {
    __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_back_pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_custom_team_popup, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_team_picker_open, 0, __ATOMIC_RELEASE);
    exhibition_popup_focus_index = 0;
    if (selected_value != UINT32_MAX &&
        exhibition_is_valid_team(selected_value)) {
      const uint32_t side =
          __atomic_load_n(&exhibition_select_side, __ATOMIC_ACQUIRE);
      exhibition_select_team(side, selected_value);
      __atomic_store_n(&exhibition_plan_ready, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&exhibition_search_refresh_pending, 1,
                       __ATOMIC_RELEASE);
      debugPrintf("exhibition: Matchmaking selected side=%u team=%u\n",
                  side, selected_value);
    }
    return;
  }

  if (length == sizeof(cpu_level_name) - 1 &&
      memcmp(name, cpu_level_name, sizeof(cpu_level_name) - 1) == 0) {
    __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_back_pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_cpu_level_popup_open, 0,
                     __ATOMIC_RELEASE);
    exhibition_popup_focus_index = 0;
    if (selected_value != UINT32_MAX) {
      exhibition_apply_cpu_level(selected_value, NULL);
      debugPrintf("exhibition: COM level=%u\n", selected_value);
    }
    return;
  }

  if (length == sizeof(match_setting_name) - 1 &&
      memcmp(name, match_setting_name,
             sizeof(match_setting_name) - 1) == 0) {
    if (nested_popup) {
      debugPrintf("exhibition: kept nested Match Settings focus after "
                  "child callback value=%u\n",
                  selected_value);
      return;
    }
    __atomic_store_n(&exhibition_settings_popup_open, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_settings_hub_mode, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_back_pending, 0, __ATOMIC_RELEASE);
    exhibition_set_matchmaking_visible(window, 1);
    debugPrintf("exhibition: Match Settings closed\n");
  }
}

void pes_exhibition_search_footer(void *window, uint32_t footer_key) {
  if (!__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE)) {
    if (exhibition_search_footer_original)
      exhibition_search_footer_original(window, footer_key);
    return;
  }

  if (__atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE))
    return;

  if (footer_key == 0 && !exhibition_matchup_ready()) {
    debugPrintf("exhibition: ignored footer key=%u until both teams are "
                "selected\n",
                footer_key);
    return;
  }

  if (footer_key == 3) {
    exhibition_open_match_settings(window);
    return;
  }

  if (footer_key == 2) {
    exhibition_open_cpu_level();
    return;
  }

  void *listener = exhibition_flow_listener_instance
                       ? *exhibition_flow_listener_instance
                       : NULL;
  if (!listener || !exhibition_flow_direct_set)
    return;

  static const char strategy_flow[] = "MyClub/Match/MenuMatchMenu";
  static const char main_menu_flow[] = "MyClub/MainMenu/MenuMain";
  // MatchSearching's native footer enum is RIGHT/Next=0 and LEFT/Back=1.
  // Keep that ordering even though the visual footer is laid out left-to-right.
  if (footer_key == 1) {
    __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_searching_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_team_select_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_session_active, 0, __ATOMIC_RELEASE);
    exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                               main_menu_flow);
    debugPrintf("exhibition: Matchmaking Back -> %s\n", main_menu_flow);
    return;
  }

  if (footer_key == 0) {
    const uint32_t action = EXHIBITION_STRATEGY_START;
    __atomic_store_n(&exhibition_strategy_action, action, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_strategy_pending, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_searching_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_team_select_active, 0, __ATOMIC_RELEASE);
    exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                               strategy_flow);
    debugPrintf("exhibition: Proceed -> visible Strategy action=%u\n",
                action);
    return;
  }

  if (exhibition_search_footer_original)
    exhibition_search_footer_original(window, footer_key);
}

static void exhibition_make_short_string(unsigned char object[24],
                                          const char *text) {
  size_t length = text ? strlen(text) : 0;
  if (length > 23)
    length = 23;
  memset(object, 0, 24);
  object[0] = (unsigned char)(length << 1);
  if (length)
    memcpy(object + 1, text, length);
}

#define MAIN_MENU_2P_UNIFORM_PREVIEW_MAX_BYTES (4u * 1024u * 1024u)

static void main_menu_2p_uniform_preview_publish(
    uint32_t side, uint32_t uniform_id, const void *bytes,
    uint32_t byte_count) {
  if (side > 1)
    return;

  PesUniformPreviewPng *preview =
      malloc(sizeof(*preview) + (size_t)byte_count);
  if (!preview)
    return;
  preview->uniform_id = uniform_id;
  preview->byte_count = byte_count;
  if (byte_count && bytes)
    memcpy(preview->bytes, bytes, byte_count);

  const uintptr_t previous = __atomic_exchange_n(
      &main_menu_2p_uniform_preview_pending[side], (uintptr_t)preview,
      __ATOMIC_ACQ_REL);
  free((void *)previous);
}

static void main_menu_2p_uniform_preview_clear_pending(void) {
  for (uint32_t side = 0; side < 2; side++) {
    const uintptr_t pending = __atomic_exchange_n(
        &main_menu_2p_uniform_preview_pending[side], 0,
        __ATOMIC_ACQ_REL);
    free((void *)pending);
  }
}

static void main_menu_2p_uniform_preview_load(uint32_t side) {
  if (side > 1)
    return;
  const uint32_t count = exhibition_uniform_choice_count[side];
  const uint32_t index = exhibition_uniform_choice_index[side];
  if (!count || index >= count) {
    main_menu_2p_uniform_preview_publish(side, 0, NULL, 0);
    return;
  }

  const uint32_t uniform_id = exhibition_uniform_choices[side][index];
  char path[96];
  snprintf(path, sizeof(path),
           "common/render/thumbnail/uniform/uni%u.png", uniform_id);

  const void *body = NULL;
  size_t size = 0;
  uint32_t loaded = 0;
  void *file = NULL;
  if (exhibition_sys_file_create && exhibition_sys_file_sync_read &&
      exhibition_sys_file_get_body && exhibition_sys_file_get_size &&
      exhibition_sys_file_release) {
    file = exhibition_sys_file_create(path, 0xc01);
    if (file && exhibition_sys_file_sync_read(file)) {
      body = exhibition_sys_file_get_body(file);
      size = exhibition_sys_file_get_size(file);
      static const unsigned char png_signature[8] = {
          0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
      if (body && size >= sizeof(png_signature) &&
          size <= MAIN_MENU_2P_UNIFORM_PREVIEW_MAX_BYTES &&
          memcmp(body, png_signature, sizeof(png_signature)) == 0) {
        main_menu_2p_uniform_preview_publish(
            side, uniform_id, body, (uint32_t)size);
        loaded = 1;
      }
    }
  }
  if (file)
    exhibition_sys_file_release(file);
  if (!loaded)
    main_menu_2p_uniform_preview_publish(side, uniform_id, NULL, 0);
  debugPrintf("native 2P prematch: kit thumbnail side=%u uniform=%u "
              "bytes=%u loaded=%u path=%s\n",
              side, uniform_id, loaded ? (unsigned int)size : 0u,
              loaded, path);
}

PesUniformPreviewPng *pes_controller_2p_take_uniform_preview_png(
    uint32_t side) {
  if (side > 1)
    return NULL;
  return (PesUniformPreviewPng *)__atomic_exchange_n(
      &main_menu_2p_uniform_preview_pending[side], 0,
      __ATOMIC_ACQ_REL);
}

#define MAIN_MENU_2P_NATIVE_UNIFORM_DATA_SIZE 80u
#define MAIN_MENU_2P_NATIVE_UNIFORM_VECTOR_OFFSET 536u
#define MAIN_MENU_2P_NATIVE_UNIFORM_VECTOR_STRIDE 24u
#define MAIN_MENU_2P_NATIVE_UNIFORM_INIT_OFFSET 138u

static void main_menu_2p_native_uniform_log_data(void *window,
                                                 const char *stage) {
  if (!window)
    return;

  void *node_window = NULL;
  uint8_t load_started = 0;
  memcpy(&node_window, (unsigned char *)window + 0x78,
         sizeof(node_window));
  memcpy(&load_started, (unsigned char *)window + 584,
         sizeof(load_started));
  debugPrintf("native 2P prematch: Kits loader stage=%s root=%p "
              "started=%u\n",
              stage ? stage : "unknown", node_window, load_started);

  for (uint32_t side = 0; side < 2; side++) {
    const size_t vector_offset =
        MAIN_MENU_2P_NATIVE_UNIFORM_VECTOR_OFFSET +
        (size_t)side * MAIN_MENU_2P_NATIVE_UNIFORM_VECTOR_STRIDE;
    uintptr_t begin = 0;
    uintptr_t end = 0;
    memcpy(&begin, (unsigned char *)window + vector_offset, sizeof(begin));
    memcpy(&end, (unsigned char *)window + vector_offset + sizeof(begin),
           sizeof(end));
    size_t count = 0;
    if (begin && end >= begin &&
        (end - begin) % MAIN_MENU_2P_NATIVE_UNIFORM_DATA_SIZE == 0)
      count = (end - begin) / MAIN_MENU_2P_NATIVE_UNIFORM_DATA_SIZE;
    if (count > EXHIBITION_UNIFORM_CHOICE_MAX)
      count = EXHIBITION_UNIFORM_CHOICE_MAX;
    debugPrintf("native 2P prematch: Kits loader stage=%s side=%u "
                "entries=%u begin=%p end=%p\n",
                stage ? stage : "unknown", side, (unsigned int)count,
                (void *)begin, (void *)end);
    for (size_t index = 0; index < count; index++) {
      const unsigned char *entry =
          (const unsigned char *)begin +
          index * MAIN_MENU_2P_NATIVE_UNIFORM_DATA_SIZE;
      uint32_t uniform_id = 0;
      void *texture = NULL;
      void *file = NULL;
      uint8_t loaded = 0;
      size_t filename_length = 0;
      memcpy(&uniform_id, entry, sizeof(uniform_id));
      memcpy(&texture, entry + 56, sizeof(texture));
      memcpy(&loaded, entry + 64, sizeof(loaded));
      memcpy(&file, entry + 72, sizeof(file));
      const char *filename =
          exhibition_cobra_string_data(entry + 8, &filename_length);
      const int shown_length =
          filename && filename_length < 64u ? (int)filename_length : 63;
      debugPrintf("native 2P prematch: Kits entry side=%u index=%u "
                  "uniform=%u loaded=%u texture=%p file=%p name=%.*s\n",
                  side, (unsigned int)index, uniform_id, loaded, texture,
                  file, filename ? shown_length : 7,
                  filename ? filename : "(empty)");
    }
  }
}

static void main_menu_2p_native_uniform_select(uint32_t side) {
  if (side > 1)
    return;
  void *window = (void *)__atomic_load_n(
      &main_menu_2p_native_uniform_window, __ATOMIC_ACQUIRE);
  const uint32_t count = exhibition_uniform_choice_count[side];
  const uint32_t index = exhibition_uniform_choice_index[side];
  if (!window || !count || index >= count ||
      !__atomic_load_n(&main_menu_2p_native_uniform_init_complete,
                       __ATOMIC_ACQUIRE))
    return;

  const uint32_t uniform_id = exhibition_uniform_choices[side][index];
  if (exhibition_match_select_uniform_set_id)
    exhibition_match_select_uniform_set_id(window, side, &uniform_id);

  // InitMobile creates page_0/page_1 after both PNG lists finish loading.
  // Retry on a later game-thread tick if the Flash page is not visible yet.
  if (__atomic_load_n(&main_menu_2p_native_uniform_sync_delay,
                      __ATOMIC_ACQUIRE) ||
      !exhibition_window_get_page_no_by_name ||
      !exhibition_match_select_uniform_touch)
    return;

  void *node_window = NULL;
  memcpy(&node_window, (unsigned char *)window + 0x78,
         sizeof(node_window));
  if (!node_window) {
    __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 1,
                     __ATOMIC_RELEASE);
    return;
  }

  unsigned char touch_info[32] = {0};
  const uint32_t home_page =
      exhibition_window_get_page_no_by_name(window, "page_0");
  const uint32_t away_page =
      exhibition_window_get_page_no_by_name(window, "page_1");
  // The native lookup returns zero for a missing page, which can also be a
  // valid first page. Distinct HOME/AWAY page numbers prove setup completed.
  if (home_page == away_page) {
    __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 1,
                     __ATOMIC_RELEASE);
    return;
  }
  const uint32_t page_no = side ? away_page : home_page;
  memcpy(touch_info + 4, &page_no, sizeof(page_no));
  memcpy(touch_info + 8, &index, sizeof(index));
  exhibition_match_select_uniform_touch(window, touch_info);
  if (exhibition_window_set_scroll_page_top_index)
    exhibition_window_set_scroll_page_top_index(window, page_no, index);
  debugPrintf("native 2P prematch: synced native kit side=%u choice=%u/%u "
              "uniform=%u page=%u\n",
              side, index + 1u, count, uniform_id, page_no);
}

static void main_menu_2p_native_uniform_track_init(void) {
  if (__atomic_load_n(&main_menu_2p_native_uniform_init_complete,
                      __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&main_menu_2p_native_uniform_closing,
                      __ATOMIC_ACQUIRE))
    return;

  void *window = (void *)__atomic_load_n(
      &main_menu_2p_native_uniform_window, __ATOMIC_ACQUIRE);
  if (!window)
    return;

  const uint32_t tick = __atomic_add_fetch(
      &main_menu_2p_native_uniform_init_ticks, 1, __ATOMIC_ACQ_REL);
  uint8_t native_initialized = 0;
  memcpy(&native_initialized,
         (unsigned char *)window +
             MAIN_MENU_2P_NATIVE_UNIFORM_INIT_OFFSET,
         sizeof(native_initialized));
  if (!native_initialized) {
    if (tick == 60u || tick == 300u) {
      void *node_window = NULL;
      uint8_t load_started = 0;
      memcpy(&node_window, (unsigned char *)window + 0x78,
             sizeof(node_window));
      memcpy(&load_started, (unsigned char *)window + 584,
             sizeof(load_started));
      debugPrintf("native 2P prematch: Kits native task still loading "
                  "tick=%u root=%p started=%u\n",
                  tick, node_window, load_started);
    }
    return;
  }

  // WindowMobile sets byte 138 only after its virtual InitMobile has finished
  // all asynchronous PNG reads and SetupWindow. Observe that lifecycle state
  // instead of invoking InitMobile ourselves, which would bypass the base
  // initialization guard and can double-initialize the native child.
  __atomic_store_n(&main_menu_2p_native_uniform_init_complete, 1,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 0,
                   __ATOMIC_RELEASE);
  main_menu_2p_native_uniform_log_data(window, "ready");
  main_menu_2p_native_uniform_select(0);
  main_menu_2p_native_uniform_select(1);
  debugPrintf("native 2P prematch: native Kits task lifecycle ready in "
              "%u ticks\n",
              tick);
}

static void main_menu_2p_native_uniform_open(void) {
  if (!exhibition_search_window || !exhibition_task_add_unit ||
      !exhibition_match_select_uniform_create)
    return;

  if (__atomic_load_n(&main_menu_2p_native_uniform_window,
                      __ATOMIC_ACQUIRE)) {
    if (!__atomic_load_n(&main_menu_2p_native_uniform_closing,
                         __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&main_menu_2p_native_uniform_init_complete,
                        __ATOMIC_ACQUIRE)) {
      main_menu_2p_native_uniform_select(0);
      main_menu_2p_native_uniform_select(1);
    }
    return;
  }

  // PrepareData needs SquadEdit, but reopening Kits must never reinstall the
  // default roster over an edited lineup. Bootstrap once, then reuse the plan.
  if (!exhibition_gameplan_prepare_matchplan())
    return;
  exhibition_apply_selected_uniforms(NULL);

  unsigned char child_name[24];
  const uint8_t modal = 0;
  exhibition_make_short_string(child_name, "menuSquadEditBaseChild");
  void *window = exhibition_match_select_uniform_create(
      child_name, &modal, 1);
  if (!window) {
    debugPrintf("native 2P prematch: native Kits child creation failed\n");
    return;
  }

  // Seed the same UniformId fields that PrepareData/UpdateDraw consume. The
  // native task still owns PrepareData, list setup, PNG loading, and final
  // window setup in the same order as the stock Kits screen.
  if (exhibition_match_select_uniform_set_id) {
    for (uint32_t side = 0; side < 2; side++) {
      const uint32_t count = exhibition_uniform_choice_count[side];
      const uint32_t index = exhibition_uniform_choice_index[side];
      if (count && index < count) {
        const uint32_t uniform_id = exhibition_uniform_choices[side][index];
        exhibition_match_select_uniform_set_id(window, side, &uniform_id);
      }
    }
  }

  __atomic_store_n(&main_menu_2p_native_uniform_window, (uintptr_t)window,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_closing, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_complete, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_ticks, 0,
                   __ATOMIC_RELEASE);
  exhibition_task_add_unit(exhibition_search_window, window);
  debugPrintf("native 2P prematch: queued native Kits PNG renderer child=%p "
              "using prepared lineup\n", window);
}

static void main_menu_2p_native_uniform_close(void) {
  void *window = (void *)__atomic_load_n(
      &main_menu_2p_native_uniform_window, __ATOMIC_ACQUIRE);
  __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_complete, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_ticks, 0,
                   __ATOMIC_RELEASE);
  if (!window) {
    __atomic_store_n(&main_menu_2p_native_uniform_closing, 0,
                     __ATOMIC_RELEASE);
    return;
  }
  __atomic_store_n(&main_menu_2p_native_uniform_closing, 1,
                   __ATOMIC_RELEASE);
  if (!exhibition_uniform_view_footer_touch) {
    __atomic_store_n(&main_menu_2p_native_uniform_window, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_native_uniform_closing, 0,
                     __ATOMIC_RELEASE);
    return;
  }
  exhibition_uniform_view_footer_touch(window, 1);
  debugPrintf("native 2P prematch: requested native Kits renderer close\n");
}

static void exhibition_set_matchmaking_visible(void *window,
                                                uint32_t visible) {
  if (!window || !exhibition_window_get_window ||
      !exhibition_node_set_visible)
    return;

  // Match Settings owns a separate fullscreen root. Hide the complete parent
  // page so none of its title or team-card layers can bleed through.
  void *root = exhibition_window_get_window(window);
  if (root)
    exhibition_node_set_visible(root, visible, 2);
}

static void exhibition_open_cpu_level(void) {
  if (!__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE) ||
      __atomic_exchange_n(&exhibition_cpu_level_popup_open, 1,
                          __ATOMIC_ACQ_REL))
    return;

  // Stock tutorial/bootstrap values are not the user's persistent Hub choice.
  uint32_t level = __atomic_load_n(&exhibition_cpu_level_value,
                                   __ATOMIC_ACQUIRE);
  if (level >= EXHIBITION_CPU_LEVEL_COUNT)
    level = 2;
  __atomic_store_n(&exhibition_cpu_level_value, level, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_back_pending, 0, __ATOMIC_RELEASE);
  exhibition_popup_focus_index = level;
  exhibition_popup_focus_direction = 0;
  __atomic_store_n(&exhibition_custom_popup_opened_ms,
                   exhibition_search_focus_now_ms(), __ATOMIC_RELEASE);
  debugPrintf("exhibition: opened custom COM Level current=%u\n", level);
}

static void exhibition_open_match_settings(void *window) {
  if (!window ||
      !__atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE))
    return;

  if (__atomic_exchange_n(&exhibition_settings_popup_open, 1,
                          __ATOMIC_ACQ_REL))
    return;
  __atomic_store_n(&exhibition_settings_hub_mode,
                   __atomic_load_n(&main_menu_2p_prematch_hub_active,
                                   __ATOMIC_ACQUIRE),
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_popup_open, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_popup_kind, EXHIBITION_NESTED_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_nested_back_pending, 0, __ATOMIC_RELEASE);
  exhibition_popup_focus_index = exhibition_match_settings_first_index();
  exhibition_popup_focus_direction = 0;
  __atomic_store_n(&exhibition_custom_popup_opened_ms,
                   exhibition_search_focus_now_ms(), __ATOMIC_RELEASE);
  if (!exhibition_refresh_match_settings()) {
    __atomic_store_n(&exhibition_settings_popup_open, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_settings_hub_mode, 0, __ATOMIC_RELEASE);
    exhibition_settings_match = NULL;
    debugPrintf("exhibition: custom Match Settings missing tmpdb match\n");
    return;
  }
  debugPrintf("exhibition: opened custom Match Settings match=%p\n",
              exhibition_settings_match);
}

static void exhibition_update_search_task_record(void *task, uint32_t side,
                                                  uint32_t team_raw) {
  if (!task || side >= 2)
    return;

  unsigned char *record =
      (unsigned char *)task + 0x78 + side * 0x70;
  const int selected = exhibition_is_valid_team(team_raw);
  const uint32_t team_id =
      selected ? exhibition_native_team_id(team_raw) : 0;
  memcpy(record, &side, sizeof(side));
  memcpy(record + 8, &team_id, sizeof(team_id));
  exhibition_make_short_string(record + 16,
                               selected ? exhibition_team_name(team_raw) : "");
  exhibition_make_short_string(record + 40, side == 0 ? "HOME" : "COM");
}

static int exhibition_update_matching_record(void *window, uint32_t side,
                                              uint32_t team_raw) {
  if (!window || side >= 2)
    return 0;
  void *task = NULL;
  memcpy(&task, (unsigned char *)window + 544, sizeof(task));
  if (!task)
    return 0;

  exhibition_update_search_task_record(task, side, team_raw);
  return 1;
}

uintptr_t pes_exhibition_search_task_ready_entry(void *task) {
  if (task &&
      __atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE)) {
    exhibition_update_search_task_record(
        task, 0,
        __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE));
    exhibition_update_search_task_record(
        task, 1,
        __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE));
    __atomic_store_n(&exhibition_search_refresh_pending, 1,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_search_initial_refresh_ticks,
                     EXHIBITION_INITIAL_REFRESH_TICKS, __ATOMIC_RELEASE);
    debugPrintf("exhibition: preseeded Matchmaking task HOME=%u COM=%u\n",
                __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE),
                __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE));
  }
  return exhibition_search_task_ready_resume;
}

static void *exhibition_find_root_node(void *root, const char *name) {
  if (!root || !name)
    return NULL;
  void **vtable = NULL;
  memcpy(&vtable, root, sizeof(vtable));
  if (!vtable || !vtable[30])
    return NULL;
  return ((void *(*)(void *, const char *))vtable[30])(root, name);
}

static void exhibition_make_short_string(unsigned char object[24],
                                          const char *text);

static void main_menu_set_tile_text(void *tile, const char *title,
                                    const char *description) {
  if (!tile || !exhibition_text_set_string)
    return;

  unsigned char text[24];
  void *title_node = exhibition_find_root_node(tile, "textLarge_item");
  if (title_node) {
    exhibition_make_short_string(text, title);
    exhibition_text_set_string(title_node, text);
  }

  void *small_node = exhibition_find_root_node(tile, "textSmall_item");
  const int compact_tile = tile == main_menu_tiles[2] ||
                           tile == main_menu_tiles[3];
  if (small_node) {
    exhibition_make_short_string(text, compact_tile ? title : description);
    exhibition_text_set_string(small_node, text);
  }
  void *compact_title_node = exhibition_find_root_node(tile, "textLarge_sub");
  if (compact_title_node) {
    exhibition_make_short_string(text, compact_tile ? title : description);
    exhibition_text_set_string(compact_title_node, text);
  }
}

static void main_menu_apply_focus(uint32_t index) {
  if (index >= NX_MAIN_MENU_COUNT)
    return;
  main_menu_focus_index = index;
  int painted_any = 0;
  for (uint32_t i = 0; i < 4; i++) {
    void *tile = main_menu_tiles[i];
    if (!tile)
      continue;
    painted_any = 1;
    if (main_menu_choice_set_active)
      main_menu_choice_set_active(tile, 1, i == index, 2);
    const char *base_title = main_menu_titles[i];
    const char *base_description = main_menu_descriptions[i];
    // Keep the stock labels clean; focus is shown by the active tile tint.
    main_menu_set_tile_text(tile, base_title, base_description);
  }
  main_menu_focus_painted = painted_any;
}

static uint64_t main_menu_focus_now_ms(void) {
  return armTicksToNs(armGetSystemTick()) / 1000000ULL;
}

static void main_menu_video_apply(uint32_t index, uint32_t value) {
  if (index == 2) {
    const int previous = config.custom_playlist;
    config.custom_playlist = value != 0;
    if (write_config(CONFIG_NAME) != 0) {
      config.custom_playlist = previous;
      return;
    }
    custom_playlist_enable(config.custom_playlist);
    return;
  }
  if (index == 0) {
    if (value > 2u)
      value = 2u;
    if (!main_menu_save_graphics_quality ||
        !main_menu_save_graphics_quality(value)) {
      debugPrintf("UE4 menu: failed to save graphics quality=%u\n", value);
      return;
    }
    __atomic_store_n(&main_menu_video_graphics, value, __ATOMIC_RELEASE);

    // This is the same runtime apply path used by the stock graphics page.
    // SaveData persists the choice, while UEBridge updates the live renderer.
    void *bridge = main_menu_get_ue_bridge ? main_menu_get_ue_bridge() : NULL;
    if (bridge) {
      void **vtable = *(void ***)bridge;
      if (vtable && vtable[47])
        ((void (*)(void *, uint32_t))vtable[47])(bridge, value);
    }
    debugPrintf("UE4 menu: custom video Graphics=%s saved\n",
                value >= 2u ? "High" : value == 1u ? "Standard" : "Low");
    return;
  }

  if (index == 1) {
    value = value ? 1u : 0u;
    if (!main_menu_save_frame_rate || !main_menu_save_frame_rate(value)) {
      debugPrintf("UE4 menu: failed to save frame rate=%u\n", value);
      return;
    }
    if (main_menu_set_frame_rate_mode)
      main_menu_set_frame_rate_mode(value);

    // FrameRateController eventually mirrors Status to this console variable,
    // but issuing the same UE command here makes the selection effective in
    // the current main-menu frame as well.
    void *bridge = main_menu_get_ue_bridge ? main_menu_get_ue_bridge() : NULL;
    if (bridge) {
      void **vtable = *(void ***)bridge;
      if (vtable && vtable[2])
        ((void (*)(void *, const char *))vtable[2])(
            bridge, value == 0 ? "t.MaxFPS 60" : "t.MaxFPS 30");
    }
    __atomic_store_n(&main_menu_video_frame_rate, value, __ATOMIC_RELEASE);
    debugPrintf("UE4 menu: custom video Frame Rate=%s saved\n",
                value ? "30 FPS" : "60 FPS");
  }
}

static void main_menu_video_apply_current(void) {
  if (!__atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE))
    return;
  main_menu_video_apply(
      0, __atomic_load_n(&main_menu_video_graphics, __ATOMIC_ACQUIRE));
  main_menu_video_apply(
      1, __atomic_load_n(&main_menu_video_frame_rate, __ATOMIC_ACQUIRE));
  debugPrintf("UE4 menu: custom video settings explicitly applied\n");
}

static void main_menu_video_adjust(int direction) {
  if (!direction ||
      !__atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE))
    return;
  const uint32_t focus = main_menu_video_focus_index < 3
                             ? main_menu_video_focus_index
                             : 0;
  const uint32_t current =
      focus == 0
          ? __atomic_load_n(&main_menu_video_graphics, __ATOMIC_ACQUIRE)
          : focus == 1 ? __atomic_load_n(&main_menu_video_frame_rate, __ATOMIC_ACQUIRE)
                       : (uint32_t)!!config.custom_playlist;
  // Left/right select an absolute value for the two-state FPS row. Graphics
  // keeps the stock LOW/STANDARD/HIGH order and wraps only for the explicit
  // A/tap cycle action.
  uint32_t value;
  if (focus == 0 && direction == 2) {
    value = (current + 1u) % 3u;
  } else if (direction == 2) {
    value = current ? 0u : 1u;
  } else if (focus == 1) {
    // FPS enum order is inverted: left=30 (1), right=60 (0).
    value = direction > 0 ? 0u : 1u;
  } else if (focus == 2) {
    value = direction > 0;
  } else {
    value = direction > 0 ? (current < 2u ? current + 1u : 2u)
                          : (current > 0u ? current - 1u : 0u);
  }
  if (value != current)
    main_menu_video_apply(focus, value);
}

static void main_menu_video_open(void) {
  uint32_t graphics = main_menu_get_graphics_quality
                          ? main_menu_get_graphics_quality()
                          : 1u;
  if (graphics > 2u)
    graphics = 2u;

  // The active Status mode mirrors the persisted frame-rate selection. The
  // stock enum is 0 = 60 fps and 1 = 30 fps (2 is the unused 120 fps mode).
  uint32_t frame_rate = main_menu_get_frame_rate_mode
                            ? main_menu_get_frame_rate_mode()
                            : 0u;
  if (frame_rate > 1)
    frame_rate = 1;
  __atomic_store_n(&main_menu_video_graphics, graphics, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_video_frame_rate, frame_rate,
                   __ATOMIC_RELEASE);
  main_menu_video_focus_index = 0;
  main_menu_video_focus_direction = 0;
  main_menu_video_apply_held = 0;
  __atomic_store_n(&main_menu_video_opened_ms, main_menu_focus_now_ms(),
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_video_settings_open, 1, __ATOMIC_RELEASE);
  debugPrintf("UE4 menu: custom Video Settings opened graphics=%u fps=%u\n",
              graphics, frame_rate);
}

static void main_menu_video_close(void) {
  if (!__atomic_exchange_n(&main_menu_video_settings_open, 0,
                           __ATOMIC_ACQ_REL))
    return;
  main_menu_video_focus_index = 0;
  main_menu_video_focus_direction = 0;
  main_menu_video_apply_held = 0;
  __atomic_store_n(&main_menu_video_opened_ms, 0, __ATOMIC_RELEASE);
  main_menu_apply_focus(3);
  debugPrintf("UE4 menu: custom Video Settings closed\n");
}

static void main_menu_info_open(uint32_t popup) {
  if (popup != MAIN_MENU_INFO_CREDITS &&
      popup != MAIN_MENU_INFO_TWO_PLAYER && popup != MAIN_MENU_INFO_PLAYLIST &&
      popup != MAIN_MENU_INFO_KICKOFF
#if PES_MINI_SOCCER_EXPERIMENT
      && popup != MAIN_MENU_INFO_MINI_SOCCER
#endif
      )
    return;
  __atomic_store_n(&main_menu_info_popup, popup, __ATOMIC_RELEASE);
  if (popup != MAIN_MENU_INFO_KICKOFF
#if PES_MINI_SOCCER_EXPERIMENT
      && popup != MAIN_MENU_INFO_MINI_SOCCER
#endif
      )
    __atomic_store_n(&main_menu_controller_active, 1, __ATOMIC_RELEASE);
#if PES_MINI_SOCCER_EXPERIMENT
  if (popup != MAIN_MENU_INFO_MINI_SOCCER)
#endif
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  debugPrintf("UE4 menu: custom info opened type=%u\n", popup);
}

static void main_menu_info_close(void) {
  const uint32_t popup = __atomic_exchange_n(
      &main_menu_info_popup, MAIN_MENU_INFO_CLOSED, __ATOMIC_ACQ_REL);
  if (popup == MAIN_MENU_INFO_CLOSED)
    return;
#if PES_MINI_SOCCER_EXPERIMENT
  if (popup == MAIN_MENU_INFO_MINI_SOCCER) {
    __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0u, __ATOMIC_RELEASE);
    main_menu_2p_prematch_hub_input_armed[0] = 0;
    __atomic_store_n(&match_pause_custom_action, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&match_result_input_action, 0u, __ATOMIC_RELEASE);
    return;
  }
#endif
  if (popup == MAIN_MENU_INFO_KICKOFF) {
    __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0u, __ATOMIC_RELEASE);
    main_menu_2p_prematch_hub_input_armed[0] = 0;
    return;
  }
  if (popup == MAIN_MENU_INFO_PLAYLIST) return;
  main_menu_apply_focus(popup == MAIN_MENU_INFO_CREDITS ? 1u : 2u);
  debugPrintf("UE4 menu: custom info closed type=%u\n", popup);
}

// The 2P tile is intentionally strict: one Npad slot is not enough to start
// the local P1-vs-P2 lab.  Use Nintendo's HID LibraryApplet so the user can
// pair/re-grip controllers with the same Change Grip/Order flow as a native
// Switch title.  This call is made from the menu-selection path, which is the
// frontend thread that owns applet transitions; gameplay is not armed until
// the applet returns and both No1/No2 slots are present.
static int main_menu_require_two_controller_slots(int preserve_match_ui) {
  uint32_t connected = pes_controller_native_hid_connected_mask();
  if ((connected & 3u) == 3u)
    return 1;

  HidLaControllerSupportArg arg;
  hidLaCreateControllerSupportArg(&arg);
  arg.hdr.player_count_min = 2;
  arg.hdr.player_count_max = 2;
  arg.hdr.enable_take_over_connection = 1;
  arg.hdr.enable_left_justify = 1;
  // Permit a paired Joy-Con set for either player, while still requiring two
  // player slots.  Single-mode Joy-Con remains available for each slot.
  arg.hdr.enable_permit_joy_dual = 1;
  arg.hdr.enable_single_mode = 0;
  arg.hdr.enable_identification_color = 1;
  arg.identification_color[0] = (HidLaControllerSupportArgColor){0x18, 0x62,
                                                                  0xff, 0xff};
  arg.identification_color[1] = (HidLaControllerSupportArgColor){0xff, 0x38,
                                                                  0x38, 0xff};

  HidLaControllerSupportResultInfo result = {0};
  const Result rc = hidLaShowControllerSupport(&result, &arg);
  connected = pes_controller_native_hid_connected_mask();
  // The input-poll thread may not have sampled the new Npad assignments yet;
  // the applet result is authoritative at this boundary and prevents a
  // successful two-player pairing from being rejected for one stale frame.
  if (result.player_count >= 2) {
    connected |= 3u;
    pes_controller_native_hid_connection_update(connected);
  }
  if (!preserve_match_ui) {
    __atomic_store_n(&main_menu_controller_active, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                     __ATOMIC_RELEASE);
    main_menu_apply_focus(2);
  }
  debugPrintf("UE4 menu: native Change Grip/Order returned rc=%08x players=%d "
              "selected=%u HID=0x%x recovery=%d\n",
              rc, (int)result.player_count, result.selected_id, connected,
              preserve_match_ui != 0);
  return (connected & 3u) == 3u;
}

// Start the proven TutorialMatch bootstrap after the custom selector has
// committed both teams.  This runs on the game/frontend thread (from the
// Pad::Update hook), not from the HID polling thread where the selector reads
// controller edges.
#include "player_commentary_roster_runtime.inc"

static int main_menu_start_two_player_match(void) {
  player_commentary_roster_invalidate();
  if (!main_menu_require_two_controller_slots(
          competition_frontend_state() == COMPETITION_FRONTEND_CUP_BRACKET))
    return 0;
  void *listener = exhibition_flow_listener_instance
                       ? *exhibition_flow_listener_instance
                       : NULL;
  if (!listener || !exhibition_flow_direct_set)
    return 0;
  const uint32_t connected = pes_controller_native_hid_connected_mask();
  local_rematch_session = !competition_frontend_cup_match_active() &&
      !competition_frontend_league_match_active() && !ml_frontend_match_active() &&
      !manager_dummy_plan_editor();
  const int bootstrap_hub =
      __atomic_load_n(&main_menu_2p_prematch_bootstrap_mode,
                      __ATOMIC_ACQUIRE) == MAIN_MENU_2P_PREMATCH_BOOT_HUB;
  __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
  exhibition_gameplan_begin_prematch();
  __atomic_store_n(&exhibition_hub_squad_state,0u,__ATOMIC_RELEASE);
  exhibition_discard_pre_strategy_squad_snapshot();
  exhibition_condition_initialized = 0u;
  native_pad_lab_reset();
  __atomic_store_n(&main_menu_2p_transition_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_transition_kind,
                   MAIN_MENU_2P_TRANSITION_LOADING, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_autostart, bootstrap_hub ? 0 : 1,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_two_player, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_requested, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_session_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_searching_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_team_select_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_plan_ready, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_controller_active, 0, __ATOMIC_RELEASE);
  static const char tutorial_flow[] = "MyClub/TutorialMatch";
  exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                             tutorial_flow);
  debugPrintf("native 2P lab: armed custom teams HOME=%u AWAY=%u HID=0x%x "
              "prematch=%d\n",
              __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE),
              __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE),
              connected, bootstrap_hub);
  return 1;
}

// Exhibition uses the same TutorialMatch data bootstrap as the 2P lab, but
// only P1 owns a physical pad and the opponent is COM.  Keeping this arm
// separate avoids invoking the two-slot Change Grip applet for a normal
// single-controller Exhibition session.
static int main_menu_start_exhibition_match(void) {
  player_commentary_roster_invalidate();
  void *listener = exhibition_flow_listener_instance
                       ? *exhibition_flow_listener_instance
                       : NULL;
  if (!listener || !exhibition_flow_direct_set)
    return 0;

#if PES_MINI_SOCCER_EXPERIMENT
  /* A reused TutorialMatch object still starts a new native admission map. */
  if (mini_soccer_active()) {
    mini_soccer_players_prepare_match();
    mini_soccer_pitch_reset_scene();
  }
#endif
  local_rematch_session = !competition_frontend_cup_match_active() &&
      !competition_frontend_league_match_active() && !ml_frontend_match_active() &&
      !manager_dummy_plan_editor();

  __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
  exhibition_gameplan_begin_prematch();
  __atomic_store_n(&exhibition_hub_squad_state,0u,__ATOMIC_RELEASE);
  exhibition_discard_pre_strategy_squad_snapshot();
  exhibition_condition_initialized = 0u;
  native_pad_lab_reset();
  __atomic_store_n(&main_menu_2p_transition_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_transition_kind,
                   MAIN_MENU_2P_TRANSITION_LOADING, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_autostart, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_two_player, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_requested, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_session_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_searching_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_team_select_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_plan_ready, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                   MAIN_MENU_2P_PREMATCH_BOOT_HUB, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_exhibition_mode, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_controller_active, 0, __ATOMIC_RELEASE);
  static const char tutorial_flow[] = "MyClub/TutorialMatch";
  exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                             tutorial_flow);
  debugPrintf("native Exhibition: armed custom teams HOME=%u COM=%u\n",
              __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE),
              __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE));
  return 1;
}

static void main_menu_2p_team_selector_process_pending(void) {
  if (__atomic_exchange_n(&main_menu_2p_team_selector_close_pending, 0,
                          __ATOMIC_ACQ_REL)) {
    main_menu_2p_team_selector_close();
    return;
  }
  if (!__atomic_exchange_n(&main_menu_2p_team_selector_start_pending, 0,
                           __ATOMIC_ACQ_REL))
    return;
  const int exhibition_mode =
      __atomic_load_n(&main_menu_2p_team_selector_exhibition_mode,
                      __ATOMIC_ACQUIRE) != 0;
  const int started = exhibition_mode ? main_menu_start_exhibition_match()
                                      : main_menu_start_two_player_match();
  if (!started) {
    // Keep the user on the selector if the frontend listener is not ready or
    // a controller disappeared between the final confirm and this tick.
    __atomic_store_n(&main_menu_2p_team_selector_active, 1,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_controller_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_transition_active, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_transition_kind,
                     MAIN_MENU_2P_TRANSITION_NONE, __ATOMIC_RELEASE);
    debugPrintf("native %s selector start deferred\n",
                exhibition_mode ? "Exhibition" : "2P lab");
  }
}

static int local_rematch_apply_plans(void) {
  if (!exhibition_gameplan_prepare_matchplan()) return 0;
  if (!exhibition_capture_pre_strategy_squad_snapshot()) return 0;
  if (prematch_gameplan_restore(0, &local_rematch_plan[0]) &&
      prematch_gameplan_restore(1, &local_rematch_plan[1])) {
    exhibition_discard_pre_strategy_squad_snapshot();
    return 1;
  }
  exhibition_restore_pre_strategy_squad_snapshot();
  exhibition_save_matchplan_sides(3u);
  exhibition_discard_pre_strategy_squad_snapshot();
  debugPrintf("local-rematch: plan restore failed; retained setup hub\n");
  return 0;
}

/* SearchWindow's post-update is the admission point: native task records and
 * team initialization have completed, rather than merely being queued by
 * TutorialMatch. Do this once per fresh host, before exposing its lineup. */
static void exhibition_prematch_hub_admit(void) {
  if (!__atomic_load_n(&main_menu_2p_prematch_hub_active,__ATOMIC_ACQUIRE) ||
      __atomic_load_n(&exhibition_hub_squad_state,__ATOMIC_ACQUIRE)) return;
  int restored=1;
  const int rematch=local_rematch_booting!=0;
  if (!exhibition_gameplan_prepare_matchplan()) {
    __atomic_store_n(&exhibition_hub_squad_state,2u,__ATOMIC_RELEASE);
    __atomic_store_n(&local_rematch_handoff_cover,0u,__ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_transition_active,0u,__ATOMIC_RELEASE);
    local_rematch_booting=0;
    scene_runtime_note("prematch","v62 native host ready but squad conversion failed; hub retained");
    return;
  }
  if (rematch) restored=local_rematch_apply_plans();
  local_rematch_booting=0;
  main_menu_2p_prematch_hub_cache_lineups();
  __atomic_store_n(&exhibition_hub_squad_state,1u,__ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_transition_active,0u,__ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_transition_kind,MAIN_MENU_2P_TRANSITION_NONE,__ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_controller_active,0u,__ATOMIC_RELEASE);
  __atomic_store_n(&local_rematch_handoff_cover,0u,__ATOMIC_RELEASE);
  char note[128];snprintf(note,sizeof(note),"v62 host admitted: XI=%u/%u bench=%u/%u rematch=%d restored=%d",
      main_menu_2p_prematch_lineup_count[0],main_menu_2p_prematch_lineup_count[1],
      exhibition_gameplan_sides[0].bench_count,exhibition_gameplan_sides[1].bench_count,rematch,restored);
  scene_runtime_note("prematch",note);
  if (rematch && restored)
    __atomic_store_n(&main_menu_2p_prematch_hub_input_pending,3u,__ATOMIC_RELEASE);
}

static void main_menu_2p_prematch_hub_process_pending(void) {
  if (__atomic_exchange_n(&main_menu_2p_native_uniform_close_pending, 0,
                          __ATOMIC_ACQ_REL))
    main_menu_2p_native_uniform_close();

  const uint32_t sync_delay = __atomic_load_n(
      &main_menu_2p_native_uniform_sync_delay, __ATOMIC_ACQUIRE);
  if (sync_delay &&
      !__atomic_load_n(&main_menu_2p_native_uniform_closing,
                       __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&main_menu_2p_native_uniform_window,
                      __ATOMIC_ACQUIRE)) {
    const uint32_t remaining = sync_delay - 1u;
    __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, remaining,
                     __ATOMIC_RELEASE);
    if (!remaining) {
      main_menu_2p_native_uniform_select(0);
      main_menu_2p_native_uniform_select(1);
    }
  }

  main_menu_2p_native_uniform_track_init();
  if (native_office_plan_editor() && pes_controller_2p_prematch_hub_active() &&
      !pes_controller_custom_prematch_gameplan_active()) {
    /* Pad::Update can run before SearchWindow has admitted the new native
     * squads. Let its completed-record gate prepare/restore exactly once;
     * opening early can read the previous office session's players. */
    const uint32_t squad_state = __atomic_load_n(
        &exhibition_hub_squad_state, __ATOMIC_ACQUIRE);
    if (!squad_state) return;
    /* Reuse the admitted squad/editor, but never expose Kick Off. A rejected
     * admission returns to the owning office instead of retrying stale data. */
    if (squad_state != 1u || !exhibition_gameplan_open_custom()) {
      if (manager_dummy_plan_editor()) manager_dummy_plan_error();
      else ml_frontend_plan_error();
      __atomic_store_n(&main_menu_2p_selector_postbootstrap_host, 1u, __ATOMIC_RELEASE);
      main_menu_2p_team_selector_close();
    }
    return;
  }
  /* Pad::Update keeps ticking while the live Pause child is idle/hidden.
   * Held gestures need that frame clock, not another native UI event. The
   * child hook owns initialization and visibility only; consume input here
   * for both pre-match and live editors, once through the shared route. */
  exhibition_gameplan_process_pending();

  const uint32_t kit_action = __atomic_exchange_n(
      &main_menu_2p_prematch_kit_input_pending, 0, __ATOMIC_ACQ_REL);
  if (kit_action && pes_controller_2p_prematch_hub_active() &&
      pes_controller_2p_prematch_hub_page() ==
          MAIN_MENU_2P_PREMATCH_PAGE_KITS) {
    const uint32_t side = (kit_action - 1u) / 2u;
    const int direction = (kit_action & 1u) ? -1 : 1;
    exhibition_gameplan_change_uniform(side, direction);
    main_menu_2p_uniform_preview_load(side);
  }

  const uint32_t action = __atomic_exchange_n(
      &main_menu_2p_prematch_hub_input_pending, 0, __ATOMIC_ACQ_REL);
  if (!action || !pes_controller_2p_prematch_hub_active())
    return;

  if (action == 1) {
    __atomic_store_n(&main_menu_2p_prematch_hub_page,
                     MAIN_MENU_2P_PREMATCH_PAGE_STADIUM, __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_prematch_hub_page_focus, 0,
                     __ATOMIC_RELEASE);
    main_menu_2p_prematch_hub_input_armed[0] = 0;
    return;
  }
  if (action == 2) {
    exhibition_gameplan_refresh_uniform_choices();
    __atomic_store_n(&main_menu_2p_prematch_kit_editing, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_prematch_hub_page,
                     MAIN_MENU_2P_PREMATCH_PAGE_KITS, __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_prematch_hub_page_focus, 0,
                     __ATOMIC_RELEASE);
    // The stock child briefly exposes its team-change helper and depends on a
    // 3D material context that this custom host does not own. Read the stock
    // transparent 128x128 jersey thumbnails directly instead.
    main_menu_2p_uniform_preview_clear_pending();
    main_menu_2p_uniform_preview_load(0);
    main_menu_2p_uniform_preview_load(1);
    main_menu_2p_prematch_hub_input_armed[0] = 0;
    return;
  }
  if (action == 5 && !competition_frontend_cup_match_active() &&
      !competition_frontend_league_match_active()) {
    exhibition_open_match_settings(exhibition_search_window);
    exhibition_popup_focus_index = 0;
    return;
  }
  const int game_plan = action == 4;
  if (game_plan) {
#if PES_MINI_SOCCER_EXPERIMENT
    if (mini_soccer_active()) {
      main_menu_info_open(MAIN_MENU_INFO_MINI_SOCCER);
      return;
    }
#endif
    main_menu_2p_native_uniform_close();
    exhibition_gameplan_open_custom();
    return;
  }
  if (action != 3)
    return;
  if (native_office_plan_editor()) return; /* No fixture exists in the office. */

  void *listener = exhibition_flow_listener_instance
                       ? *exhibition_flow_listener_instance
                       : NULL;
  if (!listener || !exhibition_flow_direct_set)
    return;
  static const char strategy_flow[] = "MyClub/Match/MenuMatchMenu";
  /* The accepted reload resumes after the already-frozen squad transaction.
   * Do not run SaveSquad twice or regenerate carriers for the same Play. */
  if (player_commentary_roster_resume_pending()) {
    if (!player_commentary_roster_play_gate()) return;
    goto start_strategy;
  }
  /* Direct hub Play and Game Plan use the same idempotent preparation.
   * In particular, fresh/rematch squads need native load + hydration before
   * the commentary snapshot is allowed to inspect their identities. */
  if (!exhibition_gameplan_prepare_matchplan()) {
    scene_runtime_note("prematch", "MatchPlan not ready; setup retained");
    return;
  }
  main_menu_2p_native_uniform_close();
  // Freeze every custom hub choice before Strategy runs its stock loader.
  // SaveSquadDataToMatchPlanData is side-scoped, so both owners must be
  // committed explicitly for substitutions and tactics to survive kickoff.
  __atomic_store_n(&exhibition_match_settings_armed, 1u, __ATOMIC_RELEASE);
  if (!exhibition_capture_pre_strategy_squad_snapshot()) {
    scene_runtime_note("prematch", "squad transaction unavailable; setup retained");
    return;
  }
  if (!exhibition_rebase_prepared_matchplan()) {
    scene_runtime_note("prematch", "v65 selected squad commit refused; setup retained");
    return;
  }
  exhibition_apply_cpu_level(
      __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE), NULL);
  exhibition_apply_match_settings(NULL);
  exhibition_apply_selected_uniforms(NULL);
  if (!player_commentary_roster_play_gate()) return;
start_strategy:
  if (!game_plan) {
    __atomic_store_n(&kickoff_loading_armed, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_transition_active, 1,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&main_menu_2p_transition_kind,
                     MAIN_MENU_2P_TRANSITION_VS, __ATOMIC_RELEASE);
  }
  __atomic_store_n(&main_menu_2p_prematch_hub_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_searching_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_team_select_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_strategy_action,
                   EXHIBITION_STRATEGY_START,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_strategy_pending, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_autostart, 1,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_return_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  exhibition_flow_direct_set((unsigned char *)listener + 0x118,
                             strategy_flow);
  debugPrintf("native 2P prematch: Kick Off -> Strategy\n");
}

// Called from the game-thread Pad::Update hook rather than the HID polling
// thread.  hidLaShowControllerSupport is a synchronous frontend transition,
// so keeping it on the thread that owns the running match avoids racing the
// UE4 input/window state.  A cancelled/under-populated applet result leaves
// the flag set and is reopened on the next frame; the match therefore cannot
// resume until both No1 and No2 are present.
static int native_two_player_recovery_tick(void) {
  if (!__atomic_load_n(&native_gamepad_lab_active, __ATOMIC_ACQUIRE) ||
      !__atomic_load_n(&native_gamepad_lab_two_player, __ATOMIC_ACQUIRE))
    return 0;
  const uint32_t connected =
      __atomic_load_n(&native_hid_connected_mask, __ATOMIC_ACQUIRE);
  if ((connected & 3u) == 3u) {
    __atomic_store_n(&native_two_player_recovery_pending, 0,
                     __ATOMIC_RELEASE);
    return 0;
  }
  if (!__atomic_load_n(&native_two_player_recovery_pending,
                       __ATOMIC_ACQUIRE))
    return 0;

  debugPrintf("native 2P recovery: controller slot missing HID=0x%x; "
              "opening Change Grip/Order\n",
              connected);
  const int recovered = main_menu_require_two_controller_slots(1);
  if (recovered) {
    __atomic_store_n(&native_two_player_recovery_pending, 0,
                     __ATOMIC_RELEASE);
    debugPrintf("native 2P recovery: both controller slots restored\n");
  } else {
    // Keep this armed so Back/cancel cannot fall through to gameplay.  The
    // next Pad::Update opens the native applet again until two slots exist.
    __atomic_store_n(&native_two_player_recovery_pending, 1,
                     __ATOMIC_RELEASE);
    debugPrintf("native 2P recovery: still waiting for No1+No2\n");
  }
  return 1;
}

static void main_menu_manager_name_input(void) {
  SwkbdConfig keyboard;
  char name[64] = {0};
  if (R_FAILED(swkbdCreate(&keyboard, 0))) {
    competition_frontend_manager_name_result(NULL);
    return;
  }
  swkbdConfigMakePresetDefault(&keyboard);
  swkbdConfigSetType(&keyboard, SwkbdType_QWERTY);
  const int online_dummy=competition_frontend_state()==COMPETITION_FRONTEND_MANAGER_DUMMY;
  swkbdConfigSetHeaderText(&keyboard, online_dummy ? manager_client_input_label() : "MANAGER NAME");
  const int password=online_dummy && manager_client_input_password();
  const int promotion=online_dummy && manager_client_input_promotion();
  if(password)swkbdConfigSetPasswordFlag(&keyboard,1);
  swkbdConfigSetGuideText(&keyboard,promotion ? "Promotion code: letters and numbers; hyphens optional" : password ? "8 characters minimum" : "Team name or User ID");
  swkbdConfigSetStringLenMin(&keyboard, 1);
  swkbdConfigSetStringLenMax(&keyboard,password || promotion ? 63u : ML_NAME_SIZE-1u);
  swkbdConfigSetInitialText(&keyboard, online_dummy ? manager_client_name() : ml_frontend_manager_name());
  const Result result = swkbdShow(&keyboard, name, sizeof(name));
  swkbdClose(&keyboard);
  competition_frontend_manager_name_result(R_SUCCEEDED(result) ? name : NULL);
  volatile char *wipe=name;for(size_t i=0;i<sizeof(name);i++)wipe[i]=0;
}

/* MyClubMain::SetupWindow has completed before this is called. Native child
 * nodes are optional for our custom frontend, so release the old result even
 * when a reused window has no stock page_0/root to repaint. */
static void local_rematch_finish_exit(void) {
  if (!local_rematch_request) return;
  local_rematch_booting = 0;
  local_rematch_wait_noted = 0;
  __atomic_store_n(&exhibition_requested,0,__ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_searching_active,0,__ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_team_select_active,0,__ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_search_refresh_pending,0,__ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_return_to_selector,0,__ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_strategy_pending,0,__ATOMIC_RELEASE);
  exhibition_search_window = NULL;
  live_gameplan_window = NULL;
  live_gameplan_open_requested = 0;
  __atomic_store_n(&live_gameplan_returning_to_pause,0,__ATOMIC_RELEASE);
  __atomic_store_n(&match_result_surface,MATCH_RESULT_SURFACE_NONE,__ATOMIC_RELEASE);
  __atomic_store_n(&match_result_page,MATCH_RESULT_PAGE_NONE,__ATOMIC_RELEASE);
  __atomic_store_n(&match_result_skin_ready,0,__ATOMIC_RELEASE);
  __atomic_store_n(&match_result_handoff_tick,0,__ATOMIC_RELEASE);
  __atomic_store_n(&match_result_action_tick,0,__ATOMIC_RELEASE);
  __atomic_store_n(&match_result_cover_tick,0,__ATOMIC_RELEASE);
  __atomic_store_n(&match_result_exit_requested,0,__ATOMIC_RELEASE);
  __atomic_store_n(&pause_top_menu_transition_tick,0,__ATOMIC_RELEASE);
  __atomic_store_n(&pause_editor_transition_tick,0,__ATOMIC_RELEASE);
  __atomic_store_n(&kickoff_loading_armed,0,__ATOMIC_RELEASE);
  match_result_window = NULL;
  local_rematch_menu_ready = 1;
  scene_runtime_note("local rematch","native frontend ready; old result retired");
}

/* DirectSet appends to the native queue; it does not synchronously enter the
 * destination. SetupWindow can finish while the previous transition still
 * owns its fade. Its completion destroys the entire queue, including anything
 * appended then. Only admit our next action after native MAIN_STEP_NEXT_FLOW
 * and an empty queue; never mutate the native step or queue to manufacture it.
 * These offsets are checked against FlowTransition::Main at installation. */
static int local_rematch_flow_idle(void) {
  if (!local_rematch_transition_abi_ok) return 0;
  const unsigned char *listener = exhibition_flow_listener_instance
      ? *exhibition_flow_listener_instance : NULL;
  if (!listener || !exhibition_flow_direct_set) return 0;
  const unsigned char *transition = listener + 0x118;
  uint32_t step;
  uintptr_t begin, end;
  memcpy(&step, transition + 8, sizeof(step));
  memcpy(&begin, transition + 0x40, sizeof(begin));
  memcpy(&end, transition + 0x48, sizeof(end));
  return step == 0 && begin == end;
}

static int local_rematch_process_pending(void) {
  if (local_rematch_request && local_rematch_menu_ready &&
      __atomic_load_n(&main_menu_controller_active,__ATOMIC_ACQUIRE)) {
    if (!local_rematch_flow_idle()) {
      if (!local_rematch_wait_noted) {
        local_rematch_wait_noted = 1;
        scene_runtime_note("local rematch","waiting for native transition idle");
      }
      return 1;
    }
    const uint32_t request = local_rematch_request;
    local_rematch_request = local_rematch_menu_ready = 0;
    local_rematch_wait_noted = 0;
    if (local_rematch_allowed()) {
      if (request == LOCAL_REMATCH_SELECT) {
        uint32_t select_mode = local_rematch_two_player
            ? COMPETITION_ACTION_TWO_PLAYER : COMPETITION_ACTION_EXHIBITION;
#if PES_MINI_SOCCER_EXPERIMENT
        if (mini_soccer_active()) select_mode = COMPETITION_ACTION_MINI_SOCCER;
#endif
        main_menu_activate_match_mode(select_mode);
        __atomic_store_n(&local_rematch_handoff_cover,0u,__ATOMIC_RELEASE);
        __atomic_store_n(&local_rematch_valid, 0, __ATOMIC_RELEASE);
        scene_runtime_note("local rematch","select team dispatched on new frontend");
      } else {
        __atomic_store_n(&exhibition_home_team_id, local_rematch_plan[0].team_id,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_away_team_id, local_rematch_plan[1].team_id,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&exhibition_settings_hub_mode, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                         MAIN_MENU_2P_PREMATCH_BOOT_HUB, __ATOMIC_RELEASE);
        local_rematch_booting = local_rematch_two_player
            ? main_menu_start_two_player_match() : main_menu_start_exhibition_match();
        if (!local_rematch_booting) {
          __atomic_store_n(&local_rematch_handoff_cover,0u,__ATOMIC_RELEASE);
          __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                           MAIN_MENU_2P_PREMATCH_BOOT_NONE,__ATOMIC_RELEASE);
          scene_runtime_note("local rematch","bootstrap unavailable; menu retained");
        } else {
          scene_runtime_note("local rematch","new match bootstrap dispatched");
        }
      }
      return 1;
    }
    __atomic_store_n(&local_rematch_handoff_cover,0u,__ATOMIC_RELEASE);
  }
  return 0;
}

void pes_main_menu_pad_axes(float x, float y) {
  const int16_t sx=(int16_t)(x*32767.f),sy=(int16_t)(y*32767.f);
  const uint32_t axes=(uint32_t)(uint16_t)sx|((uint32_t)(uint16_t)sy<<16);
  __atomic_store_n(&main_menu_screen_axes,axes,__ATOMIC_RELEASE);
}
void pes_main_menu_pad_event(uint32_t buttons, uint32_t previous_buttons) {
  static NxManagerDevShortcut dev_shortcut;
  /* Network completion and TEST-clock polling must progress while the loading
   * cover blocks controller input. In particular, the clock cover is released
   * by the frontend tick itself, rather than by the HTTP worker. */
  if (competition_frontend_active()) {
    const uint64_t now=armTicksToNs(armGetSystemTick())/1000000u;
    ml_frontend_tick(now);
    competition_frontend_tick(now);
  }
  const int dev_eligible=__atomic_load_n(&main_menu_controller_active,__ATOMIC_ACQUIRE) &&
      !competition_frontend_active() && !nx_loading_active() &&
      __atomic_load_n(&main_menu_info_popup,__ATOMIC_ACQUIRE)==MAIN_MENU_INFO_CLOSED &&
      !__atomic_load_n(&main_menu_video_settings_open,__ATOMIC_ACQUIRE) &&
      !pes_controller_start_prompt(NULL,NULL);
  int dev=nx_manager_dev_shortcut(&dev_shortcut,buttons,dev_eligible,main_menu_focus_now_ms());
  if(dev){if(dev==2){competition_frontend_open_manager_dev();competition_frontend_discard_input(buttons);}return;}
  if(nx_loading_active()){competition_frontend_discard_input(buttons);return;}
  if (local_rematch_process_pending()) return;
  /* A can arrive through the touch/menu bridge one frame before the raw pad
   * sample.  Drain an action produced by that bridge before checking the
   * native controller gate, otherwise Exhibition/2P falls through to the
   * rebuilt main page instead of opening its selector. */
  const uint32_t queued_action = competition_frontend_take_action();
  if (queued_action == COMPETITION_ACTION_MANAGER_NAME) {
    main_menu_manager_name_input();
    return;
  }
  if (queued_action == COMPETITION_ACTION_EXHIBITION ||
      queued_action == COMPETITION_ACTION_TWO_PLAYER
#if PES_MINI_SOCCER_EXPERIMENT
      || queued_action == COMPETITION_ACTION_MINI_SOCCER
#endif
      ) {
    main_menu_activate_match_mode(queued_action);
    return;
  }
  if (queued_action == COMPETITION_ACTION_CUP_FIXTURE) {
    main_menu_activate_cup_fixture();
    return;
  }
  if (queued_action == COMPETITION_ACTION_MANAGER_PLAN) {
    main_menu_activate_manager_plan();
    return;
  }
  if (queued_action == COMPETITION_ACTION_LEAGUE_FIXTURE) {
    main_menu_activate_league_fixture();
    return;
  }
  if (!__atomic_load_n(&main_menu_controller_active, __ATOMIC_ACQUIRE))
    return;

  if (competition_frontend_active()) {
    const uint32_t menu_axes=__atomic_load_n(&main_menu_screen_axes,__ATOMIC_ACQUIRE);
    competition_frontend_axis_event(buttons,previous_buttons,
        (int16_t)menu_axes,(int16_t)(menu_axes>>16),
        armTicksToNs(armGetSystemTick())/1000000u);
    const uint32_t action = competition_frontend_take_action();
    if (action == COMPETITION_ACTION_MANAGER_NAME) {
      main_menu_manager_name_input();
      return;
    }
    if (action == COMPETITION_ACTION_EXHIBITION ||
        action == COMPETITION_ACTION_TWO_PLAYER
#if PES_MINI_SOCCER_EXPERIMENT
        || action == COMPETITION_ACTION_MINI_SOCCER
#endif
        )
      main_menu_activate_match_mode(action);
    else if (action == COMPETITION_ACTION_CUP_FIXTURE)
      main_menu_activate_cup_fixture();
    else if (action == COMPETITION_ACTION_LEAGUE_FIXTURE)
      main_menu_activate_league_fixture();
    else if (action == COMPETITION_ACTION_MANAGER_PLAN)
      main_menu_activate_manager_plan();
    if (competition_frontend_take_controller_gate_request() &&
        competition_frontend_cup_required_controller_mask() == 3u)
      main_menu_require_two_controller_slots(1);
    return;
  }

  // Do not let the first start-screen A fall through to tile zero when the
  // native main window is already constructed behind the launch prompt.
  if (pes_controller_start_prompt(NULL, NULL) &&
      (buttons & (1u << 1)) && !(previous_buttons & (1u << 1)))
    return;

  if (__atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
      MAIN_MENU_INFO_CLOSED)
    return;

  if (__atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE)) {
    const uint32_t apply_held = (buttons & (1u << 3)) != 0;
    if (buttons & (1u << 5)) { main_menu_info_open(MAIN_MENU_INFO_PLAYLIST); return; }
    if (apply_held) {
      if (!main_menu_video_apply_held)
        main_menu_video_apply_current();
      main_menu_video_apply_held = 1;
      main_menu_video_focus_direction = 0;
      return;
    }
    main_menu_video_apply_held = 0;

    uint32_t direction = 0;
    if (buttons & (1u << 10))
      direction = 1;
    else if (buttons & (1u << 11))
      direction = 2;
    else if (buttons & (1u << 12))
      direction = 3;
    else if (buttons & (1u << 13))
      direction = 4;
    const uint64_t now = main_menu_focus_now_ms();
    if (!direction) {
      main_menu_video_focus_direction = 0;
      return;
    }
    // Custom-overlay buttons are deliberately removed from native pad state,
    // so the game's previous_buttons cannot be used for edge detection here.
    const int pressed = direction != main_menu_video_focus_direction;
    if (direction != main_menu_video_focus_direction) {
      main_menu_video_focus_direction = direction;
      main_menu_video_focus_started_ms = now;
      main_menu_video_focus_repeat_ms = now;
    } else if (!pressed && now - main_menu_video_focus_started_ms < 300) {
      return;
    } else if (!pressed && now - main_menu_video_focus_repeat_ms < 120) {
      return;
    }
    main_menu_video_focus_repeat_ms = now;
    if (direction == 1 && main_menu_video_focus_index > 0)
      main_menu_video_focus_index--;
    else if (direction == 2 && main_menu_video_focus_index < 2)
      main_menu_video_focus_index++;
    else if (direction == 3 || direction == 4)
      main_menu_video_adjust(direction == 3 ? -1 : 1);
    return;
  }

  if (!main_menu_focus_painted)
    main_menu_apply_focus(main_menu_focus_index);

  uint32_t direction = 0;
  if (buttons & (1u << 10))
    direction = 1; // up
  else if (buttons & (1u << 11))
    direction = 2; // down
  else if (buttons & (1u << 12))
    direction = 3; // left
  else if (buttons & (1u << 13))
    direction = 4; // right

  const uint64_t now = main_menu_focus_now_ms();
  if (!direction) {
    main_menu_focus_direction = 0;
    return;
  }

  const int pressed = (buttons & (1u << (direction + 9))) != 0 &&
                      !(previous_buttons & (1u << (direction + 9)));
  if (direction != main_menu_focus_direction) {
    main_menu_focus_direction = direction;
    main_menu_focus_started_ms = now;
    main_menu_focus_repeat_ms = now;
  } else if (!pressed && now - main_menu_focus_started_ms < 300) {
    return;
  } else if (!pressed && now - main_menu_focus_repeat_ms < 120) {
    return;
  }

  main_menu_focus_repeat_ms = now;
  uint32_t visual = main_menu_native_to_visual(main_menu_focus_index);
  if ((direction == 1 || direction == 3) && visual > 0u)
    visual--;
  else if ((direction == 2 || direction == 4) && visual + 1u < NX_MAIN_MENU_COUNT)
    visual++;
  const uint32_t next = main_menu_visual_to_native(visual);
  if (next != main_menu_focus_index)
    main_menu_apply_focus(next);
}

void pes_main_menu_simplify(void *window) {
  static int logged;
#if PES_MINI_SOCCER_EXPERIMENT
  /* Rematch travels through the native menu before dispatching its queued
   * fixture. A deliberate return to the menu ends the 6v6 scope instead. */
  if (!local_rematch_request) mini_soccer_end();
#endif
  local_rematch_session = 0;
  main_menu_match_page = NULL;
  /* Re-entering the native Match page is the frontend session boundary. */
  competition_frontend_finish_close();
  // A return to the Match menu is the session boundary for both the lab and
  // Exhibition's native bridge. Clear set-piece/gauge state before disabling
  // the bridge so no trajectory or charge can leak into the next match.
  native_pad_lab_reset();
  main_menu_2p_uniform_preview_clear_pending();
  if (!window || !exhibition_window_get_window ||
      !exhibition_node_set_visible)
    return;

  __atomic_store_n(&main_menu_graphics_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_autostart, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_two_player, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_start_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_team_selector_close_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_hub_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_hub_input_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_kit_input_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_close_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_window, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_closing, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_sync_delay, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_complete, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_native_uniform_init_ticks, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                   MAIN_MENU_2P_PREMATCH_BOOT_NONE, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_prematch_return_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_selector_postbootstrap_host, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&native_two_player_recovery_pending, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_info_popup, MAIN_MENU_INFO_CLOSED,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_controller_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_match_settings_armed, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&stadium_shadow_budget_requested, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_hub_mode, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_postmatch_custom_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_postmatch_custom_action, 0, __ATOMIC_RELEASE);
  match_postmatch_window = NULL;

  local_rematch_finish_exit();
  void *root = exhibition_window_get_window(window);
  if (!root)
    return;

  // Keep the stock 2x2 Match grid and relabel all four choices. Exhibition
  // retains its proven handler; tile 2 is an isolated two-controller lab.
  void *tab_strip = exhibition_find_root_node(root, "p_tab");
  void *match_page = exhibition_find_root_node(root, "page_0");
  main_menu_match_page = match_page;
  if (tab_strip)
    exhibition_node_set_visible(tab_strip, 0, 2);
  if (match_page) {
    void *tiles[4] = {0};
    main_menu_focus_painted = 0;
    for (uint32_t i = 0; i < 4; i++) {
      char choice_name[] = "choice_0";
      choice_name[7] = (char)('0' + i);
      tiles[i] = exhibition_find_root_node(match_page, choice_name);
      main_menu_tiles[i] = tiles[i];
      if (tiles[i]) {
        exhibition_node_set_visible(tiles[i], 1, 2);
      }
    }
    const uint32_t restore = __atomic_exchange_n(
        &main_menu_restore_focus_pending, 0, __ATOMIC_ACQ_REL);
    main_menu_apply_focus(restore ? restore - 1 : 0);
  }

  for (uint32_t i = 1; i < 4; i++) {
    char page_name[] = "page_0";
    page_name[5] = (char)('0' + i);
    void *page = exhibition_find_root_node(root, page_name);
    if (page)
      exhibition_node_set_visible(page, 0, 2);
  }

  // The unused pages are no longer constructed and swipe navigation is
  // disabled, so always leave the menu on its Match page.
  *(uint32_t *)((unsigned char *)window + 532) = 0;
  __atomic_store_n(&main_menu_2p_transition_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_transition_kind,
                   MAIN_MENU_2P_TRANSITION_NONE, __ATOMIC_RELEASE);
  if (!logged) {
    debugPrintf("UE4 menu: four-tile mode active "
                "root=%p page=%p\n",
                root, match_page);
    logged = 1;
  }
  // The custom cover is released only after the four-tile Match page has
  // actually been rebuilt. Clearing it in the Pause destructor was too early
  // and exposed the stock Pause exit animation for several frames.
  __atomic_store_n(&pause_top_menu_transition_tick, 0, __ATOMIC_RELEASE);
  fixdemo_trophy_end_match();
  competition_frontend_cup_restore_after_match();
  competition_frontend_league_restore_after_match();
  // The queued local request was released at the frontend ownership boundary,
  // independently of whether the optional stock page nodes were present.
}

static _Alignas(4) uint32_t league_portrait_requests[5];

void pes_controller_league_request_scorer_portrait(uint32_t slot,
                                                   uint32_t portrait_id) {
  /* Called by the render thread. It must not poll native files or read the
   * game-thread LRU: eviction there frees the cached PNG. Coalesce per slot. */
  if (slot < 5u && portrait_id)
    __atomic_store_n(&league_portrait_requests[slot], portrait_id, __ATOMIC_RELEASE);
}

static void league_process_portrait_requests(void) {
  uint32_t requests[5], any = 0u;
  for (uint32_t slot = 0; slot < 5u; slot++) {
    requests[slot] = __atomic_exchange_n(&league_portrait_requests[slot], 0u, __ATOMIC_ACQ_REL);
    any |= requests[slot];
  }
  if (!any) return;
  live_gameplan_poll_portraits();
  for (uint32_t slot = 0; slot < 5u; slot++) {
    const uint32_t portrait_id = requests[slot];
    if (!portrait_id) continue;
    int found = 0;
    for (uint32_t i = 0; i < LIVE_PORTRAIT_CACHE_CAPACITY; i++) {
      const PesPrematchGameplanPortraitPng *cached = live_portrait_cache[i];
      if (!cached || cached->portrait_id != portrait_id) continue;
      const size_t size = sizeof(*cached) + cached->byte_count;
      PesPrematchGameplanPortraitPng *copy = malloc(size);
      if (!copy) break;
      memcpy(copy, cached, size);
      free((void *)__atomic_exchange_n(
          &exhibition_gameplan_portrait_pending[0][35u + slot],
          (uintptr_t)copy, __ATOMIC_ACQ_REL));
      found = 1;
      break;
    }
    if (!found) live_gameplan_request_portrait(portrait_id);
  }
}

uintptr_t pes_main_menu_selected_entry(void *window,
                                       const void *touch_info) {
  if (!window || !touch_info)
    return main_menu_selected_resume;

  uint32_t choice = UINT32_MAX;
  memcpy(&choice, (const unsigned char *)touch_info + 8, sizeof(choice));
  if (choice >= 4)
    return main_menu_selected_resume;
  main_menu_activate_choice(choice);
  return 0;
}

static void main_menu_activate_match_mode(uint32_t mode) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (mode == COMPETITION_ACTION_MINI_SOCCER) {
    if (!mini_soccer_begin()) {
      competition_frontend_match_action_failed("MINI SOCCER PACKAGE OR NATIVE SETUP UNAVAILABLE");
      return;
    }
    mini_soccer_players_prepare_match();
    mini_soccer_pitch_reset_scene();
    scene_runtime_note("mini soccer", "experimental 6v6 selected; native admission and pitch hooks ready");
    mode = COMPETITION_ACTION_EXHIBITION;
  } else {
    mini_soccer_end();
  }
#endif
  if (mode == COMPETITION_ACTION_EXHIBITION) {
    // Exhibition now shares the two-panel selector with the local 2P flow,
    // but stages HOME then COM on one controller before entering the hub.
    __atomic_store_n(&main_menu_2p_team_selector_exhibition_mode, 1,
                     __ATOMIC_RELEASE);
    main_menu_2p_team_selector_open();
    competition_frontend_match_action_result(1);
    return;
  }

  if (mode == COMPETITION_ACTION_TWO_PLAYER) {
    /* Keep the custom Match submenu as the visual owner while the native
     * Change Grip/Order applet is open.  Passing preserve_match_ui=1 avoids
     * reactivating the old four-tile page when the applet is cancelled. */
    if (!main_menu_require_two_controller_slots(1)) {
      // B/back from the native applet (or closing it without a second slot)
      // leaves the Match submenu focused on 2P.  Do not arm a partial session
      // and do not fall back to the old custom/touch-only popup.
      debugPrintf("native 2P lab: not armed; two controller slots required\n");
      competition_frontend_match_action_result(0);
      return;
    }
    __atomic_store_n(&main_menu_2p_team_selector_exhibition_mode, 0,
                     __ATOMIC_RELEASE);
    // Keep the stable two-controller gate, then let both pads choose their
    // own league and club before arming TutorialMatch.
    if (!__atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE))
      __atomic_store_n(&exhibition_home_team_id, 108, __ATOMIC_RELEASE);
    if (!__atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE))
      __atomic_store_n(&exhibition_away_team_id, 114, __ATOMIC_RELEASE);
    main_menu_2p_team_selector_open();
    competition_frontend_match_action_result(1);
    return;
  }
}

static void main_menu_activate_cup_fixture(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  mini_soccer_end();
#endif
  uint32_t home = 0, away = 0;
  if (!competition_frontend_cup_match_teams(&home, &away)) {
    competition_frontend_cup_handoff_result(0);
    return;
  }
  __atomic_store_n(&exhibition_home_team_id, home, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_away_team_id, away, __ATOMIC_RELEASE);
  __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
  __atomic_store_n(&exhibition_settings_match_time,
                   competition_frontend_cup_game_time(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_extra_time,
                   competition_frontend_cup_extra_time(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_penalties,
                   competition_frontend_cup_penalty(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_substitutions,
                   competition_frontend_cup_max_substitutions(),
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_injuries,
                   competition_frontend_cup_injuries(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_ball_index,
                   competition_frontend_cup_ball_index(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_var,
                   competition_frontend_cup_var(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_player_condition,
                   competition_frontend_cup_player_condition(), __ATOMIC_RELEASE);
  exhibition_apply_cpu_level(competition_frontend_cup_com_level(), NULL);
  __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                   MAIN_MENU_2P_PREMATCH_BOOT_HUB, __ATOMIC_RELEASE);
  const int two_humans =
      competition_frontend_cup_team_is_human(home) &&
      competition_frontend_cup_team_is_human(away);
  const int started = two_humans ? main_menu_start_two_player_match()
                                 : main_menu_start_exhibition_match();
#ifdef DEBUG_LOG
  if (started) {
    __atomic_store_n(&cup_3d_probe_ending_calls, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&cup_3d_probe_create_calls, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&cup_3d_probe_result_create_calls, 0u,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&cup_3d_probe_demo_edges, 0u, __ATOMIC_RELEASE);
  }
#endif
  competition_frontend_cup_handoff_result(started);
  if (started)
    debugPrintf("cup: match handoff HOME=%u AWAY=%u human-versus-human=%d\n",
                home, away, two_humans);
}

static void main_menu_activate_league_fixture(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  mini_soccer_end();
#endif
  uint32_t home = 0, away = 0;
  if (!competition_frontend_league_match_teams(&home, &away)) {
    competition_frontend_league_handoff_result(0);
    return;
  }
  master_league_plan_restore_pending = ml_frontend_match_active() &&
      home == ml_frontend_career()->settings.club &&
      ml_frontend_career()->current_plan.player_count != 0u;
  __atomic_store_n(&exhibition_home_team_id, home, __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_away_team_id, away, __ATOMIC_RELEASE);
  __atomic_add_fetch(&exhibition_environment_generation,1u,__ATOMIC_ACQ_REL);
  __atomic_store_n(&exhibition_settings_match_time,
                   competition_frontend_cup_game_time(), __ATOMIC_RELEASE);
  /* League phase permits draws; knockout fixtures must produce a winner. */
  const int knockout = competition_frontend_league_match_is_knockout();
  __atomic_store_n(&exhibition_settings_extra_time,
                   knockout ? competition_frontend_league_extra_time() : 0u,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_penalties,
                   knockout ? competition_frontend_league_penalty() : 0u,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_substitutions,
                   competition_frontend_cup_max_substitutions(),
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_injuries,
                   competition_frontend_cup_injuries(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_ball_index,
                   competition_frontend_cup_ball_index(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_var,
                   competition_frontend_cup_var(), __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_settings_player_condition,
                   competition_frontend_cup_player_condition(), __ATOMIC_RELEASE);
  exhibition_apply_cpu_level(competition_frontend_cup_com_level(), NULL);
  __atomic_store_n(&main_menu_2p_prematch_bootstrap_mode,
                   MAIN_MENU_2P_PREMATCH_BOOT_HUB, __ATOMIC_RELEASE);
  const int two_humans =
      competition_frontend_league_team_is_human(home) &&
      competition_frontend_league_team_is_human(away);
  const int started = two_humans ? main_menu_start_two_player_match()
                                 : main_menu_start_exhibition_match();
#ifdef DEBUG_LOG
  if(started && ml_frontend_match_active()) {
    cup_3d_probe_ending_calls=cup_3d_probe_create_calls=cup_3d_probe_result_create_calls=0u;
    debugPrintf("ml-v5-diag: career match handoff home=%u away=%u office-editor=%u\n",home,away,native_office_plan_editor());
  }
#endif
  competition_frontend_league_handoff_result(started);
  if (started)
    debugPrintf("league: match handoff HOME=%u AWAY=%u knockout=%d "
                "human-versus-human=%d\n", home, away, knockout, two_humans);
}

static void main_menu_activate_choice(uint32_t choice) {
  if(choice==NX_MAIN_MENU_ONLINE_NATIVE) {
    competition_frontend_open_online_league();
    return;
  }
  /* The native four-tile page remains the stable entry point.  Match and
   * Modes now open the modular competition frontend; the old native setup
   * paths are reached only after the frontend returns an explicit action. */
  if (choice == 0) {
    competition_frontend_open_match_mode();
    return;
  }

  if (choice == 1) {
    main_menu_info_open(MAIN_MENU_INFO_CREDITS);
    return;
  }

  if (choice == 2) {
    competition_frontend_open_modes();
    return;
  }

  if (choice == 3) {
    main_menu_video_open();
    __atomic_store_n(&main_menu_controller_active, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                     __ATOMIC_RELEASE);
    return;
  }
}

static void *exhibition_find_holder_node(void *holder, const char *name) {
  if (!holder || !name)
    return NULL;
  void **vtable = NULL;
  memcpy(&vtable, holder, sizeof(vtable));
  if (!vtable || !vtable[2])
    return NULL;
  return ((void *(*)(void *, const char *))vtable[2])(holder, name);
}

static uint32_t pes_pause_header_init(void *window) {
  const uint32_t ready = pause_header_init_original(window);
  if (!ready || !exhibition_window_get_window || !pause_duplicate_by_name ||
      !pause_node_get_position || !pause_node_set_position) return ready;
  void *surface = exhibition_window_get_window(window);
  if (!surface) return ready;
  void *holder = (unsigned char *)surface + 0x90;
  void *teams[2] = {pause_duplicate_by_name(holder, "d_teamInfo_0"),
                    pause_duplicate_by_name(holder, "d_teamInfo_1")};
  float positions[2][2] = {{0}};
  if (!teams[0] || !teams[1] || pause_node_get_position(teams[0], positions[0]) < 0 ||
      pause_node_get_position(teams[1], positions[1]) < 0) return ready;
  const float span = positions[1][0] - positions[0][0];
  if (span < 100.0f || span > 4000.0f) {
    debugPrintf("pause-v10: header unexpected span=%f\n", span);
    return ready;
  }
  // Native team cards sit at 20/80 percent. Derive canvas width from their
  // separation instead of assuming docked/handheld or SWF pixel dimensions.
  const float width = span / 0.6f;
  for (uint32_t side = 0; side < 2; ++side) {
    const float direction = side ? -1.0f : 1.0f;
    positions[side][0] -= direction * width * 0.12f;
    pause_node_set_position(teams[side], positions[side]);
    void *team_holder = (unsigned char *)teams[side] + 0x90;
    void *name = exhibition_find_holder_node(team_holder, "teamName");
    float pos[2];
    if (name && pause_node_get_position(name, pos) >= 0) {
      pos[0] += direction * width * 0.19f;
      pos[1] -= width * 0.5625f * 0.13f;
      pause_node_set_position(name, pos);
    }
    void *user = exhibition_find_holder_node(team_holder, "userName");
    if (user && match_node_set_alpha) match_node_set_alpha(user, 0.0f);
  }
  debugPrintf("pause-v10: header repositioned width=%f\n", width);
  return ready;
}

static uint32_t pes_pause_guide_update(void *window, uint32_t pad) {
  const uint32_t result = pause_guide_update_original(window, pad);
  static void *hidden_window;
  static void *ceremony_root_hidden_window;
  if (!window || !exhibition_window_get_window || !match_node_set_alpha) return result;
  // WindowManager publishes the native Next footer to GuideBar's independent
  // GuiBarWindow. Hiding a result window cannot hide this sibling. Resolve only
  // this live footer callback's nodes; ordinary cinematics retain their guide.
  const int ceremony = fixdemo_trophy_ui_active();
  const int hide = ceremony || pes_controller_pause_skin_active() ||
                   live_gameplan_window != NULL;
  if (hide || hidden_window == window) {
    void *surface = exhibition_window_get_window(window);
    if (surface) match_node_set_alpha(surface, hide ? 0.0f : 1.0f);
    hidden_window = hide ? window : NULL;
  }
  if ((ceremony || ceremony_root_hidden_window == window) &&
      match_setplay_get_root) {
    void *root = match_setplay_get_root(window);
    if (root) match_node_set_alpha(root, ceremony ? 0.0f : 1.0f);
    ceremony_root_hidden_window = ceremony ? window : NULL;
  }
  return result;
}

static void exhibition_update_matchmaking_card(void *window, uint32_t side,
                                                uint32_t team_raw) {
  if (!window || side >= 2 || !exhibition_window_get_window ||
      !exhibition_holder_get_duplicate || !exhibition_node_set_visible ||
      !exhibition_text_set_string || !exhibition_emblem_set_team)
    return;

  void *root = exhibition_window_get_window(window);
  void *team_info = exhibition_find_root_node(root, "p_teamInfo");
  if (!team_info)
    return;
  void *card = exhibition_holder_get_duplicate(
      (unsigned char *)team_info + 0x90, side);
  if (!card)
    return;

  exhibition_node_set_visible(card, 1, 2);
  void *holder = (unsigned char *)card + 0x90;
  void *emblem = exhibition_find_holder_node(holder, "headline_emblem");
  void *team_name =
      exhibition_find_holder_node(holder, "headline_teamName");
  void *sub_name = exhibition_find_holder_node(holder, "userName");
  void *points = exhibition_find_holder_node(holder, "numInfo_value");
  if (emblem) {
    const int selected = exhibition_is_valid_team(team_raw);
    exhibition_node_set_visible(emblem, selected, 2);
    if (selected) {
      const uint32_t team_id = exhibition_native_team_id(team_raw);
      exhibition_emblem_set_team(emblem, &team_id, 0, 5, 0, 0);
    }
  }

  unsigned char text[24];
  if (team_name) {
    const int selected = exhibition_is_valid_team(team_raw);
    exhibition_node_set_visible(team_name, selected, 2);
    if (selected) {
      exhibition_make_short_string(text, exhibition_team_name(team_raw));
      exhibition_text_set_string(team_name, text);
    }
  }
  if (sub_name) {
    exhibition_make_short_string(text, side == 0 ? "HOME" : "COM");
    exhibition_text_set_string(sub_name, text);
  }
  if (points)
    exhibition_node_set_visible(points, 0, 2);
}

uintptr_t pes_exhibition_search_post_entry(void *window) {
  if (window &&
      __atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE)) {
    exhibition_search_window = window;
    if (exhibition_search_focus_index >= 6)
      exhibition_search_focus_index = 0;
  }
  int matching_records_ready = 0;
  if (window &&
      __atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE)) {
    const int home_record_ready = exhibition_update_matching_record(
        window, 0,
        __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE));
    const int away_record_ready = exhibition_update_matching_record(
        window, 1,
        __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE));
    matching_records_ready = home_record_ready && away_record_ready;
  }
  if (exhibition_search_update_disp)
    exhibition_search_update_disp(window);

  if (window &&
      __atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE)) {
    const uint32_t matchup_ready = exhibition_matchup_ready();
    const uint32_t touch_request =
        __atomic_exchange_n(&exhibition_search_touch_pending, 0,
                            __ATOMIC_ACQ_REL);
    if (touch_request >= 1 && touch_request <= 2)
      exhibition_open_team_picker(window, touch_request - 1);

    const int explicit_refresh =
        matching_records_ready &&
        __atomic_exchange_n(&exhibition_search_refresh_pending, 0,
                            __ATOMIC_ACQ_REL);
    int initial_refresh = 0;
    if (matching_records_ready && !matchup_ready) {
      const uint32_t ticks = __atomic_load_n(
          &exhibition_search_initial_refresh_ticks, __ATOMIC_ACQUIRE);
      if (ticks) {
        initial_refresh = ticks % 15u == 0;
        __atomic_store_n(&exhibition_search_initial_refresh_ticks, ticks - 1,
                         __ATOMIC_RELEASE);
      }
    } else if (matchup_ready) {
      __atomic_store_n(&exhibition_search_initial_refresh_ticks, 0,
                       __ATOMIC_RELEASE);
    }
    if (explicit_refresh || initial_refresh) {
      if (explicit_refresh)
        exhibition_refresh_selected_tmpdb();
      if (exhibition_search_update_team_info) {
        const uint32_t home = 0;
        const uint32_t away = 1;
        exhibition_search_update_team_info(window, &home);
        exhibition_search_update_team_info(window, &away);
      }
    }
    if (matching_records_ready) exhibition_prematch_hub_admit();
    for (uint32_t key = 0; key < 4; key++) {
      if (exhibition_set_pad_key_kind)
        exhibition_set_pad_key_kind(window, key, 1);
      if (exhibition_set_pad_key_active)
        exhibition_set_pad_key_active(
            window, key, key == 0 ? matchup_ready : 1);
    }
    if (exhibition_set_pad_key_string) {
      // Wrapper-private sentinel resolved by pes_exhibition_string_get_target.
      // This keeps the stock layout while making the action unambiguous.
      exhibition_set_pad_key_string(window, 0, 0x7fff0001);
      exhibition_set_pad_key_string(window, 2, 0x045e00a4);
      exhibition_set_pad_key_string(window, 3, 0x01f9003d);
    }
    exhibition_update_matchmaking_card(
        window, 0,
        __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE));
    exhibition_update_matchmaking_card(
        window, 1,
        __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE));
    exhibition_search_focus_apply(window);
  }
  return exhibition_search_post_resume;
}

// TaskMatchSearchingTraining assumes a fully initialized MyClubUserInfo even
// in its local Training mode. The offline Exhibition bootstrap intentionally
// has no server-backed profile, so GetUserInfo can return null here. Supply a
// valid cobra short string only for the Exhibition session; all stock flows
// continue through the original getter.
uintptr_t pes_exhibition_search_user_name(void *user_info,
                                           const void **name_out) {
  static const _Alignas(8) unsigned char local_name[24] = {
      12, 'P', 'E', 'S', ' ', 'N', 'X', 0,
  };
  const void *name = NULL;
  if (__atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) ||
      !user_info) {
    name = local_name;
  } else if (exhibition_user_info_get_name) {
    name = exhibition_user_info_get_name(user_info);
  }
  if (!name)
    name = local_name;
  if (name_out)
    *name_out = name;
  return exhibition_search_user_name_resume;
}

uintptr_t pes_exhibition_filter_teams_entry(void *selector,
                                            void *team_vector) {
  (void)selector;
  if (team_vector &&
      __atomic_load_n(&exhibition_team_select_active, __ATOMIC_ACQUIRE)) {
    uint32_t *begin = NULL;
    uint32_t *end = NULL;
    memcpy(&begin, team_vector, sizeof(begin));
    memcpy(&end, (unsigned char *)team_vector + 8, sizeof(end));
    if (begin && end && end >= begin && (size_t)(end - begin) < (1u << 20)) {
      uint32_t *out = begin;
      for (uint32_t *it = begin; it != end; ++it) {
        const uint32_t encoded = *it;
        const uint32_t logical =
            exhibition_logical_team_id(encoded >> 14);
        if (exhibition_is_valid_team(logical))
          *out++ = encoded;
      }
      memcpy((unsigned char *)team_vector + 8, &out, sizeof(out));
    }
  }
  return exhibition_filter_teams_resume;
}

// MyClubFlowMatchMenu's constructor creates matchPlan::Data in mode 2 and
// imports tmpdb::Match. Some mobile/tutorial configurations leave that tmpdb
// object empty even though the selected master TeamIds are valid. Build both
// sides directly from CommonWork here, before Strategy's state-0 loader runs,
// then publish the complete plan back to tmpdb::Match for MatchSetup.
static void native_lab_assign_matchplan_pads(void *data) {
  if (!data || !pes_controller_native_pad_lab_two_player() ||
      !exhibition_matchplan_set_pad_port)
    return;
  exhibition_matchplan_set_pad_port(data, 0, 0);
  exhibition_matchplan_set_pad_port(data, 1, 1);
  const uint32_t home = exhibition_matchplan_get_pad_port
                            ? exhibition_matchplan_get_pad_port(data, 0)
                            : UINT32_MAX;
  const uint32_t away = exhibition_matchplan_get_pad_port
                            ? exhibition_matchplan_get_pad_port(data, 1)
                            : UINT32_MAX;
  debugPrintf("native 2P lab: matchPlan pad ownership home=%u away=%u "
              "data=%p HID=0x%x\n",
              home, away, data,
              pes_controller_native_hid_connected_mask());
}

uintptr_t pes_exhibition_strategy_main_entry(void *strategy_flow) {
  if (strategy_flow &&
      __atomic_load_n(&exhibition_strategy_pending, __ATOMIC_ACQUIRE)) {
    uint32_t state;
    memcpy(&state, (unsigned char *)strategy_flow + 540, sizeof(state));
    if (state == 0 &&
        __atomic_exchange_n(&exhibition_strategy_pending, 0,
                            __ATOMIC_ACQ_REL)) {
      __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                       __ATOMIC_RELEASE);
      const uint32_t action = __atomic_load_n(
          &exhibition_strategy_action, __ATOMIC_ACQUIRE);
      const int reuse_plan =
          action == EXHIBITION_STRATEGY_START &&
          __atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE);
      if (reuse_plan &&
          !__atomic_load_n(&exhibition_pre_strategy_squad_snapshot_valid[0],
                           __ATOMIC_ACQUIRE))
        exhibition_capture_pre_strategy_squad_snapshot();
      if (!reuse_plan) {
        void *data = exhibition_matchplan_get_instance
                         ? exhibition_matchplan_get_instance()
                         : NULL;
        if (data && exhibition_set_team &&
            exhibition_matchplan_setup_tmpdb) {
        uint32_t home_raw =
            __atomic_load_n(&exhibition_home_team_id, __ATOMIC_ACQUIRE);
        uint32_t away_raw =
            __atomic_load_n(&exhibition_away_team_id, __ATOMIC_ACQUIRE);
        const ExhibitionMasterRoster *home_roster =
            exhibition_find_roster(home_raw);
        const ExhibitionMasterRoster *away_roster =
            exhibition_find_roster(away_raw);
        if (!home_roster || !away_roster) {
          debugPrintf("exhibition: invalid selected matchup home=%u away=%u; "
                      "falling back to %uv%u\n",
                      home_raw, away_raw, EXHIBITION_FALLBACK_HOME_TEAM,
                      EXHIBITION_FALLBACK_AWAY_TEAM);
          home_raw = EXHIBITION_FALLBACK_HOME_TEAM;
          away_raw = EXHIBITION_FALLBACK_AWAY_TEAM;
          home_roster = exhibition_find_roster(home_raw);
          away_roster = exhibition_find_roster(away_raw);
        }
        const uint32_t home_team_id = exhibition_native_team_id(home_raw);
        const uint32_t away_team_id = exhibition_native_team_id(away_raw);
        uint32_t data_mode;
        memcpy(&data_mode, (unsigned char *)data + 8, sizeof(data_mode));

        void *manager = exhibition_tmpdb_manager_get_instance
                            ? exhibition_tmpdb_manager_get_instance()
                            : NULL;
        void *common_work = NULL;
        if (manager)
          memcpy(&common_work, (unsigned char *)manager + 64,
                 sizeof(common_work));
        const uint32_t home_count = exhibition_install_master_roster(
            common_work, &home_team_id, home_roster);
        const uint32_t away_count = exhibition_install_master_roster(
            common_work, &away_team_id, away_roster);

        // TutorialMatch called SetExhibitionTeam before the mobile master
        // Team records had member arrays, so tmpdb::Match still contains two
        // empty squads. Re-run the same stock importer now that the authentic
        // PlayerAssignment rosters are installed. Then rebuild matchPlan from
        // tmpdb exactly as MyClubFlowMatchMenu's constructor normally does.
        // This populates the badge, coach, formation and tmpdb Player objects
        // consumed by MyClubSquadEdit, not merely matchPlan's local team copy.
        if (home_count >= 11u && away_count >= 11u)
          exhibition_prepare_team_conditions(home_team_id, away_team_id);
        exhibition_set_team(&home_team_id, 0, 0);
        exhibition_set_team(&away_team_id, 1, 0);

        // Verify the exact tmpdb::Match objects consumed by
        // SetupDataFromTmpdbMatch. This distinguishes a failed master-team
        // import from a later matchPlan/UI reset without relying on what the
        // screen happens to render.
        unsigned char *tmpdb_match = NULL;
        if (manager) {
          void *tmpdb_data = NULL;
          memcpy(&tmpdb_data, (unsigned char *)manager + 72,
                 sizeof(tmpdb_data));
          if (tmpdb_data)
            tmpdb_match = (unsigned char *)tmpdb_data + 0x4b38;
        }
        exhibition_apply_cpu_level(
            __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE),
            tmpdb_match);
        exhibition_apply_match_settings(tmpdb_match);
        exhibition_refresh_uniforms(tmpdb_match, &home_team_id,
                                     &away_team_id);
        exhibition_apply_selected_uniforms(tmpdb_match);

        // The MyClub Strategy loader immediately returns without creating a
        // SquadData when UtilityCommon::GetMatchMySide() is NONE (2). The
        // tutorial team initializer assigns clubs but does not associate the
        // local account with either side. Bind the current account to HOME so
        // the stock loader consumes the complete matchPlan we just built;
        // AWAY remains the CPU side.
        uint32_t local_user_id = 0;
        void *online_parameter = exhibition_online_parameter_get_instance
                                     ? exhibition_online_parameter_get_instance()
                                     : NULL;
        void *parameter_common = NULL;
        if (online_parameter)
          memcpy(&parameter_common, (unsigned char *)online_parameter + 8,
                 sizeof(parameter_common));
        if (parameter_common && exhibition_parameter_common_get_user_id)
          local_user_id =
              exhibition_parameter_common_get_user_id(parameter_common);
        if (tmpdb_match && exhibition_tmpdb_match_set_user_id)
          exhibition_tmpdb_match_set_user_id(tmpdb_match, 0, local_user_id);
        const uint32_t match_my_side = exhibition_get_match_my_side
                                           ? exhibition_get_match_my_side()
                                           : UINT32_MAX;
        debugPrintf("exhibition: local user=%u assigned HOME mySide=%u "
                    "match=%p parameter=%p common=%p\n",
                    local_user_id, match_my_side, tmpdb_match,
                    online_parameter, parameter_common);

        for (uint32_t side = 0; side < 2; side++) {
          unsigned char *match_team =
              (tmpdb_match && exhibition_tmpdb_match_get_team)
                  ? exhibition_tmpdb_match_get_team(tmpdb_match, &side)
                  : NULL;
          uint32_t match_team_id = 0;
          uint32_t match_flags = 0;
          uint64_t first_player_id = 0;
          if (match_team) {
            memcpy(&match_team_id, match_team, sizeof(match_team_id));
            memcpy(&first_player_id, match_team + 272,
                   sizeof(first_player_id));
            memcpy(&match_flags, match_team + 0x3a6,
                   sizeof(match_flags));
          }
          debugPrintf("exhibition: tmpdb side=%u team=0x%x count=%u "
                      "first=0x%llx ptr=%p\n",
                      side, match_team_id, (match_flags >> 9) & 0x7f,
                      (unsigned long long)first_player_id, match_team);
        }

        const uint32_t strategy_mode = 2;
        memcpy((unsigned char *)data + 8, &strategy_mode,
               sizeof(strategy_mode));
        exhibition_matchplan_setup_tmpdb(data);
        native_lab_assign_matchplan_pads(data);
        // SetupDataFromTmpdbMatch can copy the match record back over fields
        // written above, so apply the selected level once more afterwards.
        exhibition_apply_cpu_level(
            __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE),
            tmpdb_match);
        exhibition_apply_match_settings(tmpdb_match);
        exhibition_apply_selected_uniforms(tmpdb_match);

        uint32_t plan_team_ids[2] = {0, 0};
        uint32_t plan_counts[2] = {0, 0};
        uint32_t plan_player_ptrs[2] = {0, 0};
        void *plan_first_players[2] = {NULL, NULL};
        for (uint32_t side = 0; side < 2; side++) {
          unsigned char *side_info = (unsigned char *)data + side * 0x218;
          plan_counts[side] = side_info[20];
          memcpy(&plan_team_ids[side],
                 (unsigned char *)data + 0x1048 + side * 4,
                 sizeof(plan_team_ids[side]));
          for (uint32_t member = 0; member < 40; member++) {
            void *player = NULL;
            memcpy(&player,
                   (unsigned char *)data + 0x508 + side * 0x340 +
                       member * 16,
                   sizeof(player));
            if (player) {
              plan_player_ptrs[side]++;
              if (!plan_first_players[side])
                plan_first_players[side] = player;
            }
          }
        }
          __atomic_store_n(&exhibition_plan_ready, 1, __ATOMIC_RELEASE);
          debugPrintf("exhibition: Strategy seeded matchPlan=%p "
                    "teams=%uv%u players=%uv%u old_mode=%u plan="
                    "0x%x/%u/%u/%p vs 0x%x/%u/%u/%p via refreshed "
                    "tmpdb::Match\n",
                    data, home_raw, away_raw, home_count, away_count,
                    data_mode,
                    plan_team_ids[0], plan_counts[0], plan_player_ptrs[0],
                    plan_first_players[0], plan_team_ids[1], plan_counts[1],
                    plan_player_ptrs[1], plan_first_players[1]);
        } else {
          debugPrintf("exhibition: Strategy seed unavailable data=%p get=%p "
                      "setTeam=%p setupTmpdb=%p\n",
                      data, exhibition_matchplan_get_instance,
                      exhibition_set_team,
                      exhibition_matchplan_setup_tmpdb);
        }
      } else {
        void *data = exhibition_matchplan_get_instance
                         ? exhibition_matchplan_get_instance()
                         : NULL;
        native_lab_assign_matchplan_pads(data);
        exhibition_apply_cpu_level(
            __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE),
            NULL);
        exhibition_apply_match_settings(NULL);
        debugPrintf("exhibition: reusing edited match plan for start\n");
      }

      if (action == EXHIBITION_STRATEGY_START &&
          __atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE))
        debugPrintf("exhibition: match plan ready; showing Strategy before "
                    "Play\n");
    }
  }
  return exhibition_strategy_main_resume;
}

// Intercept the exact state-0 exit after MyClubSquadEdit::CreateObject. Register
// the Strategy child normally, then leave it in state 1 so the player can edit
// the plan and explicitly choose Play.
uintptr_t pes_exhibition_strategy_created_entry(void *strategy_flow,
                                                 void *squad_edit) {
  uint32_t state = squad_edit ? 1u : 2u;
  if (strategy_flow && squad_edit && exhibition_task_add_unit)
    exhibition_task_add_unit(strategy_flow, squad_edit);
  if (strategy_flow)
    memcpy((unsigned char *)strategy_flow + 540, &state, sizeof(state));

  const int native_active = strategy_flow && squad_edit;
  // MyClubFlowMatchMenu's state-0 loader can rebuild HOME from its stock
  // source while creating this child. Reapply both hub-owned SquadData
  // objects before the Strategy window receives its first update.
  if (native_active &&
      __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE) &&
      exhibition_restore_pre_strategy_squad_snapshot()) {
    exhibition_save_matchplan_sides(3u);
    exhibition_publish_prepared_matchplan();
  }
  if (strategy_flow && squad_edit &&
      __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE))
    exhibition_refresh_squad_player_stats();
  exhibition_gameplan_reset();
  if (native_active) {
    __atomic_store_n(&match_gameplan_seen_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_GAMEPLAN, 32768, 29491);
    debugPrintf("exhibition: native pre-match Game Plan opened window=%p\n",
                squad_edit);
  }

  return exhibition_strategy_created_resume;
}

int pes_controller_custom_prematch_gameplan_active(void) {
  return __atomic_load_n(&exhibition_gameplan_custom_active,
                         __ATOMIC_ACQUIRE) != 0;
}

void pes_controller_custom_prematch_gameplan_input(uint32_t pad,
                                                    uint32_t action) {
  if (pad == 1 && pes_controller_exhibition_single_controller_mode())
    return;
  if (pad < 2 && pes_controller_custom_prematch_gameplan_active() && action)
    __atomic_store_n(&exhibition_gameplan_custom_action[pad], action,
                     __ATOMIC_RELEASE);
}

void pes_controller_custom_prematch_gameplan_pad_event(
    uint32_t pad, uint32_t buttons, uint32_t previous_buttons,
    float axis_x, float axis_y) {
  if (pad > 1 || !pes_controller_custom_prematch_gameplan_active())
    return;
  const uint32_t current = buttons & 0xffu;
  const uint32_t previous = previous_buttons & 0xffu;
  const int32_t qx = (int32_t)(axis_x * 32767.0f);
  const int32_t qy = (int32_t)(axis_y * 32767.0f);
  __atomic_store_n(&exhibition_gameplan_raw_axis_x[pad], qx,
                   __ATOMIC_RELAXED);
  __atomic_store_n(&exhibition_gameplan_raw_axis_y[pad], qy,
                   __ATOMIC_RELAXED);
  const uint32_t edges = ((current & ~previous) << 8) |
                         ((previous & ~current) << 16);
  uint32_t pending = __atomic_load_n(&exhibition_gameplan_raw_buttons[pad],
                                     __ATOMIC_RELAXED);
  uint32_t next;
  do {
    next = (pending & ~0xffu) | current | edges;
  } while (!__atomic_compare_exchange_n(&exhibition_gameplan_raw_buttons[pad],
                                         &pending, next, 0,
                                         __ATOMIC_RELEASE, __ATOMIC_RELAXED));
}

static uint32_t pes_exhibition_strategy_update(void *window,
                                               uint32_t pad_status) {
  const uint32_t result = exhibition_strategy_update_original
                              ? exhibition_strategy_update_original(
                                    window, pad_status)
                              : 0;

  if (window && !live_gameplan_window && pes_controller_native_pad_lab_active() &&
      __atomic_load_n(&exhibition_plan_ready, __ATOMIC_ACQUIRE) &&
      __atomic_exchange_n(&native_gamepad_lab_autostart, 0,
                          __ATOMIC_ACQ_REL)) {
    // Strategy's first Update can load its stock HOME squad after the child
    // is created. Reassert the hub snapshot after that load and immediately
    // before the automatic Play hand-off, so P1 cannot fall back to defaults.
    if (__atomic_load_n(&exhibition_pre_strategy_squad_snapshot_valid[0],
                        __ATOMIC_ACQUIRE) &&
        exhibition_restore_pre_strategy_squad_snapshot()) {
      exhibition_save_matchplan_sides(3u);
      exhibition_publish_prepared_matchplan();
    }
    debugPrintf("native gamepad lab: auto Play from prepared Strategy\n");
    pes_exhibition_strategy_footer(window, 0);
  }

  if (window && exhibition_set_pad_key_string &&
      __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&exhibition_strategy_action, __ATOMIC_ACQUIRE) ==
          EXHIBITION_STRATEGY_START)
    exhibition_set_pad_key_string(window, 0, 0x7fff0002);

  return result;
}

static void pes_exhibition_strategy_footer(void *window,
                                           uint32_t footer_key) {
  const int starting_match =
      __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&exhibition_strategy_action, __ATOMIC_ACQUIRE) ==
          EXHIBITION_STRATEGY_START;

  // Back reuses the proven editor-return trampoline; Play stays on the stock
  // Strategy proceed path and enters MatchSetup normally.
  if (starting_match && footer_key == 1) {
    exhibition_restore_pre_strategy_squad_snapshot();
    exhibition_save_matchplan_sides(3u);
    exhibition_publish_prepared_matchplan();
    __atomic_store_n(&exhibition_strategy_action,
                     EXHIBITION_STRATEGY_EDIT, __ATOMIC_RELEASE);
  }

  if (starting_match && footer_key == 0) {
    // Native Strategy may have rebuilt HOME while it was opening. Restore the
    // two snapshots before the stock footer saves and advances to MatchSetup.
    exhibition_restore_pre_strategy_squad_snapshot();
    exhibition_save_matchplan_sides(3u);
    exhibition_publish_prepared_matchplan();
    exhibition_apply_cpu_level(
        __atomic_load_n(&exhibition_cpu_level_value, __ATOMIC_ACQUIRE), NULL);
    exhibition_apply_match_settings(NULL);
    exhibition_apply_selected_uniforms(NULL);
    __atomic_store_n(&exhibition_match_settings_armed, 1,
                     __ATOMIC_RELEASE);
    // Strategy Play is the first point at which Exhibition is committed to a
    // live local match. Keep its setup/search UI on the existing path, then
    // switch only the gameplay bridge to the same native action route used by
    // the two-player lab. This prevents Exhibition from falling back to the
    // old ZR/X/Y touch legend in corner, goal-kick, free-kick and throw-in.
    // Tile 2 has already armed both local pad owners. Do not run the
    // Exhibition initializer here: it deliberately clears two_player for the
    // P1-vs-CPU route. Preserve the stable P1-vs-P2 ownership through
    // MatchSetup; ordinary Exhibition still enables only P1 below.
    if (!pes_controller_native_pad_lab_two_player())
      native_pad_lab_enable_exhibition();
    else
      debugPrintf("native 2P lab: preserving P1-vs-P2 gameplay bridge\n");
  }

  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  exhibition_gameplan_reset();

  if (exhibition_strategy_footer_original)
    exhibition_strategy_footer_original(window, footer_key);

  if (starting_match && footer_key == 1)
    exhibition_discard_pre_strategy_squad_snapshot();

  if (starting_match && footer_key == 0) {
    __atomic_store_n(&exhibition_strategy_action,
                     EXHIBITION_STRATEGY_NONE, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_strategy_pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_session_active, 0, __ATOMIC_RELEASE);
    debugPrintf("exhibition: Strategy Play -> stock MatchSetup\n");
  }
}

static int32_t clamp_pad_value(int32_t value) {
  if (value < 0)
    return 0;
  if (value > 0x7fff)
    return 0x7fff;
  return value;
}

void cobra_pad_set_native_input_for_port(
    uint32_t port, uint32_t buttons,
    int32_t left_up, int32_t left_down,
    int32_t left_left, int32_t left_right,
    int32_t right_up, int32_t right_down,
    int32_t right_left, int32_t right_right,
    int connected) {
  if (port > 1)
    return;
  const int16_t x = (int16_t)(clamp_pad_value(left_right) -
                              clamp_pad_value(left_left));
  const int16_t y = (int16_t)(clamp_pad_value(left_down) -
                              clamp_pad_value(left_up));
  const int16_t right_x = (int16_t)(clamp_pad_value(right_right) -
                                    clamp_pad_value(right_left));
  const int16_t right_y = (int16_t)(clamp_pad_value(right_down) -
                                    clamp_pad_value(right_up));
  const uint64_t packed = (uint64_t)buttons |
                          ((uint64_t)(uint16_t)x << 32) |
                          ((uint64_t)(uint16_t)y << 48);
  const uint32_t right_packed = (uint32_t)(uint16_t)right_x |
                                ((uint32_t)(uint16_t)right_y << 16);
  uint64_t *const input_slot = port ? &cobra_pad_input_p2 : &cobra_pad_input;
  uint32_t *const right_slot =
      port ? &cobra_pad_right_input_p2 : &cobra_pad_right_input;
  uint32_t *const connected_slot =
      port ? &cobra_pad_connected_p2 : &cobra_pad_connected;
  if (__atomic_load_n(right_slot, __ATOMIC_RELAXED) !=
      right_packed)
    __atomic_store_n(right_slot, right_packed, __ATOMIC_RELEASE);
  if (__atomic_load_n(input_slot, __ATOMIC_RELAXED) != packed)
    __atomic_store_n(input_slot, packed, __ATOMIC_RELEASE);
  const int connected_value = connected != 0;
  if (__atomic_load_n(connected_slot, __ATOMIC_RELAXED) !=
      connected_value)
    __atomic_store_n(connected_slot, connected_value, __ATOMIC_RELEASE);
}

void cobra_pad_set_native_input(uint32_t buttons,
                                int32_t left_up, int32_t left_down,
                                int32_t left_left, int32_t left_right,
                                int32_t right_up, int32_t right_down,
                                int32_t right_left, int32_t right_right,
                                int connected) {
  cobra_pad_set_native_input_for_port(
      0, buttons, left_up, left_down, left_left, left_right,
      right_up, right_down, right_left, right_right, connected);
}

void cobra_pad_set_input(uint32_t buttons, int32_t up, int32_t down,
                         int32_t left, int32_t right, int connected) {
  cobra_pad_set_native_input(buttons, up, down, left, right,
                             0, 0, 0, 0, connected);
}

static int cobra_controller_is_connected(void) {
  return __atomic_load_n(&cobra_pad_connected, __ATOMIC_ACQUIRE) != 0;
}

static int cobra_controller_port_is_connected(uint32_t port) {
  if (port > 1)
    return 0;
  return __atomic_load_n(port ? &cobra_pad_connected_p2
                              : &cobra_pad_connected,
                         __ATOMIC_ACQUIRE) != 0;
}

void cobra_pad_clear_native_inputs(void) {
  cobra_pad_set_native_input_for_port(0, 0, 0, 0, 0, 0,
                                      0, 0, 0, 0, 0);
  cobra_pad_set_native_input_for_port(1, 0, 0, 0, 0, 0,
                                      0, 0, 0, 0, 0);
}

// Cobra's mobile Pad::Update is timed around one Android "primary" pad and
// returns early for the others.  Immediately before PadInputUnit samples a
// local Switch port, publish that port into its existing Cobra Pad object.
// Doing this for No1 as well as No2 is intentional: set-play can sample the
// registry before the regular mobile Pad::Update hook, which previously left
// P1 buttons/right-stick one frame stale (RAW RS moved while RPOW stayed 0).
int cobra_pad_prime_native_port(uint32_t port) {
  if (port > 1 || !pes_controller_native_pad_lab_active() ||
      (port == 1 && !pes_controller_native_pad_lab_two_player()) ||
      !cobra_pad_get_pad)
    return 0;
  unsigned char *pad = cobra_pad_get_pad(port);
  if (!pad)
    return 0;
  uint64_t *const input_slot = port ? &cobra_pad_input_p2 : &cobra_pad_input;
  uint32_t *const right_slot =
      port ? &cobra_pad_right_input_p2 : &cobra_pad_right_input;
  uint32_t *const connected_slot =
      port ? &cobra_pad_connected_p2 : &cobra_pad_connected;
  const int connected =
      __atomic_load_n(connected_slot, __ATOMIC_ACQUIRE) != 0;
  const uint64_t packed = connected
                              ? __atomic_load_n(input_slot, __ATOMIC_ACQUIRE)
                              : 0;
  const uint32_t right_packed = connected
                                    ? __atomic_load_n(right_slot,
                                                      __ATOMIC_ACQUIRE)
                                    : 0;
  const uint32_t buttons = (uint32_t)packed;
  uint32_t previous = 0;
  memcpy(&previous, pad + 16, sizeof(previous));
  const uint32_t clicked = buttons & ~previous;
  const uint32_t released = previous & ~buttons;
  pad[1] = connected ? 1 : 0; // Pad::IsConnected reads this byte.
  memcpy(pad + 12, &previous, sizeof(previous));
  memcpy(pad + 16, &buttons, sizeof(buttons));
  memcpy(pad + 20, &clicked, sizeof(clicked));
  memcpy(pad + 24, &released, sizeof(released));
  memcpy(pad + 28, &clicked, sizeof(clicked)); // One repeat on initial press.

  const int32_t zero = 0;
  for (int index = 0; index < 24; ++index)
    memcpy(pad + 140 + index * 4, &zero, sizeof(zero));
  for (int index = 0; index < 16; ++index) {
    const int32_t value = buttons & (1u << index) ? 0x7fff : 0;
    memcpy(pad + 140 + index * 4, &value, sizeof(value));
  }
  const int32_t x = (int16_t)(packed >> 32);
  const int32_t y = (int16_t)(packed >> 48);
  const int32_t left_directions[4] = {
      y < 0 ? -y : 0, y > 0 ? y : 0,
      x < 0 ? -x : 0, x > 0 ? x : 0,
  };
  memcpy(pad + 140 + 16 * 4, left_directions,
         sizeof(left_directions));
  const int32_t right_x = (int16_t)right_packed;
  const int32_t right_y = (int16_t)(right_packed >> 16);
  const int32_t right_directions[4] = {
      right_y < 0 ? -right_y : 0, right_y > 0 ? right_y : 0,
      right_x < 0 ? -right_x : 0, right_x > 0 ? right_x : 0,
  };
  memcpy(pad + 140 + 20 * 4, right_directions,
         sizeof(right_directions));
  return connected;
}

void pes_controller_native_hid_connection_update(uint32_t connected_mask) {
  const uint32_t next = connected_mask & 3u;
  const uint32_t previous = __atomic_exchange_n(
      &native_hid_connected_mask, next, __ATOMIC_ACQ_REL);
  if (__atomic_load_n(&native_gamepad_lab_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&native_gamepad_lab_two_player, __ATOMIC_ACQUIRE)) {
    if ((previous & 3u) == 3u && next != 3u) {
      __atomic_store_n(&native_two_player_recovery_pending, 1,
                       __ATOMIC_RELEASE);
      debugPrintf("native 2P recovery: detected HID disconnect "
                  "previous=0x%x next=0x%x\n",
                  previous, next);
    } else if ((next & 3u) == 3u) {
      __atomic_store_n(&native_two_player_recovery_pending, 0,
                       __ATOMIC_RELEASE);
    }
  } else {
    __atomic_store_n(&native_two_player_recovery_pending, 0,
                     __ATOMIC_RELEASE);
  }
}

uint32_t pes_controller_native_hid_connected_mask(void) {
  return __atomic_load_n(&native_hid_connected_mask, __ATOMIC_ACQUIRE);
}

int pes_controller_native_pad_lab_active(void) {
  return __atomic_load_n(&native_gamepad_lab_active,
                         __ATOMIC_ACQUIRE) != 0;
}

int pes_controller_native_pad_lab_two_player(void) {
  return pes_controller_native_pad_lab_active() &&
         __atomic_load_n(&native_gamepad_lab_two_player,
                         __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_mobile_control_context(int *mode) {
  const uint32_t generation =
      __atomic_load_n(&mobile_control_generation, __ATOMIC_ACQUIRE);
  if (mode)
    *mode = (int)__atomic_load_n(&mobile_control_mode, __ATOMIC_ACQUIRE);
  return generation;
}

// Native pad input is useful for menu and matchmaking widgets. Live gameplay
// switches to the native bridge only after an explicit local session arm:
// either the two-player lab tile or Exhibition's Strategy Play commit.
int pes_controller_menu_active(void) {
  return pes_controller_start_prompt(NULL, NULL) ||
         __atomic_load_n(&main_menu_graphics_active, __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
             MAIN_MENU_INFO_CLOSED ||
         __atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&main_menu_controller_active, __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&main_menu_2p_team_selector_active,
                         __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&exhibition_searching_active, __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&exhibition_team_picker_open, __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&exhibition_cpu_level_popup_open, __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&exhibition_settings_popup_open, __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&exhibition_session_active, __ATOMIC_ACQUIRE) ||
         __atomic_load_n(&exhibition_team_select_active, __ATOMIC_ACQUIRE) ||
         pes_controller_pause_camera_active() ||
         pes_controller_custom_postmatch_active();
}

int pes_controller_virtual_cursor_context(void) {
  const uint32_t context =
      __atomic_load_n(&virtual_cursor_context, __ATOMIC_ACQUIRE);
  uint64_t seen = 0;
  if (context == PES_VIRTUAL_CURSOR_PAUSE)
    seen = __atomic_load_n(&match_pause_seen_tick, __ATOMIC_ACQUIRE);
  else if (context == PES_VIRTUAL_CURSOR_GAMEPLAN)
    seen = __atomic_load_n(&match_gameplan_seen_tick, __ATOMIC_ACQUIRE);
  else if (context == PES_VIRTUAL_CURSOR_HALF_TIME ||
           context == PES_VIRTUAL_CURSOR_HALF_PREVIEW ||
           context == PES_VIRTUAL_CURSOR_FULL_TIME)
    seen = __atomic_load_n(&match_result_seen_tick, __ATOMIC_ACQUIRE);
  else if (context == PES_VIRTUAL_CURSOR_TUTORIAL)
    seen = __atomic_load_n(&match_tutorial_guide_seen_tick,
                           __ATOMIC_ACQUIRE);
  else if (context == PES_VIRTUAL_CURSOR_SET_PIECE_TAKER)
    seen = __atomic_load_n(&match_kicker_select_seen_tick,
                           __ATOMIC_ACQUIRE);
  uint64_t cursor_timeout_ns = 500000000ULL;
  if (context == PES_VIRTUAL_CURSOR_HALF_TIME ||
      context == PES_VIRTUAL_CURSOR_HALF_PREVIEW ||
      context == PES_VIRTUAL_CURSOR_FULL_TIME)
    cursor_timeout_ns = 180000000ULL;
  if (context != PES_VIRTUAL_CURSOR_NONE &&
      (!seen || armTicksToNs(armGetSystemTick() - seen) > cursor_timeout_ns)) {
    uint32_t expected = context;
    __atomic_compare_exchange_n(&virtual_cursor_context, &expected,
                                PES_VIRTUAL_CURSOR_NONE, 0,
                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return PES_VIRTUAL_CURSOR_NONE;
  }
  if (context == PES_VIRTUAL_CURSOR_HALF_TIME ||
      context == PES_VIRTUAL_CURSOR_HALF_PREVIEW ||
      context == PES_VIRTUAL_CURSOR_FULL_TIME) {
    const uint64_t started = __atomic_load_n(&match_result_started_tick,
                                              __ATOMIC_ACQUIRE);
    // Result constructors run before the native Next footer has finished its
    // entrance animation. Delay the controller helper briefly so it follows
    // the visible button rather than leading the page transition.
    if (started &&
        armTicksToNs(armGetSystemTick() - started) < 300000000ULL)
      return PES_VIRTUAL_CURSOR_NONE;
  }
  return (int)context;
}

void pes_controller_result_cursor_clear(void) {
  const uint32_t context =
      __atomic_load_n(&virtual_cursor_context, __ATOMIC_ACQUIRE);
  if (context != PES_VIRTUAL_CURSOR_HALF_TIME &&
      context != PES_VIRTUAL_CURSOR_HALF_PREVIEW &&
      context != PES_VIRTUAL_CURSOR_FULL_TIME)
    return;
  // MobileControl can remain OFFENSE/DEFENSE while a result frontend owns the
  // screen. The input thread therefore still reports gameplay_active during
  // both result pages. Do not let that stale gameplay flag erase the result
  // cursor while its native window is refreshing this heartbeat.
  const uint64_t seen =
      __atomic_load_n(&match_result_seen_tick, __ATOMIC_ACQUIRE);
  if (seen && armTicksToNs(armGetSystemTick() - seen) <= 300000000ULL)
    return;
  __atomic_store_n(&match_result_seen_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_started_tick, 0, __ATOMIC_RELEASE);
  match_result_window = NULL;
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
}

int pes_controller_gameplan_cursor_active(void) {
  return pes_controller_virtual_cursor_context() != PES_VIRTUAL_CURSOR_NONE;
}

int pes_controller_gameplan_cursor_position(float *normalized_x,
                                            float *normalized_y) {
  if (!pes_controller_gameplan_cursor_active())
    return 0;
  const uint32_t x = __atomic_load_n(&exhibition_gameplan_cursor_x,
                                     __ATOMIC_ACQUIRE);
  const uint32_t y = __atomic_load_n(&exhibition_gameplan_cursor_y,
                                     __ATOMIC_ACQUIRE);
  if (normalized_x)
    *normalized_x = (float)x / 65535.0f;
  if (normalized_y)
    *normalized_y = (float)y / 65535.0f;
  return 1;
}

void pes_controller_gameplan_cursor_set(float normalized_x,
                                        float normalized_y) {
  normalized_x = fmaxf(0.005f, fminf(normalized_x, 0.995f));
  normalized_y = fmaxf(0.008f, fminf(normalized_y, 0.992f));
  __atomic_store_n(&exhibition_gameplan_cursor_x,
                   (uint32_t)(normalized_x * 65535.0f + 0.5f),
                   __ATOMIC_RELEASE);
  __atomic_store_n(&exhibition_gameplan_cursor_y,
                   (uint32_t)(normalized_y * 65535.0f + 0.5f),
                   __ATOMIC_RELEASE);
}

static void pes_virtual_cursor_activate(uint32_t context, uint32_t x,
                                        uint32_t y) {
  const uint32_t previous =
      __atomic_load_n(&virtual_cursor_context, __ATOMIC_ACQUIRE);
  if (previous != context) {
    __atomic_store_n(&exhibition_gameplan_cursor_x, x, __ATOMIC_RELEASE);
    __atomic_store_n(&exhibition_gameplan_cursor_y, y, __ATOMIC_RELEASE);
    if (context == PES_VIRTUAL_CURSOR_HALF_TIME ||
        context == PES_VIRTUAL_CURSOR_HALF_PREVIEW ||
        context == PES_VIRTUAL_CURSOR_FULL_TIME)
      __atomic_store_n(&match_result_started_tick, armGetSystemTick(),
                       __ATOMIC_RELEASE);
    __atomic_store_n(&virtual_cursor_context, context, __ATOMIC_RELEASE);
  }
}

// MyClubSquadEdit asks tmpdb::SquadEdit for HomeAway::MY_SIDE while its child
// pitch/list widgets initialize. Set that native selector from the controller
// which opened Pause before the Squad Management tile can be confirmed.
static void match_pause_apply_owner_side(void) {
  const uint32_t owner = __atomic_load_n(&match_pause_owner_pad,
                                          __ATOMIC_ACQUIRE);
  if (owner > 1u || !exhibition_tmpdb_manager_get_instance ||
      !exhibition_squad_edit_set_my_side)
    return;
  void *manager = exhibition_tmpdb_manager_get_instance();
  void *tmpdb_data = NULL;
  if (manager)
    memcpy(&tmpdb_data, (unsigned char *)manager + 72, sizeof(tmpdb_data));
  if (!tmpdb_data)
    return;
  void *squad_edit = (unsigned char *)tmpdb_data + 0x18360;
  exhibition_squad_edit_set_my_side(squad_edit, &owner);
}

static void match_result_process_controller_input(void *window);
static void match_result_set_surface(uint32_t surface);
static void match_result_prepare_skin(void *window);
static void match_result_ceremony_hold(void *window);

// MyClubSquadEdit is the authoritative native Game Plan frontend for both
// pre-match and the Pause child. Keep one heartbeat on its real update method
// so the virtual cursor follows the child instead of expiring with its parent.
void pes_match_squad_edit_update_entry(void *window, uint32_t pad_status) {
  (void)pad_status;
  if (!window)
    return;
  // A closing native child must not steal the new custom pre-match editor
  // through an old Pause route while Rematch is preparing its squads.
  if (exhibition_prematch_editor_owned()) return;
  // WindowMobile can still Update during its close animation. Do not treat
  // that dying child as another Pause -> Game Plan request and reopen it.
  if (__atomic_load_n(&live_gameplan_returning_to_pause, __ATOMIC_ACQUIRE))
    return;
  const uint32_t previous_context =
      __atomic_load_n(&virtual_cursor_context, __ATOMIC_ACQUIRE);
  const uint64_t pause_seen =
      __atomic_load_n(&match_pause_seen_tick, __ATOMIC_ACQUIRE);
  const int from_pause =
      live_gameplan_open_requested || live_gameplan_window == window ||
      previous_context == PES_VIRTUAL_CURSOR_PAUSE ||
      (pause_seen && armTicksToNs(armGetSystemTick() - pause_seen) <=
                         5000000000ULL) ||
      __atomic_load_n(&match_gameplan_pause_route, __ATOMIC_ACQUIRE);
  static uint64_t last_entry_trace;
  const uint64_t entry_now = armGetSystemTick();
  if (!last_entry_trace || armTicksToNs(entry_now - last_entry_trace) > 2000000000ULL) {
    last_entry_trace = entry_now;
    debugPrintf("pause-v9: editor post-update window=%p fromPause=%d request=%u context=%u footer=%p alpha=%p root=%p\n",
        window, from_pause, live_gameplan_open_requested, previous_context,
        live_gameplan_footer, match_node_set_alpha, match_setplay_get_root);
  }
  if (from_pause) {
    // Native touch/alternate controller routes need not go through our
    // custom button callback. A verified Pause child is itself an open request.
    if (!live_gameplan_window) live_gameplan_open_requested = 1;
    __atomic_store_n(&match_gameplan_pause_route, 1u, __ATOMIC_RELEASE);
    match_pause_apply_owner_side();
    if (live_gameplan_open_requested && !live_gameplan_window && live_gameplan_footer &&
        match_node_set_alpha && match_setplay_get_root) {
      debugPrintf("pause-v18: live init begin\n");
      exhibition_gameplan_reset();
      // Native Load loops over both sides itself. Load current tactics,
      // stamina and reservations once, then hydrate only player identity.
      // Never bootstrap a new match plan or restore the pre-match formation.
      if (matchplan_squad_load) matchplan_squad_load();
      live_gameplan_restore_identity(0);
      live_gameplan_restore_identity(1);
      match_pause_apply_owner_side();
      prematch_gameplan_refresh_side(0);
      debugPrintf("pause-v11: home refreshed fields=%u\n", exhibition_gameplan_sides[0].field_count);
      prematch_gameplan_refresh_side(1);
      for (uint32_t side = 0; side < 2; ++side) {
        const PrematchGameplanSide *state = &exhibition_gameplan_sides[side];
        uint32_t portraits = 0;
        for (uint32_t i = 0; i < state->player_count; ++i)
          portraits += state->players[i].portrait_id != 0 &&
              exhibition_gameplan_portrait_ids[side][i] == state->players[i].portrait_id;
        debugPrintf("pause-v18: ready side=%u players=%u cachedFaces=%u first=%s portrait=%u\n",
            side, state->player_count, portraits, state->players[0].name,
            state->players[0].portrait_id);
      }
      static uint64_t last_live_trace;
      const uint64_t now = armGetSystemTick();
      if (!last_live_trace || armTicksToNs(now - last_live_trace) > 1000000000ULL) {
        last_live_trace = now;
        debugPrintf("pause-v9: editor window=%p context=%u squads=%p/%p fields=%u/%u footer=%p\n",
            window, previous_context, exhibition_gameplan_sides[0].squad_data,
            exhibition_gameplan_sides[1].squad_data,
            exhibition_gameplan_sides[0].field_count,
            exhibition_gameplan_sides[1].field_count, live_gameplan_footer);
      }
      if (exhibition_gameplan_sides[0].field_count > 0 &&
          exhibition_gameplan_sides[1].field_count > 0) {
        live_gameplan_window = window;
        __atomic_store_n(&exhibition_gameplan_custom_active, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&pause_editor_transition_tick, 0, __ATOMIC_RELEASE);
        live_gameplan_open_requested = 0;
        debugPrintf("pause-v9: custom editor activated window=%p\n", window);
      }
    }
    if (live_gameplan_window == window) {
      void *root = match_setplay_get_root(window);
      if (root) match_node_set_alpha(root, 0.0f);
      __atomic_store_n(&match_gameplan_seen_tick, armGetSystemTick(), __ATOMIC_RELEASE);
      pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_GAMEPLAN, 32768, 29491);
      return;
    }
  }
  __atomic_store_n(&match_gameplan_seen_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_GAMEPLAN, 32768, 29491);
}

int pes_controller_gameplan_pause_route(void) {
  return __atomic_load_n(&match_gameplan_pause_route, __ATOMIC_ACQUIRE) != 0;
}

// The first half-time page is MatchResultTeamStats. It precedes
// MatchResultMainMenuHalfTime, so it needs its own cursor lifetime even though
// both pages use the same bottom-right native Next footer.
static int pes_match_stats_init(void *window) {
#ifdef DEBUG_LOG
  static void *last_window;static uint32_t calls;
  if(last_window!=window){last_window=window;calls=0u;}
  const int trace=ml_frontend_match_active() && ++calls<=8u;
  if(trace)debugPrintf("ml-v5-diag: halftime stats init begin window=%p call=%u\n",window,calls);
#endif
  match_result_clear_handoff();
  __atomic_store_n(&match_result_page, MATCH_RESULT_PAGE_STATS,
                   __ATOMIC_RELEASE);
  match_result_set_surface(match_result_interval_surface(
      MATCH_RESULT_SURFACE_HALF_STATS, MATCH_RESULT_SURFACE_FULL_STATS));
  __atomic_store_n(&match_result_seen_tick, armGetSystemTick(), __ATOMIC_RELEASE);
#ifdef DEBUG_LOG
  if(trace)debugPrintf("ml-v5-diag: stats native InitMobile enter\n");
#endif
  const int ready = match_stats_init_original(window);
#ifdef DEBUG_LOG
  if(trace)debugPrintf("ml-v5-diag: stats native InitMobile returned ready=%d; skin enter\n",ready);
#endif
  // InitMobile runs before the first displayed frame, unlike Update. Keep
  // the cover while font/layout initialization retries, then hide native nodes.
  /* A retrying InitMobile has not published its layout yet. Keep the cover,
   * and only touch its surface/root once native initialization is complete. */
  if(ready)match_result_prepare_skin(window);
#ifdef DEBUG_LOG
  if(trace)debugPrintf("ml-v5-diag: stats init skin returned ready=%d\n",ready);
#endif
  if (!ready)
    __atomic_store_n(&match_result_cover_tick, armGetSystemTick(), __ATOMIC_RELEASE);
  return ready;
}

void pes_match_team_stats_update_entry(void *window) {
  if (!window)
    return;
  if (fixdemo_trophy_ui_active()) {
    match_result_ceremony_hold(window);
    return;
  }
  if (!__atomic_load_n(&match_result_exit_requested, __ATOMIC_ACQUIRE) &&
      !match_result_handoff_active()) {
    match_result_window = window;
    __atomic_store_n(&match_result_seen_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    // The same native class hosts the overview before the half-time menu and
    // the one before the full-time menu; the live match phase separates them.
    __atomic_store_n(&match_result_page, MATCH_RESULT_PAGE_STATS,
                     __ATOMIC_RELEASE);
    match_result_set_surface(match_result_interval_surface(
        MATCH_RESULT_SURFACE_HALF_STATS, MATCH_RESULT_SURFACE_FULL_STATS));
    match_result_prepare_skin(window);
    pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_HALF_PREVIEW, 56753, 61734);
  }
  match_result_process_controller_input(window);
}

static void pes_match_tutorial_guide_update(void *window) {
  if (!window)
    return;
  __atomic_store_n(&match_tutorial_guide_seen_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_TUTORIAL, 56753, 61734);
}

uintptr_t pes_match_tutorial_guide_update_entry(void *window) {
  pes_match_tutorial_guide_update(window);
  return match_tutorial_guide_update_resume;
}

// The first goal-kick/corner/penalty instructions are not menu::
// MatchTutorialGuide. They are the in-match TutorialInMatchTutorial window.
// Dispatch Play through its native footer callback on the UI thread instead
// of guessing a screen coordinate from the Android input thread.
static void pes_match_inmatch_tutorial_update(void *window) {
  if (match_inmatch_tutorial_update_original)
    match_inmatch_tutorial_update_original(window);
  const int play_active =
      window && match_inmatch_tutorial_is_explaining &&
      match_window_get_pad_key_active &&
      match_inmatch_tutorial_is_explaining(window) &&
      match_window_get_pad_key_active(window, 0u);
  if (!play_active) {
    uintptr_t expected = (uintptr_t)window;
    if (__atomic_compare_exchange_n(&match_inmatch_tutorial_owner, &expected,
                                    0, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      __atomic_store_n(&match_inmatch_tutorial_seen_tick, 0,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&match_inmatch_tutorial_play_pending, 0,
                       __ATOMIC_RELEASE);
    }
    return;
  }

  __atomic_store_n(&match_inmatch_tutorial_owner, (uintptr_t)window,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_inmatch_tutorial_seen_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  // The older MatchTutorialGuide observer can overlap this native Play page.
  // Retire its cursor heartbeat while this exact tutorial owns the footer so
  // no stale A/cursor helper can reappear during the exit transition.
  __atomic_store_n(&match_tutorial_guide_seen_tick, 0, __ATOMIC_RELEASE);
  if (__atomic_exchange_n(&match_inmatch_tutorial_play_pending, 0,
                          __ATOMIC_ACQ_REL) &&
      match_inmatch_tutorial_footer_touch)
    match_inmatch_tutorial_footer_touch(window, 0u);
}

int pes_controller_inmatch_tutorial_active(void) {
  const uintptr_t owner = __atomic_load_n(&match_inmatch_tutorial_owner,
                                           __ATOMIC_ACQUIRE);
  const uint64_t seen = __atomic_load_n(&match_inmatch_tutorial_seen_tick,
                                         __ATOMIC_ACQUIRE);
  return owner && seen &&
         armTicksToNs(armGetSystemTick() - seen) <= 350000000ULL;
}

void pes_controller_inmatch_tutorial_play_request(void) {
  if (pes_controller_inmatch_tutorial_active())
    __atomic_store_n(&match_inmatch_tutorial_play_pending, 1,
                     __ATOMIC_RELEASE);
}

void pes_controller_fix_demo_skip_request(void) {
  pes_controller_demo_skip_request();
}

uintptr_t pes_match_flow_check_skip_fix_demo_entry(void *flow,
                                                   uint32_t input_a,
                                                   uint32_t input_b) {
  (void)flow;
  (void)input_a;
  (void)input_b;
  // FixDemoManager::Skip is a member function and requires its manager
  // instance. Calling the symbol as a free function caused a crash as soon
  // as a foul/offside demo entered the skip path. The pending request is now
  // exposed to the native pad bridge as Cobra's skip bit instead.
  __atomic_store_n(&match_fix_demo_skip_seen_tick, 0, __ATOMIC_RELEASE);
  return match_flow_check_skip_fix_demo_resume;
}

int pes_controller_fix_demo_skip_active(void) {
  return match_native_demo_active_at(armGetSystemTick(), NULL);
}

int pes_main_menu_controller_active(void) {
  return __atomic_load_n(&main_menu_controller_active, __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_main_menu_focus_index(void) { return main_menu_focus_index; }

int pes_mobile_control_active_mode(void) {
  const uint64_t seen =
      __atomic_load_n(&mobile_control_seen_tick, __ATOMIC_ACQUIRE);
  if (!seen)
    return PES_MOBILE_CONTROL_UNKNOWN;
  const uint64_t age_ns = armTicksToNs(armGetSystemTick() - seen);
  if (age_ns > 250000000ULL)
    return PES_MOBILE_CONTROL_UNKNOWN;
  return (int)__atomic_load_n(&mobile_control_mode, __ATOMIC_ACQUIRE);
}

static void match_replay_publish(void *replay) {
  if (!replay)
    return;
  const uint64_t now = armGetSystemTick();
  __atomic_store_n(&match_replay_seen_tick, now, __ATOMIC_RELEASE);
  if (__atomic_load_n(&match_replay_owner, __ATOMIC_ACQUIRE) ==
      (uintptr_t)replay)
    return;
  __atomic_store_n(&match_replay_owner, (uintptr_t)replay, __ATOMIC_RELEASE);
  // Replay is skip-only. Never let the preceding interactive goal page leak
  // its Celebration action into the replay that follows it.
  __atomic_store_n(&match_replay_goal_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_seen_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_pad_seen_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_owner_known, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_player_goal, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_helper_consumed, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_action_request,
                   PES_GOAL_DEMO_ACTION_NONE, __ATOMIC_RELEASE);
  __atomic_store_n(&match_replay_feedback_value, PES_REPLAY_FEEDBACK_NONE,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_replay_feedback_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_owner, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_seen_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_mask, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_visible, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_native_free_kick_offside, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_native_free_kick_seen_tick, 0, __ATOMIC_RELEASE);
}

static uint32_t pes_match_replay_mode_init(void *replay,
                                           const void *context) {
  match_replay_publish(replay);
  referee_probe_replay_enter(replay);
  const uint32_t result = match_replay_mode_init_original
                              ? match_replay_mode_init_original(replay,
                                                                context)
                              : 0;
  return result;
}

static uint32_t pes_match_replay_mode_main(void *replay,
                                           const void *context) {
  // Publish before the native Main call so the Android input poll can expose
  // Cobra's replay skip bit during the same frame.
  match_replay_publish(replay);
  referee_probe_replay_enter(replay);
  return match_replay_mode_main_original
             ? match_replay_mode_main_original(replay, context)
             : 0;
}

static uint32_t pes_match_replay_mode_end(void *replay,
                                          const void *context) {
  const uint32_t result = match_replay_mode_end_original
                              ? match_replay_mode_end_original(replay, context)
                              : 0;
  referee_probe_replay_end(replay);
  uintptr_t expected = (uintptr_t)replay;
  if (__atomic_compare_exchange_n(&match_replay_owner, &expected, 0, 0,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    __atomic_store_n(&match_replay_seen_tick, 0, __ATOMIC_RELEASE);
  // Keep the own-goal classification alive while Replay and the interactive
  // goal buttons briefly overlap, then retire it at the real replay boundary.
  // Clearing it in match_replay_publish() raced the button heartbeat and could
  // incorrectly restore Celebrate for an own goal.
  __atomic_store_n(&match_goal_demo_own_goal, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_own_goal_tick, 0, __ATOMIC_RELEASE);
  return result;
}

static int match_native_replay_active_at(uint64_t now) {
  const uintptr_t owner =
      __atomic_load_n(&match_replay_owner, __ATOMIC_ACQUIRE);
  const uint64_t seen =
      __atomic_load_n(&match_replay_seen_tick, __ATOMIC_ACQUIRE);
  return owner && seen && armTicksToNs(now - seen) <= 1000000000ULL;
}

static int match_native_demo_active_at(uint64_t now, uintptr_t *owner_out) {
  const uintptr_t demo_owner =
      __atomic_load_n(&match_demo_skip_owner, __ATOMIC_ACQUIRE);
  const uint64_t demo_seen =
      __atomic_load_n(&match_demo_skip_seen_tick, __ATOMIC_ACQUIRE);
  const uintptr_t out_owner =
      __atomic_load_n(&match_outofplay_skip_owner, __ATOMIC_ACQUIRE);
  const uint64_t out_seen =
      __atomic_load_n(&match_outofplay_skip_seen_tick, __ATOMIC_ACQUIRE);
  const int demo_active =
      demo_owner && demo_seen && armTicksToNs(now - demo_seen) <= 400000000ULL;
  const int out_active =
      out_owner && out_seen && armTicksToNs(now - out_seen) <= 400000000ULL;
  if (!demo_active && !out_active) {
    if (owner_out)
      *owner_out = 0;
    return 0;
  }
  if (owner_out)
    *owner_out = out_active && (!demo_active || out_seen >= demo_seen)
                     ? out_owner
                     : demo_owner;
  return 1;
}

static uint32_t match_demo_skip_main_common(
    void *unit, const void *input, uint32_t kind,
    uint32_t (*original)(void *, const void *, uint32_t),
    uintptr_t *owner_slot, uint64_t *seen_slot) {
  const int enabled_before = unit && *((const uint8_t *)unit + 24) != 0;
  const uint32_t result = original ? original(unit, input, kind) : 0;
  const int enabled_after = unit && *((const uint8_t *)unit + 24) != 0;
#ifdef DEBUG_LOG
  if (enabled_before != enabled_after &&
      competition_frontend_cup_match_active()) {
    const uint32_t edge = __atomic_add_fetch(
        &cup_3d_probe_demo_edges, 1u, __ATOMIC_RELAXED);
    if (edge <= 32u)
      debugPrintf("cup-3d-probe: demo edge=%u path=%s active=%u kind=%u\n",
                  edge,
                  owner_slot == &match_demo_skip_owner
                      ? "fixdemo" : "outofplay",
                  enabled_after != 0, kind);
  }
#endif
  if (!enabled_before && !enabled_after) {
    if (__atomic_load_n(owner_slot, __ATOMIC_ACQUIRE) == (uintptr_t)unit) {
      uintptr_t expected = (uintptr_t)unit;
      if (__atomic_compare_exchange_n(owner_slot, &expected, 0, 0,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        __atomic_store_n(seen_slot, 0, __ATOMIC_RELEASE);
    }
    return result;
  }

  const uint64_t now = armGetSystemTick();
  __atomic_store_n(owner_slot, (uintptr_t)unit, __ATOMIC_RELEASE);
  __atomic_store_n(seen_slot, now, __ATOMIC_RELEASE);
  const uintptr_t request_owner = __atomic_load_n(
      &match_demo_skip_request_owner, __ATOMIC_ACQUIRE);
  const uint64_t request_tick = __atomic_load_n(
      &match_demo_skip_request_tick, __ATOMIC_ACQUIRE);
  if (request_owner == (uintptr_t)unit && request_tick &&
      armTicksToNs(now - request_tick) <= 300000000ULL) {
    uintptr_t expected = request_owner;
    if (__atomic_compare_exchange_n(&match_demo_skip_request_owner, &expected,
                                    0, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      __atomic_store_n(&match_demo_skip_request_tick, 0, __ATOMIC_RELEASE);
      // ThinkUnitSkip::ExecClick returns command 43. Returning it here keeps
      // all UI work on the game's own thread and avoids guessing a PadId.
      return result ? result : 43u;
    }
  }
  return result;
}

static void pause_resume_reveal(void) {
  const uint64_t tick = __atomic_load_n(&pause_resume_transition_tick, __ATOMIC_ACQUIRE);
  if (!tick || __atomic_load_n(&match_pause_skin_ready, __ATOMIC_ACQUIRE)) return;
  const uint64_t now = armGetSystemTick();
  const uint64_t seen = __atomic_load_n(&match_pause_seen_tick, __ATOMIC_ACQUIRE);
  if (armTicksToNs(now - tick) >= 300000000ULL &&
      (!seen || armTicksToNs(now - seen) >= 200000000ULL))
    __atomic_store_n(&pause_resume_transition_tick, 0, __ATOMIC_RELEASE);
}

// Live gameplay is the authoritative end of a result cover. Dropping it here
// rather than only on a timeout keeps the next period from starting behind it.
static void match_result_cover_reveal(void) {
  const uint64_t handoff =
      __atomic_load_n(&match_result_handoff_tick, __ATOMIC_ACQUIRE);
  if (handoff &&
      armTicksToNs(armGetSystemTick() - handoff) < 3000000000ULL)
    return;
  // Gameplay units continue ticking behind result frontends. Until the newly
  // announced page has hidden its native nodes, that heartbeat is stale and
  // must not release the inter-page cover.
  if (__atomic_load_n(&match_result_surface, __ATOMIC_ACQUIRE) != 0u &&
      !__atomic_load_n(&match_result_skin_ready, __ATOMIC_ACQUIRE))
    return;
  if (__atomic_load_n(&match_result_action_tick, __ATOMIC_ACQUIRE))
    __atomic_store_n(&match_result_action_tick, 0, __ATOMIC_RELEASE);
  if (__atomic_load_n(&match_result_cover_tick, __ATOMIC_ACQUIRE))
    __atomic_store_n(&match_result_cover_tick, 0, __ATOMIC_RELEASE);
}

static void kickoff_loading_reveal(void) {
  if (!__atomic_load_n(&kickoff_loading_armed, __ATOMIC_ACQUIRE)) return;
  if (!__atomic_exchange_n(&kickoff_loading_armed, 0, __ATOMIC_ACQ_REL)) return;
  if (__atomic_load_n(&main_menu_2p_transition_kind, __ATOMIC_ACQUIRE) !=
      MAIN_MENU_2P_TRANSITION_VS) return;
  __atomic_store_n(&main_menu_2p_transition_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&main_menu_2p_transition_kind,
                   MAIN_MENU_2P_TRANSITION_NONE, __ATOMIC_RELEASE);
  debugPrintf("pause-v9: VS loading released\n");
  /* The first native entrance/card/live callback is the audio boundary too.
   * Close PCM immediately, before the next Pad update, even after a long
   * synchronous load. Category restoration stays on the existing pad owner. */
  custom_playlist_publish(CUSTOM_PLAYLIST_SCENE_OFF, scene_runtime_ms());
}

static uint32_t (*prematch_card_need_disp_original)(void *);
static uint32_t pes_prematch_card_need_disp(void *screen) {
  const uint32_t visible = prematch_card_need_disp_original(screen);
  // Native demo presentation is active, unlike ThinkUnitSkip which becomes
  // active only later. Preserve the original return and demo flow unchanged.
  if (visible && __atomic_load_n(&kickoff_loading_armed, __ATOMIC_ACQUIRE)) {
    debugPrintf("pause-v9: native prematch card visible\n");
    kickoff_loading_reveal();
  }
  return visible;
}

static uint32_t pes_match_demo_skip_main(void *unit, const void *input,
                                         uint32_t kind) {
  const uint32_t result = match_demo_skip_main_common(
      unit, input, kind, match_demo_skip_main_original,
      &match_demo_skip_owner, &match_demo_skip_seen_tick);
  if (unit && *((uint8_t *)unit + 24)) {
    kickoff_loading_reveal();
    pause_resume_reveal();
    match_result_cover_reveal();
  }
  return result;
}

static uint32_t pes_match_outofplay_skip_main(void *unit, const void *input,
                                              uint32_t kind) {
  return match_demo_skip_main_common(
      unit, input, kind, match_outofplay_skip_main_original,
      &match_outofplay_skip_owner, &match_outofplay_skip_seen_tick);
}

void pes_controller_demo_skip_request(void) {
  /* Queue only a token here. The native listener owns manager access and
   * consumes the request at its next safe invocation. */
  if (fixdemo_trophy_request_skip())
    return;
  uintptr_t owner = 0;
  const uint64_t now = armGetSystemTick();
  if (!match_native_demo_active_at(now, &owner) || !owner)
    return;
  __atomic_store_n(&match_demo_skip_request_tick, now, __ATOMIC_RELEASE);
  __atomic_store_n(&match_demo_skip_request_owner, owner, __ATOMIC_RELEASE);
}

uint32_t pes_controller_ceremony_input_state(void) {
  return fixdemo_trophy_input_state();
}

uintptr_t pes_match_replay_check_skip_entry(void *replay,
                                            const void *context) {
  (void)context;
  if (replay) {
    // Replay is a separate native state from the interactive goal page.  Do
    // not carry GoalDemo ownership across this transition: doing so made the
    // first replay frame look like another Goal Celebration (and also showed
    // A for the opponent's goal).  GoalDemo owns A/B; Replay owns skip-only.
    __atomic_store_n(&match_replay_seen_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_replay_goal_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_seen_tick, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_pad_seen_tick, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_owner_known, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_player_goal, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_helper_consumed, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_action_request,
                     PES_GOAL_DEMO_ACTION_NONE, __ATOMIC_RELEASE);
    const uint32_t cursor =
        __atomic_load_n(&virtual_cursor_context, __ATOMIC_ACQUIRE);
    if (cursor != PES_VIRTUAL_CURSOR_GAMEPLAN)
      __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                       __ATOMIC_RELEASE);
  }
  return match_replay_check_skip_resume;
}

// Resolve goal ownership from the side that was actually awarded the goal.
// IsCpuGoal describes who performed the scoring action, so an own goal can be
// reported as a player action even though the point belongs to the opponent.
// GoalSide follows the scoreboard and is therefore authoritative here.
static uint32_t match_goal_demo_resolve_owner(void *goal_demo,
                                              const void *registry,
                                              uint32_t *player_goal) {
  if (!registry || !player_goal)
    return 0;

  if (match_goal_demo_get_goal_side && exhibition_get_match_my_side) {
    const uint32_t goal_side = match_goal_demo_get_goal_side(registry);
    // Both sides are locally owned in the native 2P lab. GoalSide still
    // selects the correct scorer, but either HOME or AWAY must be allowed to
    // trigger Goal Celebration. The own-goal predicate below remains the
    // authoritative override and will force the action back to skip-only.
    if (goal_side < 2u && pes_controller_native_pad_lab_two_player()) {
      *player_goal = 1u;
      return 1;
    }
    const uint32_t user_side = exhibition_get_match_my_side();
    if (goal_side < 2u && user_side < 2u) {
      *player_goal = goal_side == user_side;
      return 1;
    }
  }

  // Compatibility fallback for goal-demo variants where GoalSide is not yet
  // available.  This is intentionally secondary because it cannot classify
  // own goals correctly.
  if (goal_demo && match_goal_demo_is_cpu_goal) {
    *player_goal = match_goal_demo_is_cpu_goal(goal_demo, registry) ? 0u : 1u;
    return 1;
  }
  return 0;
}

// GoalSide alone cannot identify an own goal: on this mobile build it can
// still describe the side controlling the scorer while the own-goal demo is
// being selected.  Replace the tiny native predicate with an equivalent
// implementation and publish its result to the controller surface.  This is
// event-driven by GoalDemo itself and adds no work to the gameplay hot path.
static uint32_t pes_match_goal_demo_is_own_goal(void *goal_demo) {
  uint32_t demo_kind = 0;
  if (goal_demo)
    memcpy(&demo_kind, (const uint8_t *)goal_demo + 8, sizeof(demo_kind));
  const uint32_t own_goal = (uint32_t)(demo_kind - 0x000300d0u) < 3u;
  if (own_goal) {
    const uint64_t now = armGetSystemTick();
    __atomic_store_n(&match_goal_demo_own_goal, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_own_goal_tick, now, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_player_goal, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_owner_known, 1, __ATOMIC_RELEASE);
  }
  return own_goal;
}

static void match_goal_demo_expire_own_goal(uint64_t now) {
  const uint64_t own_goal_tick = __atomic_load_n(
      &match_goal_demo_own_goal_tick, __ATOMIC_ACQUIRE);
  if (own_goal_tick &&
      armTicksToNs(now - own_goal_tick) <= 2000000000ULL)
    return;
  __atomic_store_n(&match_goal_demo_own_goal, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_own_goal_tick, 0, __ATOMIC_RELEASE);
}

// InteractiveGoalDemoInit is one valid beginning of a new A/B choice page.
// Some match paths reuse the GoalDemo object without calling Init again, so
// the stable pad/button heartbeats also have a bounded session-gap rearm.
uintptr_t pes_match_goal_demo_init_entry(void *goal_demo) {
  (void)goal_demo;
  // IsOwnGoalDemo can run immediately before this reusable page initializer.
  // Preserve that fresh classification; replay end or the bounded expiry
  // retires it before another goal session can inherit it.
  match_goal_demo_expire_own_goal(armGetSystemTick());
  __atomic_store_n(&match_goal_demo_pad_seen_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_helper_consumed, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_action_request,
                   PES_GOAL_DEMO_ACTION_NONE, __ATOMIC_RELEASE);
  return match_goal_demo_init_resume;
}

void pes_controller_goal_demo_request(uint32_t action) {
  if (action != PES_GOAL_DEMO_ACTION_SKIP &&
      action != PES_GOAL_DEMO_ACTION_CELEBRATE)
    return;
  __atomic_store_n(&match_goal_demo_action_request, action, __ATOMIC_RELEASE);
}

void pes_controller_goal_demo_consume(void) {
  __atomic_store_n(&match_goal_demo_helper_consumed, 1, __ATOMIC_RELEASE);

  // Hide only the cached presentation bit immediately. Keep the semantic
  // GoalDemo surface alive until the queued native event is consumed by the
  // game's UI thread.
  uint64_t word = __atomic_load_n(&match_controller_surface_word,
                                  __ATOMIC_ACQUIRE);
  for (;;) {
    const uint32_t payload = (uint32_t)word;
    if ((payload & 0x7u) != PES_CONTROLLER_SURFACE_GOAL_DEMO ||
        !(payload & (1u << 19)))
      break;
    const uint32_t generation = (uint32_t)(word >> 32);
    const uint64_t replacement =
        ((uint64_t)(generation + 1u) << 32) |
        (uint64_t)(payload & ~(1u << 19));
    if (__atomic_compare_exchange_n(&match_controller_surface_word, &word,
                                    replacement, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
      break;
  }
}

uintptr_t pes_match_goal_demo_update_entry(void *goal_demo,
                                           const void *registry,
                                           void *screen_info,
                                           const void *context) {
  (void)screen_info;
  (void)context;
  if (goal_demo && registry) {
    const uint64_t now = armGetSystemTick();
    const uint64_t previous_seen = __atomic_load_n(
        &match_goal_demo_seen_tick, __ATOMIC_ACQUIRE);
    if (!previous_seen ||
        armTicksToNs(now - previous_seen) > 750000000ULL) {
      // InteractiveGoalDemoInit belongs to the reusable GoalDemo object and is
      // not guaranteed for every score. Re-arm on the first update of each
      // actual goal session, while continuous updates keep a consumed helper
      // hidden for the rest of that same celebration.
      match_goal_demo_expire_own_goal(now);
      __atomic_store_n(&match_goal_demo_helper_consumed, 0,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&match_goal_demo_action_request,
                       PES_GOAL_DEMO_ACTION_NONE, __ATOMIC_RELEASE);
    }
    uint32_t player_goal = 0;
    uint32_t owner_known =
        match_goal_demo_resolve_owner(goal_demo, registry, &player_goal);
    if (__atomic_load_n(&match_goal_demo_own_goal, __ATOMIC_ACQUIRE)) {
      owner_known = 1u;
      player_goal = 0u;
    }
    __atomic_store_n(&match_goal_demo_player_goal, player_goal,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_owner_known, owner_known,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_seen_tick, now, __ATOMIC_RELEASE);
    const uint32_t cursor =
        __atomic_load_n(&virtual_cursor_context, __ATOMIC_ACQUIRE);
    if (cursor != PES_VIRTUAL_CURSOR_GAMEPLAN)
      __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                       __ATOMIC_RELEASE);
  }
  return match_goal_demo_update_resume;
}

static void match_goal_demo_refresh_owner(void) {
  uint32_t owner_known = 0;
  uint32_t player_goal = 0;
  if (match_global_registry_get_instance) {
    const void *registry = match_global_registry_get_instance();
    owner_known =
        match_goal_demo_resolve_owner(NULL, registry, &player_goal);
  }
  if (__atomic_load_n(&match_goal_demo_own_goal, __ATOMIC_ACQUIRE)) {
    owner_known = 1u;
    player_goal = 0u;
  }
  __atomic_store_n(&match_goal_demo_owner_known, owner_known,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_demo_player_goal, player_goal,
                   __ATOMIC_RELEASE);
}

static void match_goal_demo_publish_heartbeat(void) {
  const uint64_t now = armGetSystemTick();
  const uint64_t previous_seen = __atomic_load_n(
      &match_goal_demo_pad_seen_tick, __ATOMIC_ACQUIRE);
  const int new_session =
      !previous_seen || armTicksToNs(now - previous_seen) > 500000000ULL;
  if (new_session) {
    match_goal_demo_expire_own_goal(now);
    __atomic_store_n(&match_goal_demo_helper_consumed, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_goal_demo_action_request,
                     PES_GOAL_DEMO_ACTION_NONE, __ATOMIC_RELEASE);
    match_goal_demo_refresh_owner();
  }
  __atomic_store_n(&match_goal_demo_pad_seen_tick, now, __ATOMIC_RELEASE);
  if (!__atomic_load_n(&match_goal_demo_owner_known, __ATOMIC_ACQUIRE))
    match_goal_demo_refresh_owner();
}

// Unlike GoalDemo::UpdateGoalDemo2DInfo, this native pad unit is a small,
// frame-safe heartbeat that is only instantiated while the interactive goal
// actions (Skip/Celebration) are on screen.  Keep the original call intact and
// use the heartbeat only to select the goal-specific controller surface.
static uint32_t pes_match_goal_demo_pad_main(void *unit, const void *input,
                                             uint32_t kind) {
  static unsigned int trace_calls;
  const unsigned int trace_call = ++trace_calls;
  if (trace_call <= 4 || trace_call % 300 == 0)
    debugPrintf("asset-trace-v5: GoalPad enter call=%u unit=%p input=%p kind=%u\n",
                trace_call, unit, input, kind);
  const uint32_t result = match_goal_demo_pad_main_original
                              ? match_goal_demo_pad_main_original(unit, input,
                                                                  kind)
                              : 0;
  if (unit)
    match_goal_demo_publish_heartbeat();
  if (trace_call <= 4 || trace_call % 300 == 0)
    debugPrintf("asset-trace-v5: GoalPad exit call=%u result=%u\n", trace_call, result);
  return result;
}

static void pes_match_goal_button_update(void *window) {
  if (match_goal_button_update_original)
    match_goal_button_update_original(window);
  // ButtonGoalPerformance is the authoritative visible A/B window and remains
  // available on mobile paths where the football pad ThinkUnit supplies a null
  // input record. Publishing from both hooks makes every goal session visible
  // without touching the crash-prone GoalDemo::UpdateGoalDemo2DInfo entry.
  if (window)
    match_goal_demo_publish_heartbeat();
  if (!window || !pes_controller_native_pad_lab_active() ||
      !match_node_set_alpha || !match_setplay_get_root)
    return;

  // ButtonGoalPerformance::PadEventTouchSub maps its two actions to these exact
  // TaskManager events. Dispatch the queued controller action here on the same
  // UI thread, avoiding the old coordinate-based synthetic touch completely.
  const uint32_t action = __atomic_exchange_n(
      &match_goal_demo_action_request, PES_GOAL_DEMO_ACTION_NONE,
      __ATOMIC_ACQ_REL);
  if (action != PES_GOAL_DEMO_ACTION_NONE &&
      match_task_manager_get_instance && match_task_manager_push_msg_event) {
    void *manager = match_task_manager_get_instance();
    if (manager) {
      // PadEventTouchSub maps TouchEventInfo action 0 to ...66 (Skip) and
      // action 1 to ...67 (Goal Celebration). The old ternary was reversed,
      // so A queued Celebration and Skip in the same GoalDemo transition.
      const uint32_t event = action == PES_GOAL_DEMO_ACTION_SKIP
                                 ? 0x01050066u
                                 : 0x01050067u;
      match_task_manager_push_msg_event(manager, event, NULL);
      debugPrintf("asset-trace-v5: goal native event action=%u event=%08x\n",
                  action, event);
    }
  }

  // Keep the stock ButtonObject alive but visually transparent; the only
  // visible legend is now the Switch-sprite overlay.
  void *root = match_setplay_get_root(window);
  if (root)
    match_node_set_alpha(root, 0.0f);
}

static uint32_t pes_match_goal_button_need_disp(void *window) {
  const uint32_t visible = match_goal_button_need_disp_original
                               ? match_goal_button_need_disp_original(window)
                               : 0u;
  __atomic_store_n(&match_goal_button_visible, visible != 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_goal_button_visible_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  return visible;
}

static uint32_t pes_match_scoreboard_need_disp(void *screen) {
  const uint32_t visible = match_scoreboard_need_disp_original
                               ? match_scoreboard_need_disp_original(screen)
                               : 0u;
  __atomic_store_n(&match_scoreboard_visible, visible != 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_scoreboard_visible_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  return visible;
}

static void match_pause_dispatch_pending(void) {
  if (!__atomic_exchange_n(&match_pause_request_pending, 0,
                           __ATOMIC_ACQ_REL) ||
      !match_task_manager_get_instance || !match_task_manager_push_msg_event)
    return;
  void *manager = match_task_manager_get_instance();
  debugPrintf("asset-trace-v5: pause dispatch manager=%p\n", manager);
  if (manager)
    match_task_manager_push_msg_event(manager, 0x01050062u, NULL);
  debugPrintf("asset-trace-v5: pause dispatch returned\n");
}

static void pes_match_pause_button_update(void *window) {
  if (match_pause_button_update_original)
    match_pause_button_update_original(window);
  if (window && match_node_set_alpha && match_setplay_get_root) {
    // Opacity only: the original PauseButton remains alive for its stock
    // lifecycle while the custom overlay owns the visible helper.
    void *root = match_setplay_get_root(window);
    if (root)
      match_node_set_alpha(root, 0.0f);
  }

  // PauseButton::PadEventTouch ultimately emits this exact message.  Queue it
  // here, on the same UE4 update thread that owns the window, instead of
  // relying on a hidden hit-test rectangle (which can be absent during short
  // native match transitions).  This keeps +/- identical for P1 and P2 and
  // avoids routing either button into the football PadCommand stream.
  if (window)
    match_pause_dispatch_pending();
}

int pes_controller_goal_demo_active(void) {
  const uint64_t seen = __atomic_load_n(&match_goal_demo_seen_tick,
                                         __ATOMIC_ACQUIRE);
  const uint64_t pad_seen = __atomic_load_n(&match_goal_demo_pad_seen_tick,
                                             __ATOMIC_ACQUIRE);
  const uint64_t now = armGetSystemTick();
  return (seen && armTicksToNs(now - seen) <= 500000000ULL) ||
         (pad_seen && armTicksToNs(now - pad_seen) <= 500000000ULL);
}

int pes_controller_goal_demo_player_goal(void) {
  return pes_controller_goal_demo_active() &&
         __atomic_load_n(&match_goal_demo_owner_known, __ATOMIC_ACQUIRE) &&
         __atomic_load_n(&match_goal_demo_player_goal, __ATOMIC_ACQUIRE);
}

static uint32_t match_button_setplay_context_from_mask(uint32_t mask) {
  if (mask & (1u << PES_SETPLAY_BUTTON_POSITION_SHIFT))
    return PES_SETPLAY_GOAL_KICK;
  if (mask & (1u << PES_SETPLAY_BUTTON_SHORT_CORNER))
    return PES_SETPLAY_CORNER;
  if (mask & (1u << PES_SETPLAY_BUTTON_SELECT_THROWER))
    return PES_SETPLAY_THROW_IN;
  if (mask & (1u << PES_SETPLAY_BUTTON_SET_PIECE_TAKER))
    return PES_SETPLAY_FREE_KICK;
  return PES_SETPLAY_NONE;
}

static uint32_t match_button_setplay_options_from_mask(uint32_t mask) {
  uint32_t options = 0;
  if (mask & (1u << PES_SETPLAY_BUTTON_POSITION_SHIFT))
    options |= PES_SETPLAY_OPTION_TEAM_UP;
  if (mask & ((1u << PES_SETPLAY_BUTTON_SET_PIECE_TAKER) |
              (1u << PES_SETPLAY_BUTTON_SELECT_THROWER)))
    options |= PES_SETPLAY_OPTION_KICKER;
  if (mask & (1u << PES_SETPLAY_BUTTON_SHORT_CORNER))
    options |= PES_SETPLAY_OPTION_SHORT_CORNER;
  if (mask & (1u << PES_SETPLAY_BUTTON_SWITCH_VIEW))
    options |= PES_SETPLAY_OPTION_CAMERA;
  return options;
}

static uint32_t match_button_setplay_read_mask(const void *window) {
  if (!window)
    return 0;
  const uintptr_t begin =
      *(const uintptr_t *)((const uint8_t *)window + 632);
  const uintptr_t end = *(const uintptr_t *)((const uint8_t *)window + 640);
  if (!begin || end < begin || ((end - begin) & 3u) != 0 ||
      end - begin > 3u * sizeof(uint32_t))
    return 0;
  uint32_t mask = 0;
  const uint32_t *button = (const uint32_t *)begin;
  const uint32_t *button_end = (const uint32_t *)end;
  for (; button < button_end; button++) {
    const uint32_t type = *button;
    if (type <= PES_SETPLAY_BUTTON_SWITCH_VIEW)
      mask |= 1u << type;
  }
  return mask;
}

static void match_kicker_selector_close(void) {
  __atomic_store_n(&match_kicker_selector_open, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_armed, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_pending_action, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_count, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_button_owner, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_owner_pad, UINT32_MAX,
                   __ATOMIC_RELEASE);
}

static char match_kicker_selector_latin_fold(uint32_t codepoint) {
  switch (codepoint) {
  case 0x00c0: case 0x00c1: case 0x00c2: case 0x00c3:
  case 0x00c4: case 0x00c5: case 0x00c6: case 0x0104:
    return 'A';
  case 0x00e0: case 0x00e1: case 0x00e2: case 0x00e3:
  case 0x00e4: case 0x00e5: case 0x00e6: case 0x0105:
    return 'a';
  case 0x00c7: case 0x0106: case 0x0108: case 0x010c:
    return 'C';
  case 0x00e7: case 0x0107: case 0x0109: case 0x010d:
    return 'c';
  case 0x010e: case 0x0110:
    return 'D';
  case 0x010f: case 0x0111:
    return 'd';
  case 0x00c8: case 0x00c9: case 0x00ca: case 0x00cb: case 0x0118:
    return 'E';
  case 0x00e8: case 0x00e9: case 0x00ea: case 0x00eb: case 0x0119:
    return 'e';
  case 0x00cc: case 0x00cd: case 0x00ce: case 0x00cf:
    return 'I';
  case 0x00ec: case 0x00ed: case 0x00ee: case 0x00ef:
    return 'i';
  case 0x0141:
    return 'L';
  case 0x0142:
    return 'l';
  case 0x00d1: case 0x0143: case 0x0147:
    return 'N';
  case 0x00f1: case 0x0144: case 0x0148:
    return 'n';
  case 0x00d2: case 0x00d3: case 0x00d4: case 0x00d5:
  case 0x00d6: case 0x00d8:
    return 'O';
  case 0x00f2: case 0x00f3: case 0x00f4: case 0x00f5:
  case 0x00f6: case 0x00f8:
    return 'o';
  case 0x0158:
    return 'R';
  case 0x0159:
    return 'r';
  case 0x015a: case 0x0160:
    return 'S';
  case 0x00df: case 0x015b: case 0x0161:
    return 's';
  case 0x0164:
    return 'T';
  case 0x0165:
    return 't';
  case 0x00d9: case 0x00da: case 0x00db: case 0x00dc: case 0x016e:
    return 'U';
  case 0x00f9: case 0x00fa: case 0x00fb: case 0x00fc: case 0x016f:
    return 'u';
  case 0x00dd:
    return 'Y';
  case 0x00fd: case 0x00ff:
    return 'y';
  case 0x0179: case 0x017b: case 0x017d:
    return 'Z';
  case 0x017a: case 0x017c: case 0x017e:
    return 'z';
  default:
    return '?';
  }
}

static void match_kicker_selector_copy_name(char *destination,
                                             size_t destination_size,
                                             const char *source) {
  if (!destination || !destination_size)
    return;
  size_t out = 0;
  const unsigned char *cursor = (const unsigned char *)source;
  while (cursor && *cursor && out + 1u < destination_size) {
    uint32_t codepoint = *cursor++;
    if (codepoint >= 0xc2u && codepoint <= 0xdfu &&
        (cursor[0] & 0xc0u) == 0x80u) {
      codepoint = ((codepoint & 0x1fu) << 6) | (*cursor++ & 0x3fu);
    } else if (codepoint >= 0xe0u && codepoint <= 0xefu && cursor[0] &&
               cursor[1] && (cursor[0] & 0xc0u) == 0x80u &&
               (cursor[1] & 0xc0u) == 0x80u) {
      codepoint = ((codepoint & 0x0fu) << 12) |
                  ((cursor[0] & 0x3fu) << 6) | (cursor[1] & 0x3fu);
      cursor += 2;
    }
    destination[out++] = codepoint < 0x80u
                             ? (char)codepoint
                             : match_kicker_selector_latin_fold(codepoint);
  }
  destination[out] = '\0';
}

// ActionButtonBase dispatches every set-play card through this virtual
// method. Intercept only the two player-selector actions before the native
// TouchKickerSelect task is created; every other action remains stock.
static void pes_match_button_setplay_touch_sub(void *window,
                                               const void *touch_info) {
  uint32_t type = 0;
  if (window && touch_info) {
    const uintptr_t begin =
        *(const uintptr_t *)((const uint8_t *)window + 632);
    const uintptr_t end =
        *(const uintptr_t *)((const uint8_t *)window + 640);
    const uint32_t index = *(const uint32_t *)((const uint8_t *)touch_info + 20);
    if (begin && end >= begin && ((end - begin) & 3u) == 0 &&
        end - begin <= 3u * sizeof(uint32_t) &&
        index < (uint32_t)((end - begin) / sizeof(uint32_t)))
      type = ((const uint32_t *)begin)[index];
  }

  if (type != PES_SETPLAY_BUTTON_SET_PIECE_TAKER &&
      type != PES_SETPLAY_BUTTON_SELECT_THROWER) {
    if (match_button_setplay_touch_sub_original)
      match_button_setplay_touch_sub_original(window, touch_info);
    return;
  }

  const uint32_t mask = match_button_setplay_read_mask(window);
  const uint32_t request_pad =
      __atomic_load_n(&match_button_setplay_pending_pad,
                      __ATOMIC_ACQUIRE) & 1u;
  uint32_t context = type == PES_SETPLAY_BUTTON_SELECT_THROWER
                         ? PES_SETPLAY_THROW_IN
                         : match_button_setplay_context_from_mask(mask);
  // Penalties reuse ButtonSetplay's generic taker action and therefore have
  // the same mask as an ordinary free kick. The requesting pad's live role
  // is the authoritative discriminator while this callback is dispatched.
  if (type == PES_SETPLAY_BUTTON_SET_PIECE_TAKER &&
      pes_controller_penalty_role_for_pad(request_pad) ==
          PES_PENALTY_KICKER)
    context = PES_SETPLAY_PENALTY;
  if (context != PES_SETPLAY_CORNER && context != PES_SETPLAY_FREE_KICK &&
      context != PES_SETPLAY_THROW_IN && context != PES_SETPLAY_PENALTY)
    context = type == PES_SETPLAY_BUTTON_SELECT_THROWER
                  ? PES_SETPLAY_THROW_IN
                  : PES_SETPLAY_FREE_KICK;

  // Publish the arm last. ThinkUnitKickerSelect builds the authoritative
  // roster on the match thread before opening the overlay.
  __atomic_store_n(&match_kicker_selector_button_owner, (uintptr_t)window,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_owner, (uintptr_t)window,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_mask, mask, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_visible, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_seen_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_context, context,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_owner_pad,
                   request_pad,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_focus, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_count, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_pending_action, 0,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_open, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_armed, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  if (match_window_set_se)
    match_window_set_se(window, 60u);
}

static uint32_t pes_match_button_setplay_need_disp(void *window) {
  const uint32_t visible = match_button_setplay_need_disp_original
                               ? match_button_setplay_need_disp_original(window)
                               : 0;
  const uintptr_t owner =
      __atomic_load_n(&match_button_setplay_owner, __ATOMIC_ACQUIRE);
  if (!visible || !window) {
    if (owner == (uintptr_t)window) {
      __atomic_store_n(&match_button_setplay_owner, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&match_button_setplay_seen_tick, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&match_button_setplay_mask, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&match_button_setplay_visible, 0, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&match_kicker_selector_button_owner,
                        __ATOMIC_ACQUIRE) == (uintptr_t)window)
      match_kicker_selector_close();
    return visible;
  }

  const uint32_t mask = match_button_setplay_read_mask(window);
  if (__atomic_load_n(&match_button_setplay_mask, __ATOMIC_ACQUIRE) != mask)
    __atomic_store_n(&match_button_setplay_mask, mask, __ATOMIC_RELEASE);
  if (owner != (uintptr_t)window)
    __atomic_store_n(&match_button_setplay_owner, (uintptr_t)window,
                     __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_visible, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_seen_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  return visible;
}

static void pes_match_button_setplay_update(void *window) {
  if (match_button_setplay_update_original)
    match_button_setplay_update_original(window);
  if (!window)
    return;

  // Alpha only: NeedDisp/SetVisible also gate the touch/joy-con action state.
  // This is ButtonSetplay's own root, never the taker selector/pause window.
  if (match_node_set_alpha && match_setplay_get_root) {
    // Same visual root used by ActionButtonBase::SetupSwf, not the outer
    // GetWindow node whose wrapper need not own a Flash MovieClip.
    void *root = match_setplay_get_root(window);
    if (root)
      match_node_set_alpha(root, 0.0f);
  }

  const uint32_t requested = __atomic_load_n(
      &match_button_setplay_pending_type, __ATOMIC_ACQUIRE);
  if (!requested)
    return;
  const uint64_t now = armGetSystemTick();
  const uint64_t request_tick = __atomic_load_n(
      &match_button_setplay_pending_tick, __ATOMIC_ACQUIRE);
  if (!request_tick || armTicksToNs(now - request_tick) > 400000000ULL) {
    uint32_t expected = requested;
    __atomic_compare_exchange_n(&match_button_setplay_pending_type, &expected,
                                0, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return;
  }

  PesControllerSnapshot snapshot;
  pes_controller_surface_snapshot(&snapshot);
  const uint32_t request_generation = __atomic_load_n(
      &match_button_setplay_pending_generation, __ATOMIC_ACQUIRE);
  if (snapshot.surface != PES_CONTROLLER_SURFACE_SETPLAY ||
      snapshot.generation != request_generation ||
      !(snapshot.setplay_button_mask & (1u << requested)) ||
      __atomic_load_n(&match_button_setplay_owner, __ATOMIC_ACQUIRE) !=
          (uintptr_t)window) {
    uint32_t expected = requested;
    __atomic_compare_exchange_n(&match_button_setplay_pending_type, &expected,
                                0, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return;
  }

  const uintptr_t begin = *(const uintptr_t *)((const uint8_t *)window + 632);
  const uintptr_t end = *(const uintptr_t *)((const uint8_t *)window + 640);
  if (!begin || end < begin || ((end - begin) & 3u) != 0 ||
      end - begin > 3u * sizeof(uint32_t)) {
    uint32_t expected = requested;
    __atomic_compare_exchange_n(&match_button_setplay_pending_type, &expected,
                                0, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return;
  }

  uint32_t index = UINT32_MAX;
  const uint32_t count = (uint32_t)((end - begin) / sizeof(uint32_t));
  for (uint32_t i = 0; i < count; i++) {
    if (((const uint32_t *)begin)[i] == requested) {
      index = i;
      break;
    }
  }
  if (index == UINT32_MAX) {
    uint32_t expected = requested;
    __atomic_compare_exchange_n(&match_button_setplay_pending_type, &expected,
                                0, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return;
  }

  // Leave a request pending briefly while the game's native 0.3 s button
  // cooldown is active. This makes a quick Joy-Con edge reliable without
  // bypassing the UI's own debounce rules.
  if (match_action_button_get_disable_timer &&
      match_action_button_get_disable_timer(window, requested) > 0.0f)
    return;

  uint32_t expected = requested;
  if (!__atomic_compare_exchange_n(&match_button_setplay_pending_type,
                                   &expected, 0, 0, __ATOMIC_ACQ_REL,
                                   __ATOMIC_ACQUIRE))
    return;
  __atomic_store_n(&match_button_setplay_pending_tick, 0, __ATOMIC_RELEASE);
  _Alignas(8) uint8_t touch_info[32] = {0};
  *(uint32_t *)(touch_info + 20) = index;
  if (match_action_button_pad_event_touch)
    match_action_button_pad_event_touch(window, touch_info);
  __atomic_store_n(&match_button_setplay_pending_pad, 0,
                   __ATOMIC_RELEASE);
}

void pes_controller_setplay_request(uint32_t button_type,
                                    uint32_t generation) {
  pes_controller_setplay_request_for_pad(button_type, generation, 0);
}

void pes_controller_setplay_request_for_pad(uint32_t button_type,
                                            uint32_t generation,
                                            uint32_t pad) {
  if (button_type > PES_SETPLAY_BUTTON_SWITCH_VIEW)
    return;
  // Input polling invokes both local pads serially. Preserve the first edge
  // until ButtonSetplay consumes it so the other controller cannot steal an
  // overlay while the native UI cooldown is active.
  if (__atomic_load_n(&match_button_setplay_pending_type, __ATOMIC_ACQUIRE))
    return;
  __atomic_store_n(&match_button_setplay_pending_generation, generation,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_pending_pad, pad == 1 ? 1u : 0u,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_pending_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_button_setplay_pending_type, button_type,
                   __ATOMIC_RELEASE);
}

void pes_controller_pause_request(void) {
  pes_controller_pause_request_for_pad(0);
}

void pes_controller_pause_request_for_pad(uint32_t pad) {
  __atomic_store_n(&pause_open_cover_tick, armGetSystemTick(), __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_owner_pad, pad == 1 ? 1u : 0u,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_request_pending, 1, __ATOMIC_RELEASE);
}

uint32_t pes_controller_pause_owner_pad(void) {
  const uint32_t owner = __atomic_load_n(&match_pause_owner_pad,
                                         __ATOMIC_ACQUIRE);
  return owner == 1u ? 1u : 0u;
}

static void match_native_setplay_publish(uint32_t context) {
  if (__atomic_load_n(&match_native_setplay_context, __ATOMIC_RELAXED) !=
      context)
    __atomic_store_n(&match_native_setplay_context, context,
                     __ATOMIC_RELEASE);
  if (context != PES_SETPLAY_FREE_KICK) {
    __atomic_store_n(&match_native_free_kick_offside, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_native_free_kick_seen_tick, 0, __ATOMIC_RELEASE);
  }
}

// Flow::InitFreeKickKind reads FoulKind from the live MatchInfo object at
// GlobalRegistry + 0x4f0. FoulKind 1 is OFFSIDE; using this native state keeps
// the helper hidden only for indirect offside restarts, without guessing from
// field position or how long the stoppage has been active.
static uint32_t match_current_free_kick_is_offside(void) {
  if (!match_global_registry_get_instance)
    return 0u;
  const void *registry = match_global_registry_get_instance();
  if (!registry)
    return 0u;
  const void *match_info = NULL;
  memcpy(&match_info, (const uint8_t *)registry + 0x4f0,
         sizeof(match_info));
  if (!match_info)
    return 0u;
  uint32_t foul_kind = 0u;
  memcpy(&foul_kind, (const uint8_t *)match_info + 0x1548,
         sizeof(foul_kind));
  return foul_kind == 1u;
}

static void match_native_free_kick_publish(void) {
  match_native_setplay_publish(PES_SETPLAY_FREE_KICK);
  __atomic_store_n(&match_native_free_kick_offside,
                   match_current_free_kick_is_offside(), __ATOMIC_RELEASE);
  __atomic_store_n(&match_native_free_kick_seen_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
}

static uint32_t match_native_penalty_input_pad(const void *input) {
  if (!input)
    return 0;
  uint32_t player_no = UINT32_MAX;
  memcpy(&player_no, (const char *)input + 0x24, sizeof(player_no));
  if (player_no < 22u)
    return player_no >= 11u ? 1u : 0u;
  const void *cursor = *(void *const *)((const char *)input + 0x18);
  int32_t stored_pad = -1;
  if (cursor)
    memcpy(&stored_pad, (const char *)cursor + 16, sizeof(stored_pad));
  return stored_pad == 1 ? 1u : 0u;
}

static void match_native_penalty_publish_for_pad(uint32_t role,
                                                 uint32_t pad) {
  if (pad > 1u || (role != PES_PENALTY_KICKER &&
                   role != PES_PENALTY_GOALKEEPER))
    return;
  if (__atomic_load_n(&match_penalty_role_by_pad[pad], __ATOMIC_RELAXED) !=
      role)
    __atomic_store_n(&match_penalty_role_by_pad[pad], role,
                     __ATOMIC_RELEASE);
  __atomic_store_n(&match_penalty_role_source_by_pad[pad],
                   pes_controller_native_pad_lab_two_player() ? 1u : 0u,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_penalty_seen_tick_by_pad[pad], armGetSystemTick(),
                   __ATOMIC_RELEASE);
  // A two-player penalty always has one kicker and one goalkeeper.  The
  // mobile list can expose only the active side's unit during an idle frame,
  // so seed the opposite controller immediately instead of leaving P2 with
  // no role until its own list wakes up.
  if (pes_controller_native_pad_lab_two_player()) {
    const uint32_t other = pad ^ 1u;
    const uint32_t opposite = role == PES_PENALTY_KICKER
                                  ? PES_PENALTY_GOALKEEPER
                                  : PES_PENALTY_KICKER;
    __atomic_store_n(&match_penalty_role_by_pad[other], opposite,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_penalty_seen_tick_by_pad[other],
                     armGetSystemTick(), __ATOMIC_RELEASE);
  }
}

void pes_controller_penalty_touch_owner_set(uint32_t pad, uint32_t role) {
  if (pad > 1u || (role != PES_PENALTY_KICKER &&
                   role != PES_PENALTY_GOALKEEPER))
    return;
  __atomic_store_n(&match_penalty_touch_owner_pad, pad, __ATOMIC_RELEASE);
  __atomic_store_n(&match_penalty_touch_owner_role, role, __ATOMIC_RELEASE);
  __atomic_store_n(&match_penalty_touch_owner_started_tick,
                   armGetSystemTick(), __ATOMIC_RELEASE);
}

static int pes_controller_penalty_touch_owner_blocks(
    uint32_t callback_role, const void *input) {
  const uint64_t started = __atomic_load_n(
      &match_penalty_touch_owner_started_tick, __ATOMIC_ACQUIRE);
  if (!started || armTicksToNs(armGetSystemTick() - started) > 350000000ULL)
    return 0;
  const uint32_t owner_role = __atomic_load_n(
      &match_penalty_touch_owner_role, __ATOMIC_ACQUIRE);
  const uint32_t owner_pad = __atomic_load_n(
      &match_penalty_touch_owner_pad, __ATOMIC_ACQUIRE);
  return owner_role != PES_PENALTY_NONE &&
         (owner_role != callback_role ||
          owner_pad != match_native_penalty_input_pad(input));
}

static void match_native_penalty_publish(uint32_t role, const void *input) {
  const uint32_t pad = match_native_penalty_input_pad(input);
  if (pad > 1u)
    return;
  // A list-published role must not be overwritten by the other shared mobile
  // unit callback.  Refresh its heartbeat, but retain the pad-owned role.
  if (__atomic_load_n(&match_penalty_role_source_by_pad[pad],
                      __ATOMIC_ACQUIRE) == 1u) {
    __atomic_store_n(&match_penalty_seen_tick_by_pad[pad],
                     armGetSystemTick(), __ATOMIC_RELEASE);
    return;
  }
  match_native_penalty_publish_for_pad(role, pad);
}

static uint32_t pes_match_penalty_kicker_main(void *unit,
                                               const void *input,
                                               uint32_t kind) {
  const uint32_t pad = match_native_penalty_input_pad(input);
  const int native_ready = pes_controller_native_penalty_ready(
      pad, PES_PENALTY_KICKER);
  const uint32_t result =
      !native_ready &&
              !pes_controller_penalty_touch_owner_blocks(PES_PENALTY_KICKER,
                                                          input) &&
              match_penalty_kicker_main_original
          ? match_penalty_kicker_main_original(unit, input, kind)
          : 0;
  // The list heartbeat is authoritative when available; this remains a
  // fallback for Exhibition and the first penalty frame.
  if (unit && input)
    match_native_penalty_publish(PES_PENALTY_KICKER, input);
  return result;
}

static uint32_t pes_match_penalty_goalkeeper_main(void *unit,
                                                   const void *input,
                                                   uint32_t kind) {
  const uint32_t pad = match_native_penalty_input_pad(input);
  const int native_ready = pes_controller_native_penalty_ready(
      pad, PES_PENALTY_GOALKEEPER);
  const uint32_t result =
      !native_ready &&
              !pes_controller_penalty_touch_owner_blocks(
                  PES_PENALTY_GOALKEEPER, input) &&
              match_penalty_goalkeeper_main_original
          ? match_penalty_goalkeeper_main_original(unit, input, kind)
          : 0;
  if (unit && input)
    match_native_penalty_publish(PES_PENALTY_GOALKEEPER, input);
  return result;
}

static uint32_t pes_match_penalty_goalkeeper_move_main(void *unit,
                                                        const void *input,
                                                        uint32_t kind) {
  const uint32_t pad = match_native_penalty_input_pad(input);
  const int native_ready = pes_controller_native_penalty_ready(
      pad, PES_PENALTY_GOALKEEPER);
  const uint32_t result =
      !native_ready &&
              !pes_controller_penalty_touch_owner_blocks(
                  PES_PENALTY_GOALKEEPER, input) &&
              match_penalty_goalkeeper_move_main_original
          ? match_penalty_goalkeeper_move_main_original(unit, input, kind)
          : 0;
  // The nested GKMove unit is the object that actually consumes ScreenTap's
  // right-half swipe and calculates the save angle. Its heartbeat is the
  // authoritative keeper state even if the outer unit changes lifecycle.
  if (unit && input)
    match_native_penalty_publish(PES_PENALTY_GOALKEEPER, input);
  return result;
}

uint32_t pes_controller_penalty_role_for_pad(uint32_t pad) {
  if (pad > 1u)
    return PES_PENALTY_NONE;
  const uint64_t seen = __atomic_load_n(&match_penalty_seen_tick_by_pad[pad],
                                         __ATOMIC_ACQUIRE);
  if (!seen ||
      armTicksToNs(armGetSystemTick() - seen) > 600000000ULL)
  {
    __atomic_store_n(&match_penalty_role_by_pad[pad], PES_PENALTY_NONE,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_penalty_role_source_by_pad[pad], 0,
                     __ATOMIC_RELEASE);
    return PES_PENALTY_NONE;
  }
  return __atomic_load_n(&match_penalty_role_by_pad[pad], __ATOMIC_ACQUIRE);
}

uint32_t pes_controller_penalty_role(void) {
  const uint32_t p1 = pes_controller_penalty_role_for_pad(0);
  return p1 != PES_PENALTY_NONE ? p1
                                : pes_controller_penalty_role_for_pad(1);
}

void pes_controller_cinematic_update(int gameplay_active, int control_mode,
                                     int excluded, uint64_t now_ms) {
  (void)excluded;
  (void)now_ms;
  const int known_mode = control_mode == PES_MOBILE_CONTROL_OFFENSE ||
                         control_mode == PES_MOBILE_CONTROL_DEFENSE;
  if (gameplay_active && known_mode)
    pes_controller_result_cursor_clear();
  // The old ScreenTap gap heuristic confused set pieces and the first live
  // kickoff frame with cinematics. Replay and demo skip now have exact native
  // lifecycle hooks, so the heuristic must remain disabled.
}

int pes_controller_cinematic_skip_active(void) {
  return fixdemo_trophy_ui_active() ||
         match_native_demo_active_at(armGetSystemTick(), NULL);
}

int pes_controller_replay_active(void) {
  return match_native_replay_active_at(armGetSystemTick());
}

int pes_controller_replay_goal_active(void) {
  // Interactive GoalDemo owns A/B. Native Replay is always skip-only.
  return 0;
}

void pes_controller_replay_feedback_set(uint32_t feedback) {
  __atomic_store_n(&match_replay_feedback_value, feedback, __ATOMIC_RELEASE);
  __atomic_store_n(&match_replay_feedback_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
}

uint32_t pes_controller_replay_feedback(void) {
  const uint64_t tick = __atomic_load_n(&match_replay_feedback_tick,
                                        __ATOMIC_ACQUIRE);
  if (!tick || armTicksToNs(armGetSystemTick() - tick) > 750000000ULL)
    return PES_REPLAY_FEEDBACK_NONE;
  return __atomic_load_n(&match_replay_feedback_value, __ATOMIC_ACQUIRE);
}

void pes_controller_surface_snapshot(PesControllerSnapshot *snapshot) {
  if (!snapshot)
    return;
  memset(snapshot, 0, sizeof(*snapshot));
  const uint64_t now = armGetSystemTick();

  uint32_t surface = PES_CONTROLLER_SURFACE_NONE;
  uint32_t setplay_context = PES_SETPLAY_NONE;
  uint32_t setplay_options = 0;
  uint32_t setplay_mask = 0;
  uint32_t goal_player = 0;
  uint32_t goal_helper_visible = 0;

  const uint64_t goal_seen = __atomic_load_n(
      &match_goal_demo_seen_tick, __ATOMIC_ACQUIRE);
  const uint64_t goal_pad_seen = __atomic_load_n(
      &match_goal_demo_pad_seen_tick, __ATOMIC_ACQUIRE);
  const int goal_active =
      (goal_seen && armTicksToNs(now - goal_seen) <= 500000000ULL) ||
      (goal_pad_seen && armTicksToNs(now - goal_pad_seen) <= 500000000ULL);
  // Replay can be constructed before ButtonGoalPerformance has finished. The
  // InteractiveGoalDemo pad unit exists only while the A/B page is actionable,
  // so its heartbeat is more specific and must win during that overlap.
  if (fixdemo_trophy_ui_active()) {
    // A Cup-final ceremony owns Skip while overview is held. An old goal or
    // replay heartbeat must not route this input to a retired native owner.
    surface = PES_CONTROLLER_SURFACE_CINEMATIC;
  } else if (goal_active) {
    surface = PES_CONTROLLER_SURFACE_GOAL_DEMO;
    goal_player =
        __atomic_load_n(&match_goal_demo_owner_known, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&match_goal_demo_player_goal, __ATOMIC_ACQUIRE);
    // The surface lifetime intentionally tolerates a 500 ms heartbeat gap,
    // but the visible A/B legend must not survive the black hand-off into or
    // out of Replay.  Require a recent interactive-button heartbeat for the
    // legend while keeping the broader GoalDemo owner alive for input.
    const uint64_t button_visible_tick = __atomic_load_n(
        &match_goal_button_visible_tick, __ATOMIC_ACQUIRE);
    goal_helper_visible = goal_pad_seen && button_visible_tick &&
        armTicksToNs(now - goal_pad_seen) <= 120000000ULL &&
        armTicksToNs(now - button_visible_tick) <= 80000000ULL &&
        __atomic_load_n(&match_goal_button_visible, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&match_goal_demo_helper_consumed,
                         __ATOMIC_ACQUIRE);
  } else if (match_native_replay_active_at(now)) {
    surface = PES_CONTROLLER_SURFACE_REPLAY;
  } else {
    if (match_native_demo_active_at(now, NULL)) {
      surface = PES_CONTROLLER_SURFACE_CINEMATIC;
    } else {
      const uint64_t setplay_seen = __atomic_load_n(
          &match_button_setplay_seen_tick, __ATOMIC_ACQUIRE);
      const uintptr_t setplay_owner = __atomic_load_n(
          &match_button_setplay_owner, __ATOMIC_ACQUIRE);
      const uint32_t setplay_visible = __atomic_load_n(
          &match_button_setplay_visible, __ATOMIC_ACQUIRE);
      if (setplay_visible && setplay_owner && setplay_seen &&
          armTicksToNs(now - setplay_seen) <= 500000000ULL) {
        setplay_mask = __atomic_load_n(&match_button_setplay_mask,
                                       __ATOMIC_ACQUIRE);
        setplay_context = match_button_setplay_context_from_mask(setplay_mask);
        // PositionShift is not a unique goal-kick marker: long free kicks
        // can expose the same stock button. Prefer the live FK owner and
        // do not advertise its unsupported position/camera action.
        const uint64_t free_kick_seen = __atomic_load_n(
            &match_native_free_kick_seen_tick, __ATOMIC_ACQUIRE);
        if (free_kick_seen && armTicksToNs(now - free_kick_seen) <= 500000000ULL &&
            __atomic_load_n(&match_native_setplay_context, __ATOMIC_ACQUIRE) ==
                PES_SETPLAY_FREE_KICK &&
            !(setplay_mask & ((1u << PES_SETPLAY_BUTTON_SHORT_CORNER) |
                              (1u << PES_SETPLAY_BUTTON_SELECT_THROWER)))) {
          setplay_context = PES_SETPLAY_FREE_KICK;
          setplay_mask &= (1u << PES_SETPLAY_BUTTON_SET_PIECE_TAKER);
        }
        if (setplay_context != PES_SETPLAY_NONE) {
          setplay_options =
              match_button_setplay_options_from_mask(setplay_mask);
          surface = PES_CONTROLLER_SURFACE_SETPLAY;
        } else {
          setplay_mask = 0;
        }
      }
    }
  }

  const uint32_t payload =
      (surface & 0x7u) | ((setplay_context & 0x7u) << 3) |
      ((setplay_options & 0xfu) << 6) | ((setplay_mask & 0xffu) << 10) |
      ((goal_player & 1u) << 18) |
      ((goal_helper_visible & 1u) << 19);
  uint64_t word = __atomic_load_n(&match_controller_surface_word,
                                  __ATOMIC_ACQUIRE);
  for (;;) {
    const uint32_t previous_payload = (uint32_t)word;
    const uint32_t previous_generation = (uint32_t)(word >> 32);
    if (previous_payload == payload)
      break;
    const uint64_t replacement =
        ((uint64_t)(previous_generation + 1u) << 32) | payload;
    if (__atomic_compare_exchange_n(&match_controller_surface_word, &word,
                                    replacement, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      word = replacement;
      break;
    }
  }

  snapshot->generation = (uint32_t)(word >> 32);
  snapshot->surface = surface;
  snapshot->setplay_context = setplay_context;
  snapshot->setplay_options = setplay_options;
  snapshot->setplay_button_mask = setplay_mask;
  snapshot->goal_player = goal_player;
  snapshot->goal_helper_visible = goal_helper_visible;
  const uint64_t feedback_tick = __atomic_load_n(
      &match_replay_feedback_tick, __ATOMIC_ACQUIRE);
  if (feedback_tick &&
      armTicksToNs(now - feedback_tick) <= 750000000ULL)
    snapshot->replay_feedback = __atomic_load_n(
        &match_replay_feedback_value, __ATOMIC_ACQUIRE);
}

void pes_controller_surface_cached_snapshot(PesControllerSnapshot *snapshot) {
  if (!snapshot)
    return;
  memset(snapshot, 0, sizeof(*snapshot));
  const uint64_t word = __atomic_load_n(&match_controller_surface_word,
                                        __ATOMIC_ACQUIRE);
  const uint32_t payload = (uint32_t)word;
  snapshot->generation = (uint32_t)(word >> 32);
  snapshot->surface = payload & 0x7u;
  snapshot->setplay_context = (payload >> 3) & 0x7u;
  snapshot->setplay_options = (payload >> 6) & 0xfu;
  snapshot->setplay_button_mask = (payload >> 10) & 0xffu;
  snapshot->goal_player = (payload >> 18) & 1u;
  snapshot->goal_helper_visible = (payload >> 19) & 1u;
}

static uint32_t pes_match_goalkick_main(void *unit, const void *input,
                                        uint32_t kind) {
  const uint32_t result = match_goalkick_main_original
                              ? match_goalkick_main_original(unit, input, kind)
                              : 0;
  if (unit && input)
    match_native_setplay_publish(PES_SETPLAY_GOAL_KICK);
  return result;
}

static uintptr_t *find_vtable_method_slot(so_module *,const char *,uintptr_t,uint32_t);
#include "corner_tactics_native.inc"

static uint32_t pes_match_corner_main(void *unit, const void *input,
                                      uint32_t kind) {
  const uint32_t result = corner_native_main(unit,input,kind,
                                             match_corner_main_original);
  if (unit && input) {
    match_native_setplay_publish(PES_SETPLAY_CORNER);
  }
  return result;
}

static uint32_t pes_match_freekick_main(void *unit, const void *input,
                                        uint32_t kind) {
  const uint32_t result = match_freekick_main_original
                              ? match_freekick_main_original(unit, input, kind)
                              : 0;
  if (unit && input) {
    match_native_free_kick_publish();
  }
  return result;
}

// FreeKickTactics::Main is not dispatched on every variant of the basic free
// kick page.  Its native IsDisp query is, however, evaluated while the page is
// visible; use it as a read-only fallback heartbeat so the lower Switch View
// action cannot be mistaken for a throw-in camera page.
static uint32_t pes_match_freekick_is_disp(const void *unit) {
  const uint32_t result = match_freekick_is_disp_original
                              ? match_freekick_is_disp_original(unit)
                              : 0;
  if (unit && result)
    match_native_free_kick_publish();
  return result;
}

static const char *match_kicker_selector_position_label(uint32_t position) {
  // tmpdb/match Position follows the same compact role order used by the
  // stock formation and TouchKickerSelect screens.
  static const char *const labels[] = {
      "GK", "CB", "LB", "RB", "DMF", "CMF", "LMF",
      "RMF", "AMF", "LWF", "RWF", "SS", "CF",
  };
  return position < sizeof(labels) / sizeof(labels[0])
             ? labels[position]
             : "-";
}

static int match_kicker_selector_build(const void *input) {
  if (!input || !match_global_registry_get_instance ||
      !match_global_registry_get_order_info ||
      !match_order_info_get_member_id ||
      !exhibition_tmpdb_manager_get_instance ||
      !match_tmpdb_match_get_player || !match_tmpdb_player_get_name)
    return 0;

  const uint32_t player_no =
      *(const uint32_t *)((const uint8_t *)input + 36);
  const uint32_t side = (uint32_t)(player_no - 11u) < 11u ? 1u : 0u;
  const uint32_t current_order = player_no - side * 11u;
  const void *registry = match_global_registry_get_instance();
  const void *order_info = registry
                               ? match_global_registry_get_order_info(registry,
                                                                      side)
                               : NULL;
  void *manager = exhibition_tmpdb_manager_get_instance();
  void *tmpdb_data = NULL;
  if (manager)
    memcpy(&tmpdb_data, (const uint8_t *)manager + 72,
           sizeof(tmpdb_data));
  const void *match = tmpdb_data
                          ? (const uint8_t *)tmpdb_data + 0x4b38
                          : NULL;
  if (!registry || !order_info || !match)
    return 0;

  const void *team_ai_info =
      match_global_registry_get_team_ai_info
          ? match_global_registry_get_team_ai_info(registry, side)
          : NULL;
  // TouchKickerSelect::SetupSwf_PlayerPortrait obtains the live formation
  // role from TeamAIInfo's embedded TeamParameter at this exact offset.
  const void *team_parameter =
      team_ai_info ? (const uint8_t *)team_ai_info + 0x8e08 : NULL;

  void *live = NULL;
  memcpy(&live, (const uint8_t *)registry + 1264, sizeof(live));
  MatchKickerSelectorPlayer valid[MATCH_KICKER_SELECTOR_MAX_PLAYERS];
  uint8_t eligible[MATCH_KICKER_SELECTOR_MAX_PLAYERS] = {0};
  uint32_t valid_count = 0;
  uint32_t eligible_count = 0;
  const uint32_t selector_context = __atomic_load_n(
      &match_kicker_selector_context, __ATOMIC_ACQUIRE);
  // The stock TouchKickerSelect uses these event-specific
  // ANALYZE_PARA_KIND values for the number shown at the row's right edge.
  uint32_t ability_kind = UINT32_MAX;
  switch (selector_context) {
  case PES_SETPLAY_CORNER:
    ability_kind = 13u;
    break;
  case PES_SETPLAY_FREE_KICK:
    ability_kind = 20u;
    break;
  case PES_SETPLAY_PENALTY:
    ability_kind = 21u;
    break;
  case PES_SETPLAY_THROW_IN:
    ability_kind = 22u;
    break;
  default:
    break;
  }
  for (uint32_t order = 0; order < 11u; order++) {
    const uint32_t member =
        match_order_info_get_member_id(order_info, order);
    if (member == UINT32_MAX || member == 0xffu || member >= 40u)
      continue;
    const void *player = match_tmpdb_match_get_player(
        match, &side, &member);
    const char *name = player ? match_tmpdb_player_get_name(player) : NULL;
    if (!player || !name || !name[0])
      continue;

    MatchKickerSelectorPlayer *entry = &valid[valid_count];
    memset(entry, 0, sizeof(*entry));
    entry->order_no = order;
    entry->current = order == current_order;
    memcpy(&entry->player_id, (const uint8_t *)player + 48,
           sizeof(entry->player_id));
    entry->portrait_id = prematch_gameplan_portrait_id(player, NULL);
    match_kicker_selector_copy_name(entry->name, sizeof(entry->name), name);
    const uint32_t position =
        team_parameter && match_team_parameter_get_role
            ? match_team_parameter_get_role(team_parameter, order, 0u, 3u)
            : UINT32_MAX;
    snprintf(entry->position, sizeof(entry->position), "%s",
             match_kicker_selector_position_label(position));
    uint32_t preferred_foot = 0;
    if (match_tmpdb_player_get_data)
      match_tmpdb_player_get_data(player, 42u, &preferred_foot);
    snprintf(entry->foot, sizeof(entry->foot), "%s FOOT",
             preferred_foot ? "LEFT" : "RIGHT");
    if (match_tmpdb_get_analyze_parameter && ability_kind != UINT32_MAX)
      entry->ability =
          match_tmpdb_get_analyze_parameter(player, ability_kind) & 0xffu;

    const int can_select =
        !live || *((const uint8_t *)live + 0x1708 + side * 11u + order) != 0;
    eligible[valid_count] = can_select;
    eligible_count += can_select != 0;
    valid_count++;
  }
  if (!valid_count)
    return 0;

  const uint32_t next_bank =
      (__atomic_load_n(&match_kicker_selector_bank, __ATOMIC_ACQUIRE) ^ 1u) &
      1u;
  MatchKickerSelectorPlayer *published =
      match_kicker_selector_players[next_bank];
  memset(published, 0,
         sizeof(match_kicker_selector_players[next_bank]));
  uint32_t count = 0;
  // Always open on page one. Following the currently assigned taker made the
  // overlay appear to start on page two for common corner/free-kick takers.
  const uint32_t focus = 0;
  // Put the active taker in slot zero, then retain formation order for every
  // other eligible player. Page one therefore opens consistently and always
  // contains the visible CURRENT marker.
  for (uint32_t pass = 0; pass < 2u; pass++) {
    for (uint32_t index = 0; index < valid_count; index++) {
      const uint32_t is_current = valid[index].current != 0;
      if ((pass == 0u) != is_current)
        continue;
      if (eligible_count && !eligible[index] && !is_current)
        continue;
      published[count++] = valid[index];
    }
  }
  if (!count)
    return 0;

  // The inactive bank is complete before the release-published bank/count.
  // Overlay rendering therefore never observes a half-written player name.
  __atomic_store_n(&match_kicker_selector_bank, next_bank, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_count, count, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_focus, focus, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_open, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&match_kicker_selector_armed, 0, __ATOMIC_RELEASE);
  return 1;
}

// ThinkUnitKickerSelect is present throughout every set piece, even when its
// mobile list task is not created. A custom confirmation emits the exact
// native PadCommand (45) and option byte used by the stock selector.
static uint32_t pes_match_kicker_select_main(void *unit, const void *input,
                                             uint32_t kind) {
  const uint32_t result = match_kicker_select_main_original
                              ? match_kicker_select_main_original(unit, input,
                                                                  kind)
                              : 0;
  if (!unit || !input || kind != 0x61u)
    return result;

  const uint32_t selector_owner = __atomic_load_n(
      &match_kicker_selector_owner_pad, __ATOMIC_ACQUIRE);
  if (selector_owner <= 1u &&
      match_native_penalty_input_pad(input) != selector_owner)
    return result;

  uint32_t action = __atomic_load_n(
      &match_kicker_selector_pending_action, __ATOMIC_ACQUIRE);
  if (action == PES_PAUSE_INPUT_BACK) {
    __atomic_store_n(&match_kicker_selector_pending_action, 0,
                     __ATOMIC_RELEASE);
    match_kicker_selector_close();
    return result;
  }
  if (result) {
    if (__atomic_load_n(&match_kicker_selector_open, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&match_kicker_selector_armed, __ATOMIC_ACQUIRE))
      match_kicker_selector_close();
    return result;
  }

  if (__atomic_load_n(&match_kicker_selector_armed, __ATOMIC_ACQUIRE)) {
    if (match_kicker_select_is_disp_enable &&
        !match_kicker_select_is_disp_enable(input))
      return result;
    if (!match_kicker_selector_build(input))
      return result;
  }

  if (!__atomic_load_n(&match_kicker_selector_open, __ATOMIC_ACQUIRE))
    return result;
  action = __atomic_exchange_n(&match_kicker_selector_pending_action, 0,
                               __ATOMIC_ACQ_REL);
  if (action != PES_PAUSE_INPUT_DECIDE)
    return result;
  if (match_kicker_select_is_disp_enable &&
      !match_kicker_select_is_disp_enable(input))
    return result;

  const uint32_t count = __atomic_load_n(&match_kicker_selector_count,
                                          __ATOMIC_ACQUIRE);
  uint32_t focus = __atomic_load_n(&match_kicker_selector_focus,
                                   __ATOMIC_ACQUIRE);
  if (!count)
    return result;
  if (focus >= count)
    focus = count - 1u;
  const uint32_t bank =
      __atomic_load_n(&match_kicker_selector_bank, __ATOMIC_ACQUIRE) & 1u;
  const uint32_t order_no =
      match_kicker_selector_players[bank][focus].order_no;
  if (order_no >= 11u)
    return result;

  const uint32_t player_no =
      *(const uint32_t *)((const uint8_t *)input + 36);
  const uint32_t side_offset =
      (uint32_t)(player_no - 11u) < 11u ? 11u : 0u;
  *(uint16_t *)((uint8_t *)unit + 56) = 0;
  *((uint8_t *)unit + 25) = (uint8_t)(order_no + side_offset);
  match_kicker_selector_close();
  return 45u;
}

// This unit owns the small camera/action page shared by set pieces. It remains
// a fallback only for a throw-in variant that has no dedicated pad Main.
static uint32_t pes_match_setplay_camera_main(void *unit, const void *input,
                                              uint32_t kind) {
  const uint32_t result = match_setplay_camera_main_original
                              ? match_setplay_camera_main_original(unit, input,
                                                                    kind)
                              : 0;
  if (unit && input) {
    const uint32_t native_context =
        __atomic_load_n(&match_native_setplay_context, __ATOMIC_ACQUIRE);
    if (native_context == PES_SETPLAY_NONE ||
        native_context == PES_SETPLAY_THROW_IN) {
      match_native_setplay_publish(PES_SETPLAY_THROW_IN);
    }
  }
  return result;
}

uint32_t pes_controller_setplay_context(void) {
  PesControllerSnapshot snapshot;
  pes_controller_surface_snapshot(&snapshot);
  return snapshot.surface == PES_CONTROLLER_SURFACE_SETPLAY
             ? snapshot.setplay_context
             : PES_SETPLAY_NONE;
}

uint32_t pes_controller_setplay_options(void) {
  PesControllerSnapshot snapshot;
  pes_controller_surface_snapshot(&snapshot);
  return snapshot.surface == PES_CONTROLLER_SURFACE_SETPLAY
             ? snapshot.setplay_options
             : 0;
}

int pes_controller_free_kick_offside(void) {
  const uint64_t seen = __atomic_load_n(&match_native_free_kick_seen_tick,
                                         __ATOMIC_ACQUIRE);
  return seen &&
         armTicksToNs(armGetSystemTick() - seen) <= 500000000ULL &&
         __atomic_load_n(&match_native_free_kick_offside,
                         __ATOMIC_ACQUIRE) != 0;
}

int pes_controller_set_piece_selector_active(void) {
  const int active =
      __atomic_load_n(&match_kicker_selector_open, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&match_kicker_selector_armed, __ATOMIC_ACQUIRE);
  if (!active)
    return 0;
  const uintptr_t owner = __atomic_load_n(
      &match_kicker_selector_button_owner, __ATOMIC_ACQUIRE);
  const uint64_t seen = __atomic_load_n(&match_button_setplay_seen_tick,
                                         __ATOMIC_ACQUIRE);
  if (!owner || !seen ||
      armTicksToNs(armGetSystemTick() - seen) > 750000000ULL) {
    match_kicker_selector_close();
    return 0;
  }
  return 1;
}

uint32_t pes_controller_set_piece_selector_owner_pad(void) {
  const uint32_t owner = __atomic_load_n(&match_kicker_selector_owner_pad,
                                          __ATOMIC_ACQUIRE);
  return owner == 1u ? 1u : 0u;
}

uint32_t pes_controller_set_piece_selector_focus(void) {
  return __atomic_load_n(&match_kicker_selector_focus, __ATOMIC_ACQUIRE);
}

uint32_t pes_controller_set_piece_selector_count(void) {
  return __atomic_load_n(&match_kicker_selector_count, __ATOMIC_ACQUIRE);
}

const char *pes_controller_set_piece_selector_title(void) {
  switch (__atomic_load_n(&match_kicker_selector_context,
                          __ATOMIC_ACQUIRE)) {
  case PES_SETPLAY_CORNER:
    return "Corner Kick";
  case PES_SETPLAY_THROW_IN:
    return "Thrower";
  case PES_SETPLAY_FREE_KICK:
    return "Free Kick";
  case PES_SETPLAY_PENALTY:
    return "PK Taker";
  default:
    return "Set Piece Taker";
  }
}

const char *pes_controller_set_piece_selector_name_at(uint32_t index) {
  const uint32_t count = __atomic_load_n(&match_kicker_selector_count,
                                          __ATOMIC_ACQUIRE);
  if (index >= count)
    return "";
  const uint32_t bank =
      __atomic_load_n(&match_kicker_selector_bank, __ATOMIC_ACQUIRE) & 1u;
  return match_kicker_selector_players[bank][index].name;
}

const char *pes_controller_set_piece_selector_foot_at(uint32_t index) {
  const uint32_t count = __atomic_load_n(&match_kicker_selector_count,
                                          __ATOMIC_ACQUIRE);
  if (index >= count)
    return "";
  const uint32_t bank =
      __atomic_load_n(&match_kicker_selector_bank, __ATOMIC_ACQUIRE) & 1u;
  return match_kicker_selector_players[bank][index].foot;
}

const char *pes_controller_set_piece_selector_position_at(uint32_t index) {
  const uint32_t count = __atomic_load_n(&match_kicker_selector_count,
                                          __ATOMIC_ACQUIRE);
  if (index >= count)
    return "";
  const uint32_t bank =
      __atomic_load_n(&match_kicker_selector_bank, __ATOMIC_ACQUIRE) & 1u;
  return match_kicker_selector_players[bank][index].position;
}

int pes_controller_set_piece_selector_current_at(uint32_t index) {
  const uint32_t count = __atomic_load_n(&match_kicker_selector_count,
                                          __ATOMIC_ACQUIRE);
  if (index >= count)
    return 0;
  const uint32_t bank =
      __atomic_load_n(&match_kicker_selector_bank, __ATOMIC_ACQUIRE) & 1u;
  return match_kicker_selector_players[bank][index].current != 0;
}

uint32_t pes_controller_set_piece_selector_ability_at(uint32_t index) {
  const uint32_t count = __atomic_load_n(&match_kicker_selector_count,
                                          __ATOMIC_ACQUIRE);
  if (index >= count)
    return 0;
  const uint32_t bank =
      __atomic_load_n(&match_kicker_selector_bank, __ATOMIC_ACQUIRE) & 1u;
  return match_kicker_selector_players[bank][index].ability;
}

uint32_t pes_controller_set_piece_selector_portrait_at(uint32_t index) {
  const uint32_t count = __atomic_load_n(&match_kicker_selector_count, __ATOMIC_ACQUIRE);
  if (index >= count) return 0;
  const uint32_t bank = __atomic_load_n(&match_kicker_selector_bank, __ATOMIC_ACQUIRE) & 1u;
  return match_kicker_selector_players[bank][index].portrait_id;
}

const char *pes_controller_set_piece_selector_name(void) {
  return pes_controller_set_piece_selector_name_at(
      pes_controller_set_piece_selector_focus());
}

const char *pes_controller_set_piece_selector_foot(void) {
  return pes_controller_set_piece_selector_foot_at(
      pes_controller_set_piece_selector_focus());
}

void pes_controller_set_piece_selector_move(int direction) {
  if (!direction)
    return;
  pes_controller_set_piece_selector_input(
      direction > 0 ? PES_PAUSE_INPUT_DOWN : PES_PAUSE_INPUT_UP);
}

void pes_controller_set_piece_selector_input(uint32_t action) {
  if (!pes_controller_set_piece_selector_active())
    return;
  if (action == PES_PAUSE_INPUT_BACK) {
    // BACK is purely local: the stock frontend was never created, so this is
    // safe from the input thread and prevents an armed/loading soft-lock.
    match_kicker_selector_close();
    return;
  }
  if (action == PES_PAUSE_INPUT_DECIDE) {
    if (!__atomic_load_n(&match_kicker_selector_open, __ATOMIC_ACQUIRE) ||
        !__atomic_load_n(&match_kicker_selector_count, __ATOMIC_ACQUIRE))
      return;
    __atomic_store_n(&match_kicker_selector_pending_action, action,
                     __ATOMIC_RELEASE);
    return;
  }

  const uint32_t count = __atomic_load_n(&match_kicker_selector_count,
                                          __ATOMIC_ACQUIRE);
  if (!count)
    return;
  uint32_t focus = __atomic_load_n(&match_kicker_selector_focus,
                                   __ATOMIC_ACQUIRE);
  if (focus >= count)
    focus = count - 1u;
  switch (action) {
  case PES_PAUSE_INPUT_UP:
    if (focus)
      focus--;
    break;
  case PES_PAUSE_INPUT_DOWN:
    if (focus + 1u < count)
      focus++;
    break;
  default:
    return;
  }
  __atomic_store_n(&match_kicker_selector_focus, focus, __ATOMIC_RELEASE);
}

// Native Stadium/Pitch Side retain v33's complete native pipeline. STADIUM-V2
// is opt-in final composition, never a shared predictor/tracer patch.

int pes_controller_custom_pause_active(void) {
  return !pes_controller_pause_transition() && __atomic_load_n(&match_pause_custom_active,
                         __ATOMIC_ACQUIRE) != 0;
}

int pes_controller_pause_skin_active(void) {
  if (pes_controller_pause_transition()) return 1;
  const uint64_t transition = __atomic_load_n(&pause_editor_transition_tick, __ATOMIC_ACQUIRE);
  if (transition && armTicksToNs(armGetSystemTick() - transition) < 5000000000ULL &&
      !__atomic_load_n(&exhibition_gameplan_custom_active, __ATOMIC_ACQUIRE)) return 1;
  const uint64_t opening = __atomic_load_n(&pause_open_cover_tick, __ATOMIC_ACQUIRE);
  if (opening && armTicksToNs(armGetSystemTick() - opening) < 5000000000ULL)
    return 1;
  const uint64_t seen = __atomic_load_n(&match_pause_seen_tick, __ATOMIC_ACQUIRE);
  return __atomic_load_n(&match_pause_skin_ready, __ATOMIC_ACQUIRE) && seen &&
      armTicksToNs(armGetSystemTick() - seen) < 250000000ULL &&
      pes_controller_virtual_cursor_context() == PES_VIRTUAL_CURSOR_PAUSE &&
      !pes_controller_pause_camera_active();
}

int pes_controller_pause_top_menu_confirm_active(void) {
  return __atomic_load_n(&match_pause_top_menu_confirm, __ATOMIC_ACQUIRE) != 0;
}

uint32_t pes_controller_pause_top_menu_confirm_focus(void) {
  return __atomic_load_n(&match_pause_top_menu_confirm_focus,
                         __ATOMIC_ACQUIRE) & 1u;
}

uint32_t pes_controller_pause_transition(void) {
  const uint64_t now = armGetSystemTick();
  const uint64_t top_menu = __atomic_load_n(&pause_top_menu_transition_tick,
                                             __ATOMIC_ACQUIRE);
  if (top_menu && armTicksToNs(now - top_menu) < 15000000000ULL) return 4;
  const uint64_t resume = __atomic_load_n(&pause_resume_transition_tick, __ATOMIC_ACQUIRE);
  if (resume && armTicksToNs(now - resume) < 5000000000ULL) return 3;
  const uint64_t editor = __atomic_load_n(&pause_editor_transition_tick, __ATOMIC_ACQUIRE);
  if (editor && armTicksToNs(now - editor) < 15000000000ULL &&
      !__atomic_load_n(&exhibition_gameplan_custom_active, __ATOMIC_ACQUIRE))
    return __atomic_load_n(&live_gameplan_returning_to_pause, __ATOMIC_ACQUIRE) ? 2 : 1;
  return 0;
}

uint32_t pes_controller_pause_skin_focus(void) {
  return __atomic_load_n(&match_pause_custom_focus, __ATOMIC_ACQUIRE) % 4u;
}

void pes_controller_custom_pause_input(uint32_t action) {
  if (!pes_controller_custom_pause_active() || action == 0)
    return;
  __atomic_store_n(&match_pause_custom_action, action, __ATOMIC_RELEASE);
}

int pes_controller_pause_camera_active(void) {
  const uint64_t seen = __atomic_load_n(&match_pause_camera_seen_tick,
                                        __ATOMIC_ACQUIRE);
  return seen && armTicksToNs(armGetSystemTick() - seen) <= 500000000ULL;
}

void pes_controller_pause_camera_input(uint32_t action) {
  if (pes_controller_pause_camera_active() && action)
    __atomic_store_n(&match_pause_camera_action, action, __ATOMIC_RELEASE);
}

typedef struct {
  uint8_t native_type;
  uint8_t dynamic_wide_custom;
  uint8_t stadium_v2;
} PauseCameraPreset;

// Six native presets and FootballNX; Stadium V2 is temporarily suspended.
// Order is user-facing; the first entry is the session default/fallback.
static const PauseCameraPreset pause_camera_presets[] = {
    {5u, 0u, 0u}, {12u, 0u, 0u}, {3u, 0u, 0u}, {0u, 0u, 0u},
    {1u, 0u, 0u}, {2u, 0u, 0u}, {5u, 1u, 0u},
#if PESNX_STADIUM_V2_ENABLED
    {12u, 0u, 1u},
#endif
};

static uint32_t pause_camera_preset_index(uint8_t type, uint32_t custom,
                                         uint32_t stadium_v2) {
  const uint32_t count = sizeof(pause_camera_presets) /
                         sizeof(pause_camera_presets[0]);
  for (uint32_t index = 0; index < count; ++index)
    if (pause_camera_presets[index].native_type == type &&
        pause_camera_presets[index].dynamic_wide_custom ==
            (type == 5u ? !!custom : 0u) &&
        pause_camera_presets[index].stadium_v2 ==
            (type == 12u ? !!stadium_v2 : 0u))
      return index;
  return 0u; // Removed/unknown camera types fall back to Dynamic Wide.
}

static uint32_t match_pause_camera_page(void *window, uint32_t *count_out) {
  (void)window;
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) { if (count_out) *count_out = 1u; return 0u; }
#endif
  const uint32_t count =
      (uint32_t)(sizeof(pause_camera_presets) /
                 sizeof(pause_camera_presets[0]));
  uint8_t camera_type = pause_camera_presets[0].native_type;
  void *manager = exhibition_tmpdb_manager_get_instance
                      ? exhibition_tmpdb_manager_get_instance()
                      : NULL;
  void *tmpdb_data = NULL;
  if (manager)
    memcpy(&tmpdb_data, (unsigned char *)manager + 72, sizeof(tmpdb_data));
  if (tmpdb_data) {
    uint32_t setting_index = 0;
    memcpy(&setting_index, (unsigned char *)tmpdb_data + 0x18338,
           sizeof(setting_index));
    if (setting_index > 6)
      setting_index = 0;
    memcpy(&camera_type,
           (unsigned char *)tmpdb_data + 0xb78 + setting_index * 15,
           sizeof(camera_type));
  }
  const uint32_t custom_wide =
      __atomic_load_n(&pause_camera_dynamic_wide_custom, __ATOMIC_ACQUIRE);
  if (count_out)
    *count_out = count;
  return pause_camera_preset_index(camera_type, custom_wide,
      __atomic_load_n(&pause_camera_stadium_v2, __ATOMIC_ACQUIRE));
}

static unsigned char *pause_settings_resident_work(void) {
  void *manager = exhibition_tmpdb_manager_get_instance
                      ? exhibition_tmpdb_manager_get_instance()
                      : NULL;
  void *resident = NULL;
  if (manager)
    memcpy(&resident, (unsigned char *)manager + 72, sizeof(resident));
  return resident;
}

static unsigned char *pause_settings_tmpdb_system(void) {
  unsigned char *resident = pause_settings_resident_work();
  return resident ? resident + 0xb44 : NULL;
}

static unsigned char *pause_settings_tmpdb_camera(uint8_t *type_out) {
  unsigned char *resident = pause_settings_resident_work();
  if (!resident)
    return NULL;
  uint32_t mode = 0;
  memcpy(&mode, resident + 0x18338, sizeof(mode));
  if (mode > 6u)
    mode = 0;
  unsigned char *settings = resident + 0xb78 + mode * 15u;
  if (type_out)
    *type_out = settings[0];
  return settings;
}

// The conversion table in
// SetTmpdbCameraSettingsToMatchRegistryCameraSettings shows which camera
// families consume editable distance/height/panning bytes. Other types use
// fixed engine defaults, so the custom page mirrors console behavior by
// presenting N/A and ignoring changes for them.
static unsigned char *pause_settings_camera_field(uint32_t focus,
                                                   uint8_t *type_out) {
  uint8_t type = 0;
  unsigned char *settings = pause_settings_tmpdb_camera(&type);
  if (type_out)
    *type_out = type;
  if (!settings || focus < 1u || focus > 3u)
    return NULL;
  uint32_t base = UINT32_MAX;
  if (type == 5u &&
      __atomic_load_n(&pause_camera_dynamic_wide_custom,
                      __ATOMIC_ACQUIRE))
    return NULL; // FOOTBALLNX CAM is a fixed preset, not custom sliders.
  else if (type == 4u || (type >= 7u && type <= 11u))
    base = 3u;
  else if (type == 6u)
    base = 6u;
  else if (type == 13u)
    base = 9u;
  if (base == UINT32_MAX)
    return NULL;
  // Page order is Height, Distance, Angle; tmpdb stores Distance, Height,
  // Panning (the native name for camera angle).
  static const uint8_t field_delta[4] = {0u, 1u, 0u, 2u};
  return settings + base + field_delta[focus];
}

static void pause_set_tmpdb_camera_settings(void *registry_camera,
                                            const void *tmpdb_camera,
                                            void *resident_work) {
  if (pause_set_tmpdb_camera_original)
    pause_set_tmpdb_camera_original(registry_camera, tmpdb_camera,
                                    resident_work);
  if (registry_camera && tmpdb_camera) {
#ifdef PERF_TRACE
    const uint8_t type = *(const uint8_t *)tmpdb_camera;
    __atomic_store_n(&stadium_perf_camera_type, type, __ATOMIC_RELEASE);
#endif
    // Preserve all native preset bytes, including Stadium's D2/H3/P6 and
    // Pitch Side's D2/H2/P0. In particular, do not force Stadium height 6.
  }

  if (!registry_camera || !tmpdb_camera ||
      !__atomic_load_n(&pause_camera_dynamic_wide_custom,
                       __ATOMIC_ACQUIRE))
    return;

  const unsigned char *tmpdb = (const unsigned char *)tmpdb_camera;
  if (tmpdb[0] != 5u)
    return;
  // FootballNX alone uses this fixed composition. Stadium and Pitch Side
  // keep the original conversion; no custom-slider bytes are borrowed.
  const uint8_t distance = 2u;
  const uint8_t height = 3u;
  const uint8_t panning = 6u;
  unsigned char *camera = (unsigned char *)registry_camera;

  // CameraSettings stores active, Normal and BL copies. MatchListener chooses
  // one of the latter two and copies it back to active after conversion, so
  // all three must carry the custom composition. Type bytes stay exactly as
  // selected by the native Dynamic-Wide conversion.
  static const uint8_t block_offset[3] = {0u, 6u, 11u};
  for (uint32_t block = 0; block < 3u; ++block) {
    const uint32_t base = block_offset[block];
    camera[base + 2u] = distance;
    camera[base + 3u] = height;
    camera[base + 4u] = panning;
  }
}

#include "stadium_camera_runtime.inc"

typedef struct {
  StadiumV2Camera motion;
  uintptr_t owner;
  uint32_t session, revision;
  uint64_t now;
  unsigned active, target_ready, traced;
} StadiumV2Scope;
static __thread StadiumV2Scope stadium_v2_scope;
uintptr_t stadium_v2_target_resume, stadium_v2_height_page;
extern void pes_stadium_v2_target_hook(void);
static void (*stadium_v2_trace_original)(void *,const void *,float *,float *,
    float *,float *,float *,const float *,float,float,float,float,bool,
    const void *,const void *,const void *,const void *);
static void (*stadium_v2_interpolate_original)(void *,void *);

static void stadium_v2_begin(void *camera, void *parameter) {
  StadiumV2Scope *s=&stadium_v2_scope;
  s->active=s->target_ready=s->traced=0;
  if (!PESNX_STADIUM_V2_ENABLED) return;
  const uint32_t current_session=pes_controller_match_hud_session();
  const uint32_t current_revision=__atomic_load_n(&pause_camera_revision, __ATOMIC_ACQUIRE);
  if (s->owner!=(uintptr_t)camera || s->session!=current_session || s->revision!=current_revision) {
    stadium_v2_suspend(&s->motion); s->owner=(uintptr_t)camera;
    s->session=current_session; s->revision=current_revision;
  }
  uint32_t id=UINT32_MAX, follow_player=0; uint8_t type=0;
  if (camera) memcpy(&id,(const char *)camera+8,sizeof(id));
  if (parameter) memcpy(&follow_player,(const char *)parameter+0x48,sizeof(follow_player));
  if (!camera || !parameter || id!=6u ||
      !__atomic_load_n(&pause_camera_stadium_v2,__ATOMIC_ACQUIRE) ||
      !pause_settings_tmpdb_camera(&type) || type!=12u || follow_player ||
      !pes_controller_match_hud_inplay()) {
    stadium_v2_suspend(&s->motion); return;
  }
  s->now=armTicksToNs(armGetSystemTick());
  s->active=1;
}

/* Mid-function boundary after native target acquisition, before native height,
 * zoom and projection. x26 is the GetTrans result already sampled by the game.
 * Only its three values are copied; no registry/pointer lifetime is borrowed. */
void pes_stadium_v2_target(void *camera,float *target,const float *actual_ball) {
  if (stadium_camera_target(camera,target,actual_ball)) return;
  StadiumV2Scope *s=&stadium_v2_scope;
  if (!s->active || s->owner!=(uintptr_t)camera) return;
  if (!target || !stadium_v2_valid_ball(actual_ball)) {
    s->active=0; stadium_v2_suspend(&s->motion); return;
  }
  memcpy(target,actual_ball,3*sizeof(float)); s->target_ready=1;
}

/* Preserve the complete AAPCS64 native signature, including five stack args.
 * Non-V2 callers use the original tracer verbatim. For V2, native framing and
 * lens calculations have already run; only delayed/predicted tracing changes. */
static void pes_stadium_v2_trace(void *camera,const void *trace,float *target,
    float *trace_target,float *trace_speed,float *old_look,float *trace_accel,
    const float *range,float limit_x,float min_z,float max_z,float speed_scale,
    bool first,const void *snap,const void *move,const void *touching,const void *touch_kind) {
  StadiumV2Scope *s=&stadium_v2_scope;
  if (s->active && s->target_ready && s->owner==(uintptr_t)camera &&
      target && old_look && trace_target && trace_speed && trace_accel) {
    if (first) stadium_v2_suspend(&s->motion);
    if (stadium_v2_step(&s->motion,target,limit_x,min_z,max_z,s->now)) {
      /* Native post-trace 54/GetFSec is 2x at the owned default 27 Hz.
       * Seeding the same clamped look prevents that second stage extrapolating.
       * Retain coherent native trace state for later preset/native fallback. */
      memcpy(old_look,target,3*sizeof(float));
      memcpy(trace_target,target,3*sizeof(float));
      memset(trace_speed,0,3*sizeof(float));
      memset(trace_accel,0,3*sizeof(float));
      s->traced=1; return;
    }
    s->active=0; stadium_v2_suspend(&s->motion);
  }
  if (stadium_v2_trace_original)
    stadium_v2_trace_original(camera,trace,target,trace_target,trace_speed,old_look,
        trace_accel,range,limit_x,min_z,max_z,speed_scale,first,snap,move,touching,touch_kind);
}

static void pes_stadium_v2_interpolate(void *camera,void *parameter) {
  StadiumV2Scope *s=&stadium_v2_scope;
  const int custom=s->active && s->traced && s->owner==(uintptr_t)camera && parameter;
  float native_pose[6];
  const float native_lens=custom ? ((float *)parameter)[13] : 0.f;
  if (custom) memcpy(native_pose,parameter,sizeof(native_pose));
  if (stadium_v2_interpolate_original)
    stadium_v2_interpolate_original(camera,parameter);
  /* Preserve native transition counters. The native pose uses our held look;
   * optical transitions are eased separately after native interpolation. */
  if (custom) {
    memcpy(parameter,native_pose,sizeof(native_pose));
    /* Use this frame's computed lens, before native interpolation can feed
     * back a previously composed output. Native state updates still run. */
    stadium_v2_finish(&s->motion,(float *)parameter,native_lens);
  }
}

static void stadium_v2_end(void) {
  stadium_v2_scope.active=stadium_v2_scope.target_ready=stadium_v2_scope.traced=0;
}

static void pes_inplay_camera_update(void *camera, void *parameter) {
#ifdef PERF_TRACE
  if (camera && parameter)
    __atomic_store_n(&stadium_perf_camera_tick, armGetSystemTick(), __ATOMIC_RELEASE);
#endif
  stadium_camera_begin(camera, parameter);
#if PESNX_STADIUM_V2_ENABLED
  stadium_v2_begin(camera, parameter);
#endif
  if (match_inplay_camera_update_original)
    match_inplay_camera_update_original(camera, parameter);
#if PESNX_STADIUM_V2_ENABLED
  stadium_v2_end();
#endif
  stadium_camera_end();
#ifdef NEAR_CAMERA_TRACE
  if (camera && parameter) {
    uint32_t camera_kind=0;
    memcpy(&camera_kind,(const char *)camera+8,sizeof(camera_kind));
    /* Diagnostic identity only; never write this value to the native camera. */
    if (camera_kind==6u && __atomic_load_n(&pause_camera_stadium_v2,__ATOMIC_ACQUIRE))
      camera_kind=134u;
    nx_near_camera(parameter,camera_kind,armTicksToNs(armGetSystemTick()));
  }
#endif
  // Native choices stay untouched. V2 tracking and FootballNX are opt-in.
  if (!camera || !parameter ||
      !__atomic_load_n(&pause_camera_dynamic_wide_custom,
                       __ATOMIC_ACQUIRE))
    return;

  // tmpdb Dynamic Wide maps to InplayCamera CAMERA_ID 5. The custom flag is
  // the second guard, so no other preset sharing this engine path is altered.
  uint32_t camera_id = 0;
  memcpy(&camera_id, (const unsigned char *)camera + 8, sizeof(camera_id));
  if (camera_id != 5u)
    return;
  footballnx_tribune_view((float *)parameter);
}

static void *pause_settings_registry_system(void) {
  void *registry = match_global_registry_get_instance
                       ? match_global_registry_get_instance()
                       : NULL;
  void *system = NULL;
  if (registry)
    memcpy(&system, (unsigned char *)registry + 0x7c0, sizeof(system));
  return system;
}

static uint32_t pause_radar_need_disp(void *radar) {
  (void)radar;
  // The original mobile preference is OFF and prevented the Radar screen from
  // entering its first visible lifecycle even though our custom default said
  // ON. The live update hook owns subsequent toggles, so this creation gate
  // must follow the custom setting directly rather than consulting stock.
  return __atomic_load_n(&pause_settings_radar, __ATOMIC_ACQUIRE) ? 1u : 0u;
}

static uint32_t pause_radar_update(void *radar) {
  // Manager::UpdateRadarInfo refreshes Utility::Info every frame, so changing
  // NeedDisp only affected object creation. Override the live display byte
  // immediately before Radar::Update consumes it in UpdateRadarOnOff.
  void *info = NULL;
  if (radar)
    memcpy(&info, (unsigned char *)radar + 0x38, sizeof(info));
  const uint32_t enabled =
      __atomic_load_n(&pause_settings_radar, __ATOMIC_ACQUIRE) ? 1u : 0u;
  if (info)
    ((unsigned char *)info)[0] = (unsigned char)enabled;
  if (radar && radar != pause_radar_initialized_object) {
    pause_radar_initialized_object = radar;
    // Radar's cached display byte (+0x22) can already say ON even when its
    // Flash root was created from the stock-mobile OFF value. In that state
    // UpdateRadarOnOff sees no edge, which explains why OFF -> ON was required
    // to reveal it. Seed the inverse value once per object so the first stock
    // Update performs a real Show/Hide transition matching our setting.
    ((unsigned char *)radar)[0x22] = (unsigned char)(enabled ? 0u : 1u);
  }
  return pause_radar_update_original ? pause_radar_update_original(radar) : 1u;
}

static uint32_t pause_registry_system_is_no_replay(void *settings) {
  if (!__atomic_load_n(&pause_settings_show_replay, __ATOMIC_ACQUIRE))
    return 1u;
  return pause_registry_system_is_no_replay_original
             ? pause_registry_system_is_no_replay_original(settings)
             : 0u;
}

static void pause_settings_set_game_speed(uint32_t action) {
  unsigned char *system = pause_settings_tmpdb_system();
  uint8_t value = system ? system[0x14] : 2u;
  if (value > 4u)
    value = 2u;
  if (action == PES_PAUSE_INPUT_LEFT)
    value = value ? value - 1u : 4u;
  else
    value = (uint8_t)((value + 1u) % 5u);
  if (system)
    system[0x14] = value;
  void *registry_system = pause_settings_registry_system();
  unsigned char *registry_speed =
      registry_system ? (unsigned char *)registry_system + 0x14 : NULL;
  if (registry_speed && pause_registry_game_speed_set)
    // SystemSettings embeds GameSpeedSettings at +0x14. Passing the parent
    // object wrote its first byte and left gameplay speed unchanged.
    pause_registry_game_speed_set(registry_speed, value);

  uint32_t target_fps = 0;
  if (registry_speed && pause_registry_game_speed_get_fps)
    target_fps = pause_registry_game_speed_get_fps(registry_speed);
  // Only commit the setting here. MatchMain calls the native speed update
  // when its match state allows it. Loading, pause and FixDemo deliberately
  // own different rates; forcing Status from the UE tick raced those owners
  // and the async render-buffer timestamp interval after every speed change.
  // LIVE can legitimately differ from TARGET until native gameplay resumes.
  uint32_t runtime_fps_milli = 0;
  if (pause_basic_status_get_pes_module_thread_fps) {
    const float runtime_fps = pause_basic_status_get_pes_module_thread_fps();
    if (runtime_fps > 0.0f && runtime_fps < 1000.0f)
      runtime_fps_milli = (uint32_t)(runtime_fps * 1000.0f + 0.5f);
  }
  __atomic_store_n(&pause_game_speed_debug_tmpdb,
                   system ? (uint32_t)system[0x14] : UINT32_MAX,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&pause_game_speed_debug_registry,
                   registry_speed ? (uint32_t)registry_speed[0] : UINT32_MAX,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&pause_game_speed_debug_target_fps, target_fps,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&pause_game_speed_debug_runtime_fps_milli,
                   runtime_fps_milli, __ATOMIC_RELEASE);
  __atomic_add_fetch(&pause_game_speed_debug_apply_count, 1,
                     __ATOMIC_ACQ_REL);
#ifdef PERF_TRACE
  char line[180];
  snprintf(line, sizeof(line), "[GAMESPEED] setting=%u target=%u live_milli=%u owner=native\n",
           value, target_fps, runtime_fps_milli);
  perf_trace_log_line(line);
#endif
}

static void pause_settings_toggle_next_target(void) {
  unsigned char *resident = pause_settings_resident_work();
  if (!resident)
    return;
  const uint32_t next = resident[0x44 + 3] == 0u ? 1u : 0u;
  // ModelCursorNextTarget indexes SupportSettings by PlayerNo, not pad. Apply
  // the preference to every possible on-pitch player so active-cursor changes
  // cannot revert it during the same match.
  for (uint32_t player = 0; player < 24u; ++player) {
    void *settings = resident + player * 90u + 0x44;
    if (pause_tmpdb_support_set_cursor_target)
      pause_tmpdb_support_set_cursor_target(settings, next);
    else
      ((unsigned char *)settings)[3] = (unsigned char)next;
  }
}

static void pause_settings_toggle_replay(void) {
  unsigned char *system = pause_settings_tmpdb_system();
  const uint32_t show_replay =
      !__atomic_load_n(&pause_settings_show_replay, __ATOMIC_ACQUIRE);
  const uint32_t no_replay = show_replay ? 0u : 1u;
  __atomic_store_n(&pause_settings_show_replay, show_replay,
                   __ATOMIC_RELEASE);
  if (system)
    system[0x0c] = (unsigned char)no_replay;
  void *registry_system = pause_settings_registry_system();
  if (registry_system && pause_registry_system_set_no_replay)
    pause_registry_system_set_no_replay(registry_system, no_replay);
}

static void pause_settings_apply_camera(void *window) {
  // UpdateRegistry changes MatchEnv for the active view. The match listener
  // additionally commits tmpdb into CameraSettings, which is the source used
  // when gameplay resumes and when the camera object refreshes.
  void *listener = match_listener_instance ? *match_listener_instance : NULL;
  if (listener && pause_match_listener_set_camera_from_tmpdb)
    pause_match_listener_set_camera_from_tmpdb(listener, 1u);
  if (match_pause_camera_update_registry)
    match_pause_camera_update_registry(window, 1u);
}

static void pause_settings_capture_camera(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) return;
#endif
  unsigned char *settings = pause_settings_tmpdb_camera(NULL);
  if (!settings)
    return;
  memcpy(pause_camera_saved_settings, settings,
         sizeof(pause_camera_saved_settings));
  pause_camera_saved_dynamic_wide_custom = __atomic_load_n(
      &pause_camera_dynamic_wide_custom, __ATOMIC_ACQUIRE);
  pause_camera_saved_stadium_v2 = __atomic_load_n(
      &pause_camera_stadium_v2, __ATOMIC_ACQUIRE);
  __atomic_store_n(&pause_camera_saved_valid, 1, __ATOMIC_RELEASE);
}

static void pause_settings_prepare_match_camera(void) {
  unsigned char *settings = pause_settings_tmpdb_camera(NULL);
  if (!settings)
    return;
  uint32_t selected = 0u;
  if (__atomic_load_n(&pause_camera_saved_valid, __ATOMIC_ACQUIRE))
    selected = pause_camera_preset_index(
        pause_camera_saved_settings[0], pause_camera_saved_dynamic_wide_custom,
        pause_camera_saved_stadium_v2);
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) selected = 0u;
#endif
  const PauseCameraPreset preset = pause_camera_presets[selected];
  // Seed the real tmpdb value before native MatchSetup consumes it. Do not
  // merely show a Dynamic Wide label over an old saved Broadcast/Custom type.
  // Keep the user's selection for subsequent matches in this app session;
  // retain the new match's other camera bytes, not a stale resident snapshot.
  settings[0] = preset.native_type;
  __atomic_store_n(&pause_camera_dynamic_wide_custom,
                   preset.dynamic_wide_custom, __ATOMIC_RELEASE);
  __atomic_store_n(&pause_camera_stadium_v2,preset.stadium_v2,__ATOMIC_RELEASE);
  __atomic_add_fetch(&pause_camera_revision,1u,__ATOMIC_ACQ_REL);
  pause_settings_capture_camera();
}

static void pause_settings_restore_camera(void *window) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) {
    unsigned char *settings = pause_settings_tmpdb_camera(NULL);
    if (!settings) return;
    settings[0] = 5u;
    __atomic_store_n(&pause_camera_dynamic_wide_custom, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&pause_camera_stadium_v2, 0u, __ATOMIC_RELEASE);
    pause_settings_apply_camera(window);
    return;
  }
#endif
  if (!__atomic_load_n(&pause_camera_saved_valid, __ATOMIC_ACQUIRE))
    return;
  unsigned char *settings = pause_settings_tmpdb_camera(NULL);
  if (!settings)
    return;
  memcpy(settings, pause_camera_saved_settings,
         sizeof(pause_camera_saved_settings));
  __atomic_store_n(&pause_camera_dynamic_wide_custom,
                   pause_camera_saved_dynamic_wide_custom,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&pause_camera_stadium_v2,pause_camera_saved_stadium_v2,__ATOMIC_RELEASE);
  pause_settings_apply_camera(window);
  debugPrintf("input: restored pause camera type=%u customWide=%u\n",
              (uint32_t)settings[0],
              pause_camera_saved_dynamic_wide_custom);
}

static void pause_settings_adjust_camera(void *window, uint32_t focus,
                                         uint32_t action) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) return;
#endif
  unsigned char *field = pause_settings_camera_field(focus, NULL);
  if (!field)
    return;
  uint8_t value = *field;
  if (value > 10u)
    value = 5u;
  if (action == PES_PAUSE_INPUT_LEFT)
    value = value ? value - 1u : 10u;
  else
    value = (uint8_t)((value + 1u) % 11u);
  *field = value;
  pause_settings_capture_camera();
  pause_settings_apply_camera(window);
}

static void pause_settings_adjust_general(uint32_t focus, uint32_t action) {
#ifdef PERF_TRACE
  const uint32_t visible_focus = focus;
#endif
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) {
    if (focus >= 6u) return;
    if (focus == 5u) focus = 6u;
  }
#endif
  if (focus == 0u) {
    const uint32_t enabled =
        !__atomic_load_n(&pause_settings_radar, __ATOMIC_ACQUIRE);
    __atomic_store_n(&pause_settings_radar, enabled, __ATOMIC_RELEASE);
  } else if (focus == 1u) {
    pause_settings_set_game_speed(action);
  } else if (focus == 2u) {
    pause_settings_toggle_next_target();
  } else if (focus == 3u) {
    const uint32_t enabled =
        !__atomic_load_n(&pause_settings_show_nameplate, __ATOMIC_ACQUIRE);
    __atomic_store_n(&pause_settings_show_nameplate, enabled,
                     __ATOMIC_RELEASE);
  } else if (focus == 4u) {
    pause_settings_toggle_replay();
  } else if (focus == 5u || focus == 6u) {
    uint32_t *value = focus == 5u ? &pause_settings_chant
                                  : &pause_settings_commentary;
    const uint32_t enabled = !__atomic_load_n(value, __ATOMIC_ACQUIRE);
    __atomic_store_n(value, enabled, __ATOMIC_RELEASE);
    // Option 3 also mutes field effects; use the actual crowd-only bus.
    if (focus == 5u)
      mini_soccer_presentation_sync(enabled);
    else if (pause_settings_volume)
      pause_settings_volume(2u, enabled ? 1.0f : 0.0f);
  } else {
    return;
  }
#ifdef PERF_TRACE
  // One event per user change, never per draw/frame. Identify the action so
  // a future capture can distinguish speed changes from other settings.
  char line[192];
  snprintf(line, sizeof(line), "[SETTINGS] ns=%llu page=general row=%u action=%u label=\"%s\" value=\"%s\" nameplate=%s\n",
           (unsigned long long)perf_trace_now_ns(), visible_focus, action,
           pes_controller_pause_settings_label(visible_focus),
           pes_controller_pause_settings_value(visible_focus),
           __atomic_load_n(&pause_settings_show_nameplate, __ATOMIC_ACQUIRE)
               ? "on" : "off");
  perf_trace_log_line(line);
#endif
}

static void pause_settings_cycle_camera(void *window, uint32_t action) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) return;
#endif
  uint32_t count = 0;
  const uint32_t current = match_pause_camera_page(window, &count);
  const uint32_t next = action == PES_PAUSE_INPUT_LEFT
                            ? (current ? current - 1u : count - 1u)
                            : (current + 1u) % count;
  unsigned char *settings = pause_settings_tmpdb_camera(NULL);
  if (!settings)
    return;
  const PauseCameraPreset preset = pause_camera_presets[next];
  settings[0] = preset.native_type;
  __atomic_store_n(&pause_camera_dynamic_wide_custom,
                   preset.dynamic_wide_custom, __ATOMIC_RELEASE);
  __atomic_store_n(&pause_camera_stadium_v2,preset.stadium_v2,__ATOMIC_RELEASE);
  __atomic_add_fetch(&pause_camera_revision,1u,__ATOMIC_ACQ_REL);
  pause_settings_capture_camera();
  pause_settings_apply_camera(window);
  debugPrintf("input: pause camera preset %u -> %u type=%u customWide=%u\n",
              current, next, preset.native_type, preset.dynamic_wide_custom);
}

static uint32_t pes_match_pause_camera_update(void *window,
                                               uint32_t pad_status) {
  const int opening = window && window != match_pause_camera_window;
  const uint32_t result = match_pause_camera_update_original
                              ? match_pause_camera_update_original(
                                    window, pad_status)
                              : 0;
  if (!window)
    return result;
  if (opening)
    pause_settings_restore_camera(window);
  match_pause_camera_window = window;
  if (match_setplay_get_root && match_node_set_alpha) {
    void *root = match_setplay_get_root(window);
    if (root) match_node_set_alpha(root, 0.0f);
  }
  __atomic_store_n(&match_pause_camera_seen_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  const uint32_t action = __atomic_exchange_n(
      &match_pause_camera_action, 0, __ATOMIC_ACQ_REL);
  const uint32_t page = __atomic_load_n(&pause_settings_page,
                                         __ATOMIC_ACQUIRE);
  const uint32_t item_count = pes_controller_pause_settings_count();
  if (pause_settings_focus >= item_count) pause_settings_focus = 0u;
  if (action == PES_PAUSE_INPUT_UP || action == PES_PAUSE_INPUT_DOWN) {
    pause_settings_focus =
        (pause_settings_focus +
         (action == PES_PAUSE_INPUT_UP ? item_count - 1u : 1u)) %
        item_count;
  } else if (action == PES_PAUSE_INPUT_LEFT ||
      action == PES_PAUSE_INPUT_RIGHT || action == PES_PAUSE_INPUT_DECIDE) {
    if (page == PAUSE_SETTINGS_PAGE_GENERAL) {
      pause_settings_adjust_general(pause_settings_focus, action);
      return result;
    }
    if (pause_settings_focus) {
      pause_settings_adjust_camera(window, pause_settings_focus, action);
      return result;
    }
    pause_settings_cycle_camera(window, action);
  } else if (action == PES_PAUSE_INPUT_BACK &&
             match_pause_camera_footer) {
    __atomic_store_n(&live_gameplan_returning_to_pause, 1,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&pause_editor_transition_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_pause_camera_seen_tick, 0, __ATOMIC_RELEASE);
    match_pause_camera_window = NULL;
    match_pause_camera_footer(window, 1);
  }
  return result;
}

const char *pes_controller_pause_settings_value(uint32_t index) {
  const uint32_t page = __atomic_load_n(&pause_settings_page,
                                         __ATOMIC_ACQUIRE);
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) {
    if (page == PAUSE_SETTINGS_PAGE_CAMERA) return index == 0u ? "DYNAMIC WIDE" : "";
    if (index >= 6u) return "";
    if (index == 5u) index = 6u;
  }
#endif
  if (page == PAUSE_SETTINGS_PAGE_CAMERA && index == 0u) {
    uint8_t tmpdb_type = 0;
    const uint32_t type = pause_settings_tmpdb_camera(&tmpdb_type)
                              ? (uint32_t)tmpdb_type
                              : UINT32_MAX;
    switch (type) {
      case 0: return "MEDIUM";
      case 1: return "LONG";
      case 2: return "WIDE";
      case 3: return "PITCH SIDE";
      case 5: return __atomic_load_n(&pause_camera_dynamic_wide_custom,
                                     __ATOMIC_ACQUIRE)
                         ? "FOOTBALLNX CAM" : "DYNAMIC WIDE";
      case 12: return __atomic_load_n(&pause_camera_stadium_v2,__ATOMIC_ACQUIRE)
                          ? "STADIUM-V2" : "STADIUM";
    }
    return "DYNAMIC WIDE";
  }
  if (page == PAUSE_SETTINGS_PAGE_CAMERA) {
    static char camera_values[3][4];
    unsigned char *field = pause_settings_camera_field(index, NULL);
    if (!field || index > 3u)
      return "N/A";
    snprintf(camera_values[index - 1u], sizeof(camera_values[0]), "%u",
             (uint32_t)*field);
    return camera_values[index - 1u];
  }
  if (index == 0u)
    return __atomic_load_n(&pause_settings_radar, __ATOMIC_ACQUIRE) ? "ON"
                                                                    : "OFF";
  unsigned char *system = pause_settings_tmpdb_system();
  if (index == 1u) {
    static const char *const speeds[] = {"-2", "-1", "0", "+1", "+2"};
    const uint32_t speed = system && system[0x14] <= 4u
                               ? system[0x14]
                               : 2u;
    return speeds[speed];
  }
  if (index == 2u) {
    unsigned char *resident = pause_settings_resident_work();
    return !resident || resident[0x44 + 3] == 0u ? "ON" : "OFF";
  }
  if (index == 3u)
    return __atomic_load_n(&pause_settings_show_nameplate, __ATOMIC_ACQUIRE)
               ? "ON"
               : "OFF";
  if (index == 4u)
    return __atomic_load_n(&pause_settings_show_replay, __ATOMIC_ACQUIRE)
               ? "ON"
               : "OFF";
  if (index == 5u)
    return __atomic_load_n(&pause_settings_chant, __ATOMIC_ACQUIRE) ? "ON"
                                                                    : "OFF";
  if (index == 6u)
    return __atomic_load_n(&pause_settings_commentary, __ATOMIC_ACQUIRE)
               ? "ON"
               : "OFF";
  return "";
}

static void match_pause_go_top_menu(void *window) {
  if (!window)
    return;
  // MatchPause::ChildPopupEndCallBack takes this exact branch after the stock
  // Yes/No dialog returns YES: vtable + 0xe0, event 0, "match_topmenu".
  // Calling the accepted branch directly lets our custom dialog replace the
  // native dialog behaviorally as well as visually.
  const uintptr_t *vtable = *(const uintptr_t *const *)window;
  if (!vtable || !vtable[0x1cu])
    return;
  void (*send_flow_event)(void *, uint32_t, const char *) =
      (void *)vtable[0x1cu];
  send_flow_event(window, 0, "match_topmenu");
}

static void match_result_dispatch_event(void *window, const char *name) {
  if (!window || !name || !match_result_exec_event_decide)
    return;
  const size_t length = strlen(name);
  if (length > 22)
    return;
  unsigned char event_name[24] = {0};
  event_name[0] = (unsigned char)(length << 1);
  memcpy(event_name + 1, name, length);
  if (__atomic_load_n(&match_result_page, __ATOMIC_ACQUIRE) ==
          MATCH_RESULT_PAGE_INTERVAL && match_half_exec_event_decide)
    match_half_exec_event_decide(window, event_name);
  else
    match_result_exec_event_decide(window, event_name);
}

void pes_controller_result_input(uint32_t action) {
  if (action)
    __atomic_store_n(&match_result_input_action, action, __ATOMIC_RELEASE);
}

enum {
  MATCH_RESULT_ACTION_NEXT = 0,
  MATCH_RESULT_ACTION_PENALTIES = 1,
  MATCH_RESULT_ACTION_GAME_PLAN = 2,
  MATCH_RESULT_ACTION_BACK_TO_MENU = 3,
  MATCH_RESULT_ACTION_OVERTIME = 4,
  MATCH_RESULT_ACTION_REMATCH = 5,
  MATCH_RESULT_ACTION_SELECT_TEAM = 6,
};

static uint32_t match_result_finished_actions(uint32_t *actions) {
  if (local_rematch_allowed()) {
    actions[0] = MATCH_RESULT_ACTION_REMATCH;
    actions[1] = MATCH_RESULT_ACTION_SELECT_TEAM;
    actions[2] = MATCH_RESULT_ACTION_BACK_TO_MENU;
    return 3;
  }
  actions[0] = MATCH_RESULT_ACTION_BACK_TO_MENU;
  return 1;
}

// One resolver feeds both the renderer and the input handler so a drawn card
// can never point at a different action than the one A dispatches.
static uint32_t match_result_action_list(uint32_t surface, uint32_t *actions) {
  if (!actions || surface == MATCH_RESULT_SURFACE_NONE)
    return 0;
  const int final_result =
      __atomic_load_n(&match_result_final_seen, __ATOMIC_ACQUIRE) != 0;
  uint32_t home = 0, away = 0;
  const int scores =
      pes_controller_pause_score(0, &home) && pes_controller_pause_score(1, &away);
  uint8_t first_home = 0, first_away = 0;
  const uint32_t leg = competition_frontend_match_leg(&first_home, &first_away);
  const int drawn = !scores ||
      (leg == 2u ? home + first_home == away + first_away : home == away);
  const int extra_time =
      __atomic_load_n(&exhibition_settings_extra_time, __ATOMIC_ACQUIRE) != 0;
  const int penalties =
      __atomic_load_n(&exhibition_settings_penalties, __ATOMIC_ACQUIRE) != 0;
  switch (surface) {
    case MATCH_RESULT_SURFACE_HALF_STATS:
      actions[0] = MATCH_RESULT_ACTION_NEXT;
      return 1;
    case MATCH_RESULT_SURFACE_HALF_MENU:
      actions[0] = MATCH_RESULT_ACTION_GAME_PLAN;
      actions[1] = MATCH_RESULT_ACTION_NEXT;
      actions[2] = MATCH_RESULT_ACTION_BACK_TO_MENU;
      return 3;
    case MATCH_RESULT_SURFACE_FULL_STATS:
      actions[0] = MATCH_RESULT_ACTION_NEXT;
      return 1;
    case MATCH_RESULT_SURFACE_FULL_MENU:
      if (final_result) {
        return match_result_finished_actions(actions);
      }
      // The phase the match has already advanced into names the continuation
      // outright, so extra time and penalties never have to be inferred from
      // the exhibition settings plus a draw. END means the match is over
      // whatever those settings say.
      switch (match_result_current_phase()) {
        case MATCH_PHASE_EX_TIME:
          // Only a segment that is still to be played can be prepared for.
          actions[0] = MATCH_RESULT_ACTION_GAME_PLAN;
          actions[1] = MATCH_RESULT_ACTION_OVERTIME;
          actions[2] = MATCH_RESULT_ACTION_BACK_TO_MENU;
          return 3;
        case MATCH_PHASE_PREV_PKMATCH:
          actions[0] = MATCH_RESULT_ACTION_PENALTIES;
          actions[1] = MATCH_RESULT_ACTION_BACK_TO_MENU;
          return 2;
        case MATCH_PHASE_END:
          return match_result_finished_actions(actions);
        default:
          break;
      }
      // Fail back to the settings when the registry cannot be read.
      if (drawn && extra_time && !match_result_extra_time_started) {
        actions[0] = MATCH_RESULT_ACTION_GAME_PLAN;
        actions[1] = MATCH_RESULT_ACTION_OVERTIME;
        actions[2] = MATCH_RESULT_ACTION_BACK_TO_MENU;
        return 3;
      }
      if (drawn && penalties) {
        actions[0] = MATCH_RESULT_ACTION_PENALTIES;
        actions[1] = MATCH_RESULT_ACTION_BACK_TO_MENU;
        return 2;
      }
      return match_result_finished_actions(actions);
    default:
      return 0;
  }
}

static void match_result_set_surface(uint32_t surface) {
  if (__atomic_exchange_n(&match_result_surface, surface, __ATOMIC_ACQ_REL) ==
      surface)
    return;
  result_exit_confirm_clear(&match_result_top_menu_confirm);
  __atomic_store_n(&match_result_surface_focus, 0, __ATOMIC_RELEASE);
  // A page that has just appeared still owns its native nodes for a frame or
  // two. Cover it with the custom transition until our alpha writes land.
  __atomic_store_n(&match_result_cover_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
}

// Only use the live callback window, and resolve its nodes again each time.
// A ceremony suppresses the native footer too, without publishing a result
// skin or retaining a node that the native layout may later destroy.
static int match_result_hide_native(void *window) {
  if (!window || !match_node_set_alpha)
    return 0;
  int hidden = 0;
  if (exhibition_window_get_window) {
    void *surface = exhibition_window_get_window(window);
    if (surface) {
      match_node_set_alpha(surface, 0.0f);
      hidden = 1;
    }
  }
  // The stats table is owned by the layout root, outside the window surface.
  if (match_setplay_get_root) {
    void *root = match_setplay_get_root(window);
    if (root) {
      match_node_set_alpha(root, 0.0f);
      hidden = 1;
    }
  }
  return hidden;
}

static void match_result_ceremony_hold(void *window) {
  match_result_hide_native(window);
  __atomic_store_n(&match_result_input_action, 0, __ATOMIC_RELEASE);
  uint32_t context = __atomic_load_n(&virtual_cursor_context, __ATOMIC_ACQUIRE);
  if (context == PES_VIRTUAL_CURSOR_HALF_TIME ||
      context == PES_VIRTUAL_CURSOR_HALF_PREVIEW ||
      context == PES_VIRTUAL_CURSOR_FULL_TIME)
    __atomic_compare_exchange_n(&virtual_cursor_context, &context,
                                PES_VIRTUAL_CURSOR_NONE, 0,
                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

// The native result pages keep their background; the tile list is removed at
// init time. Hiding the window surface as well keeps the stock footer from
// peeking through the custom skin, and a missing helper stays fail-open.
static void match_result_prepare_skin(void *window) {
  if (!window || !match_node_set_alpha)
    return;
  if (__atomic_load_n(&live_gameplan_returning_to_pause, __ATOMIC_ACQUIRE) &&
      !live_gameplan_window) {
    __atomic_store_n(&pause_editor_transition_tick, 0, __ATOMIC_RELEASE);
  }
  const int hidden = match_result_hide_native(window);
  // Fail open: with no node to hide the native page must keep working on its
  // own rather than be covered by a custom surface that cannot replace it.
  if (hidden) {
    const uint32_t was_ready = __atomic_exchange_n(
        &match_result_skin_ready, 1, __ATOMIC_ACQ_REL);
    if (!was_ready) {
      // The new page is safe now. Retain a brief settling frame cover, then
      // stop using the longer handoff timeout from the page we just left.
      __atomic_store_n(&match_result_cover_tick, armGetSystemTick(),
                       __ATOMIC_RELEASE);
      __atomic_store_n(&match_result_action_tick, 0, __ATOMIC_RELEASE);
    }
  }
}

static int match_result_competition_finished(void) {
  return (competition_frontend_cup_match_active() ||
          competition_frontend_league_match_active()) &&
      __atomic_load_n(&match_result_page, __ATOMIC_ACQUIRE) ==
          MATCH_RESULT_PAGE_FINAL &&
      (__atomic_load_n(&match_result_final_seen, __ATOMIC_ACQUIRE) != 0 ||
       match_result_current_phase() == MATCH_PHASE_END);
}

#ifdef DEBUG_LOG
static void pes_cup_3d_probe_ending(void *listener, const void *context) {
  const int cup_match = competition_frontend_cup_match_active() || ml_frontend_match_active();
  const uint32_t call = cup_match ? __atomic_add_fetch(
      &cup_3d_probe_ending_calls, 1u, __ATOMIC_RELAXED) : 0u;
  if (call && call <= 16u)
    debugPrintf("cup-3d-probe: ending enter call=%u\n", call);
  if(call && call<=16u && ml_frontend_match_active())debugPrintf("ml-v5-diag: ending native enter phase=%u\n",match_result_current_phase());
  if (cup_match)
    cup_3d_probe_in_ending++;
  cup_3d_probe_ending_original(listener, context);
  if (cup_match)
    cup_3d_probe_in_ending--;
  if (call && call <= 16u)
    debugPrintf("cup-3d-probe: ending return call=%u\n", call);
  if(call && call<=16u && ml_frontend_match_active())debugPrintf("ml-v5-diag: ending native returned\n");
}

static void *pes_cup_3d_probe_create(uint32_t scene_id, uint32_t side) {
  const int trace=ml_frontend_match_active() && cup_3d_probe_create_calls<24u;
  if(trace)debugPrintf("ml-v5-diag: demo create enter scene=%u side=%u\n",scene_id,side);
  void *demo = cup_3d_probe_create_original(scene_id, side);
  if(trace)debugPrintf("ml-v5-diag: demo create returned scene=%u ptr=%p\n",scene_id,demo);
  if (competition_frontend_cup_match_active() || ml_frontend_match_active()) {
    const uint32_t call = __atomic_add_fetch(
        &cup_3d_probe_create_calls, 1u, __ATOMIC_RELAXED);
    if (call <= 24u)
      debugPrintf("cup-3d-probe: native create call=%u scene=%u side=%u "
                  "from_ending=%u created=%u\n", call, scene_id, side,
                  cup_3d_probe_in_ending != 0u, demo != NULL);
  }
  return demo;
}

static void *pes_cup_3d_probe_result_create(uint32_t scene_id,
                                            uint32_t side) {
  const int trace=ml_frontend_match_active() && cup_3d_probe_result_create_calls<24u;
  if(trace)debugPrintf("ml-v5-diag: result create enter scene=%u side=%u\n",scene_id,side);
  void *demo = cup_3d_probe_result_create_original(scene_id, side);
  if(trace)debugPrintf("ml-v5-diag: result create returned scene=%u ptr=%p\n",scene_id,demo);
  if (competition_frontend_cup_match_active() || ml_frontend_match_active()) {
    const uint32_t call = __atomic_add_fetch(
        &cup_3d_probe_result_create_calls, 1u, __ATOMIC_RELAXED);
    if (call <= 24u)
      debugPrintf("cup-3d-probe: result create call=%u scene=%u side=%u "
                  "created=%u\n", call, scene_id, side, demo != NULL);
  }
  return demo;
}
#endif

static void match_result_record_league_score(uint32_t home_goals,
                                             uint32_t away_goals) {
      LeagueScorer scorers[2u * PAUSE_SCORER_MEMBERS] = {{0}};
      uint32_t scorer_count = 0u;
      uint32_t fixture_home = 0u, fixture_away = 0u;
      if (__atomic_load_n(&pause_player_goals_seen, __ATOMIC_ACQUIRE) &&
          competition_frontend_league_match_teams(&fixture_home,
                                                  &fixture_away)) {
        const uint32_t fixture_teams[2] = {fixture_home, fixture_away};
        for (uint32_t side = 0; side < 2u; side++) {
          if (live_gameplan_identity_team[side] != fixture_teams[side])
            continue;
          for (uint32_t member = 0; member < PAUSE_SCORER_MEMBERS; member++) {
            const uint32_t goals = __atomic_load_n(
                &pause_player_goals[side][member], __ATOMIC_RELAXED);
            const LiveGameplanIdentity *identity =
                &live_gameplan_identity[side][member];
            const uint32_t portrait =
                (uint32_t)(identity->common_player_id >> 32);
            const uint32_t base_id =
                league_tournament_base_id_for_portrait(portrait);
            if (!goals || !base_id || !identity->name[0]) continue;
            LeagueScorer *scorer = &scorers[scorer_count++];
            scorer->base_id = base_id;
            scorer->portrait_id = portrait;
            scorer->team = fixture_teams[side];
            scorer->goals = (uint16_t)goals;
            snprintf(scorer->name, sizeof(scorer->name), "%s",
                     identity->name);
          }
        }
      }
      competition_frontend_league_match_result_with_scorers(
          home_goals, away_goals, scorers, scorer_count);
#ifdef DEBUG_LOG
      debugPrintf("league-scorers: result %u-%u tracked=%u\n",
          home_goals, away_goals, scorer_count);
#endif
}

static void match_result_record_competition_score(void) {
  if (!match_result_competition_finished()) return;
  uint32_t home_goals = 0, away_goals = 0;
  if (pes_controller_pause_score(0, &home_goals) &&
      pes_controller_pause_score(1, &away_goals)) {
    if (__atomic_load_n(&pause_stats_seen, __ATOMIC_ACQUIRE))
      competition_frontend_penalty_result(
          __atomic_load_n(&pause_penalty_scores[0], __ATOMIC_RELAXED),
          __atomic_load_n(&pause_penalty_scores[1], __ATOMIC_RELAXED));
    if (competition_frontend_cup_match_active())
      competition_frontend_cup_match_result(home_goals, away_goals);
    if (competition_frontend_league_match_active())
      match_result_record_league_score(home_goals, away_goals);
#ifdef DEBUG_LOG
    if (competition_frontend_cup_match_active()) {
      const CupTournament *cup = competition_frontend_cup_tournament();
      debugPrintf("cup-3d-probe: result home=%u away=%u champion=%u "
                  "ending_calls=%u native_creates=%u result_creates=%u "
                  "demo_edges=%u\n",
                  home_goals, away_goals, cup ? cup->champion : 0u,
                  __atomic_load_n(&cup_3d_probe_ending_calls, __ATOMIC_ACQUIRE),
                  __atomic_load_n(&cup_3d_probe_create_calls, __ATOMIC_ACQUIRE),
                  __atomic_load_n(&cup_3d_probe_result_create_calls,
                                  __ATOMIC_ACQUIRE),
                  __atomic_load_n(&cup_3d_probe_demo_edges, __ATOMIC_ACQUIRE));
    }
#endif
  }
}

static void match_result_process_controller_input(void *window) {
  const uint32_t action = __atomic_exchange_n(
      &match_result_input_action, 0, __ATOMIC_ACQ_REL);
  /* A result window can already exist while the final ceremony owns the
   * frame. Drain stale menu actions without dispatching or saving results. */
  if (!window || fixdemo_trophy_ui_active())
    return;
  if (match_result_handoff_active())
    return;
  const uint32_t context =
      __atomic_load_n(&virtual_cursor_context, __ATOMIC_ACQUIRE);
  if (!action)
    return;
#if PES_MINI_SOCCER_EXPERIMENT
  if (pes_controller_mini_soccer_rules_active()) {
    if (action == PES_PAUSE_INPUT_BACK || action == PES_PAUSE_INPUT_DECIDE)
      main_menu_info_close();
    return;
  }
#endif
  const int modal = result_exit_confirm_input(&match_result_top_menu_confirm,
      action==PES_PAUSE_INPUT_LEFT || action==PES_PAUSE_INPUT_RIGHT ||
      action==PES_PAUSE_INPUT_UP || action==PES_PAUSE_INPUT_DOWN,
      action==PES_PAUSE_INPUT_BACK,action==PES_PAUSE_INPUT_DECIDE);
  if (!modal) return;
  const int confirmed_exit = modal==1;
  const uint32_t surface =
      __atomic_load_n(&match_result_surface, __ATOMIC_ACQUIRE);
  uint32_t actions[4] = {0};
  const uint32_t count = match_result_action_list(surface, actions);
  if (!count || !__atomic_load_n(&match_result_skin_ready, __ATOMIC_ACQUIRE)) {
    // Fail open: without a custom surface the stock behaviour is preserved.
    const int final_next = action == PES_PAUSE_INPUT_DECIDE &&
                           context == PES_VIRTUAL_CURSOR_FULL_TIME;
    if (action != PES_PAUSE_INPUT_BACK && !final_next && !confirmed_exit)
      return;
    if (action==PES_PAUSE_INPUT_BACK && !confirmed_exit) {
      result_exit_confirm_open(&match_result_top_menu_confirm);
      return;
    }
    match_result_record_competition_score();
    __atomic_store_n(&match_postmatch_custom_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_result_exit_requested, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                     __ATOMIC_RELEASE);
    match_result_window = NULL;
    if (final_next && match_result_footer_touch)
      match_result_footer_touch(window, 0u);
    else
      match_result_dispatch_event(window, "match_topmenu");
    return;
  }
  uint32_t focus =
      __atomic_load_n(&match_result_surface_focus, __ATOMIC_ACQUIRE) % count;
  if (!confirmed_exit && (action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_UP)) {
    __atomic_store_n(&match_result_surface_focus,
                     focus ? focus - 1u : count - 1u, __ATOMIC_RELEASE);
    return;
  }
  if (!confirmed_exit && (action == PES_PAUSE_INPUT_RIGHT || action == PES_PAUSE_INPUT_DOWN)) {
    __atomic_store_n(&match_result_surface_focus, (focus + 1u) % count,
                     __ATOMIC_RELEASE);
    return;
  }
  uint32_t chosen;
  if (confirmed_exit) {
    chosen = MATCH_RESULT_ACTION_BACK_TO_MENU;
  } else if (action == PES_PAUSE_INPUT_BACK) {
    // B is a shortcut for a card that is already on screen, never a hidden
    // action: the stats pages only offer a continuation, so B does nothing
    // there and their helper row advertises A alone.
    uint32_t index = count;
    for (uint32_t i = 0; i < count; ++i)
      if (actions[i] == MATCH_RESULT_ACTION_BACK_TO_MENU) {
        index = i;
        break;
      }
    if (index >= count)
      return;
    chosen = MATCH_RESULT_ACTION_BACK_TO_MENU;
  } else if (action == PES_PAUSE_INPUT_DECIDE) {
    chosen = actions[focus];
  } else {
    return;
  }
  if (chosen==MATCH_RESULT_ACTION_BACK_TO_MENU && !confirmed_exit) {
    result_exit_confirm_open(&match_result_top_menu_confirm);
    return;
  }
  if (chosen == MATCH_RESULT_ACTION_GAME_PLAN) {
#if PES_MINI_SOCCER_EXPERIMENT
    if (mini_soccer_active()) {
      main_menu_info_open(MAIN_MENU_INFO_MINI_SOCCER);
      return;
    }
#endif
    __atomic_store_n(&live_gameplan_returning_to_pause, 0, __ATOMIC_RELEASE);
    live_gameplan_open_requested = 1;
    __atomic_store_n(&pause_editor_transition_tick, armGetSystemTick(), __ATOMIC_RELEASE);
    // Native result flow calls this event "plan". Hydrate its squad child
    // through the same live editor path used by Pause, never the old modal.
    match_result_dispatch_event(window, "plan");
    // MatchTouchIconMenuBase::PadEventTouch normally performs this handshake
    // after its virtual event callback; direct custom dispatch must do so too.
    if (match_result_control_wait) match_result_control_wait(window, 1);
    return;
  }
  if (chosen == MATCH_RESULT_ACTION_REMATCH ||
      chosen == MATCH_RESULT_ACTION_SELECT_TEAM) {
    if (!local_rematch_allowed() || !match_result_footer_touch) return;
    local_rematch_request = chosen == MATCH_RESULT_ACTION_REMATCH
        ? LOCAL_REMATCH_PLAY : LOCAL_REMATCH_SELECT;
    local_rematch_menu_ready = 0;
    __atomic_store_n(&local_rematch_handoff_cover,1u,__ATOMIC_RELEASE);
    scene_runtime_note("local rematch",chosen == MATCH_RESULT_ACTION_REMATCH
        ? "rematch requested; awaiting native frontend" : "select team requested; awaiting native frontend");
    chosen = MATCH_RESULT_ACTION_BACK_TO_MENU;
  }
  // Continuing holds the custom cover over the native page that is about to be
  // rebuilt. Back to Menu is excluded: the Top Menu owns its own transition and
  // must not sit behind a match cover.
  if (chosen != MATCH_RESULT_ACTION_BACK_TO_MENU)
    __atomic_store_n(&match_result_action_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_handoff_tick, armGetSystemTick(),
                   __ATOMIC_RELEASE);
  if (chosen == MATCH_RESULT_ACTION_OVERTIME)
    match_result_extra_time_started = 1;
  const uint32_t page = __atomic_load_n(&match_result_page, __ATOMIC_ACQUIRE);
  if (chosen != MATCH_RESULT_ACTION_BACK_TO_MENU &&
      page != MATCH_RESULT_PAGE_FINAL) {
    __atomic_store_n(&match_postmatch_custom_active, 0, __ATOMIC_RELEASE);
    if (page == MATCH_RESULT_PAGE_INTERVAL) {
      if (match_result_footer_touch) match_result_footer_touch(window, 0u);
    } else if (match_stats_footer_touch) {
      match_stats_footer_touch(window, 0u);
    }
    return;
  }
  __atomic_store_n(&match_postmatch_custom_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_exit_requested, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_surface_focus, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  if (chosen == MATCH_RESULT_ACTION_BACK_TO_MENU) {
    match_result_record_competition_score();
    __atomic_store_n(&pause_top_menu_transition_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    debugPrintf("result-exit-v3: dispatch exit window=%p page=%u "
                "surface=%u phase=%u\n", window, page, surface,
                match_result_current_phase());
    // Use exactly the bottom-right A footer route from the original result
    // UI. Its key-0 entry owns the event name (next/onlineNext/etc.) for this
    // flow; a literal match_topmenu may not exist in the final event table.
    if (page == MATCH_RESULT_PAGE_FINAL) {
      if (match_result_footer_touch) match_result_footer_touch(window, 0u);
    } else
      match_pause_go_top_menu(window);
    // The final footer performs its own SetControlWaitMobile handshake.
    if (page != MATCH_RESULT_PAGE_FINAL && match_result_control_wait)
      match_result_control_wait(window, 1);
    debugPrintf("result-exit-v3: exit dispatch returned page=%u\n", page);
    return;
  }
  __atomic_store_n(&match_result_skin_ready, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_result_surface, MATCH_RESULT_SURFACE_NONE,
                   __ATOMIC_RELEASE);
  match_result_window = NULL;
  // Next and Penalties on the final menu are the same native continuation: the
  // tile list is removed, so footer key 0 is the proven path that makes the
  // stock frontend select next/onlineNext and enter its control-wait state.
  if (match_result_footer_touch)
    match_result_footer_touch(window, 0u);
  else
    match_result_dispatch_event(window, "match_topmenu");
}

uint32_t pes_controller_match_result_handoff(void) {
  return match_result_handoff_active() ? 1u : 0u;
}

int pes_controller_custom_postmatch_active(void) {
  return __atomic_load_n(&match_postmatch_custom_active,
                         __ATOMIC_ACQUIRE) != 0;
}

int pes_controller_result_top_menu_confirm_active(void) {
  if (fixdemo_trophy_ui_active()) return 0;
  return __atomic_load_n(&match_result_top_menu_confirm.active,__ATOMIC_ACQUIRE)!=0u;
}
uint32_t pes_controller_result_top_menu_confirm_focus(void) {
  return __atomic_load_n(&match_result_top_menu_confirm.focus,__ATOMIC_ACQUIRE)&1u;
}

uint32_t pes_controller_match_result_skin(void) {
  if (fixdemo_trophy_ui_active()) return MATCH_RESULT_SURFACE_NONE;
  if (live_gameplan_open_requested || live_gameplan_window ||
      __atomic_load_n(&exhibition_gameplan_custom_active, __ATOMIC_ACQUIRE))
    return MATCH_RESULT_SURFACE_NONE;
  if (__atomic_load_n(&match_postmatch_custom_active, __ATOMIC_ACQUIRE))
    return MATCH_RESULT_SURFACE_NONE;
  if (!__atomic_load_n(&match_result_skin_ready, __ATOMIC_ACQUIRE) &&
      !pes_controller_result_top_menu_confirm_active())
    return MATCH_RESULT_SURFACE_NONE;
  const uint32_t surface =
      __atomic_load_n(&match_result_surface, __ATOMIC_ACQUIRE);
  if (surface == MATCH_RESULT_SURFACE_NONE)
    return MATCH_RESULT_SURFACE_NONE;
  // The result pages update every frame, so a stale heartbeat means the page is
  // gone and the overlay must stop drawing over gameplay.
  const uint64_t seen =
      __atomic_load_n(&match_result_seen_tick, __ATOMIC_ACQUIRE);
  if (!seen || armTicksToNs(armGetSystemTick() - seen) >= 250000000ULL)
    return MATCH_RESULT_SURFACE_NONE;
  return surface;
}

uint32_t pes_controller_match_result_card_count(void) {
  uint32_t actions[4] = {0};
  return match_result_action_list(pes_controller_match_result_skin(), actions);
}

const char *pes_controller_match_result_card_label(uint32_t index) {
  uint32_t actions[4] = {0};
  const uint32_t count =
      match_result_action_list(pes_controller_match_result_skin(), actions);
  if (index >= count)
    return "";
  switch (actions[index]) {
    case MATCH_RESULT_ACTION_NEXT:
      return "NEXT";
    case MATCH_RESULT_ACTION_PENALTIES:
      return "GO TO PENALTIES";
    case MATCH_RESULT_ACTION_OVERTIME:
      return "GO TO OVERTIME";
    case MATCH_RESULT_ACTION_GAME_PLAN:
#if PES_MINI_SOCCER_EXPERIMENT
      if (mini_soccer_active()) return "6V6 RULES";
#endif
      return "GAME PLAN";
    case MATCH_RESULT_ACTION_REMATCH:
      return "REMATCH";
    case MATCH_RESULT_ACTION_SELECT_TEAM:
      return "SELECT TEAM";
    case MATCH_RESULT_ACTION_BACK_TO_MENU:
      return competition_frontend_cup_match_active() ? "BACK TO CUP" :
             ml_frontend_match_active() ? "BACK TO MASTER LEAGUE" :
             competition_frontend_league_match_active() ? "BACK TO LEAGUE" :
             "TOP TO MENU";
    default:
      return "";
  }
}

uint32_t pes_controller_match_result_focus(void) {
  const uint32_t count = pes_controller_match_result_card_count();
  if (!count)
    return 0;
  return __atomic_load_n(&match_result_surface_focus, __ATOMIC_ACQUIRE) % count;
}

// Non-zero while the custom background plus spinner should own the frame: the
// native result page is either still building its own nodes or being torn down
// after a continuation, and in both windows its stats layout can flash through.
uint32_t pes_controller_match_result_transition(void) {
  if (fixdemo_trophy_ui_active()) return 0;
  if (__atomic_load_n(&exhibition_gameplan_custom_active, __ATOMIC_ACQUIRE))
    return 0;
  const uint64_t now = armGetSystemTick();
  // Leaving for the Top Menu from a result surface: the pause cover is gated on
  // the pause skin, so without this the bare match scene was visible until the
  // main menu finished building. The tick is released by the Match page rebuild.
  const uint64_t top_menu =
      __atomic_load_n(&pause_top_menu_transition_tick, __ATOMIC_ACQUIRE);
  if (__atomic_load_n(&match_result_exit_requested, __ATOMIC_ACQUIRE) &&
      top_menu && armTicksToNs(now - top_menu) < 15000000000ULL)
    return 1;
  const uint64_t acted =
      __atomic_load_n(&match_result_action_tick, __ATOMIC_ACQUIRE);
  if (acted && armTicksToNs(now - acted) < 3000000000ULL)
    return 1;
  if (__atomic_load_n(&match_result_surface, __ATOMIC_ACQUIRE) ==
      MATCH_RESULT_SURFACE_NONE)
    return 0;
  const uint64_t cover =
      __atomic_load_n(&match_result_cover_tick, __ATOMIC_ACQUIRE);
  if (!cover)
    return 0;
  return armTicksToNs(now - cover) < 450000000ULL ? 1u : 0u;
}

const char *pes_controller_match_result_heading(void) {
  switch (pes_controller_match_result_skin()) {
    case MATCH_RESULT_SURFACE_HALF_STATS:
    case MATCH_RESULT_SURFACE_HALF_MENU:
      return "HALF TIME";
    case MATCH_RESULT_SURFACE_FULL_STATS:
    case MATCH_RESULT_SURFACE_FULL_MENU:
      return "FULL TIME";
    default:
      return "";
  }
}

void pes_controller_custom_postmatch_input(uint32_t action) {
  if (pes_controller_custom_postmatch_active() && action)
    __atomic_store_n(&match_postmatch_custom_action, action,
                     __ATOMIC_RELEASE);
}

static void match_postmatch_go_home(void *window) {
  __atomic_store_n(&match_postmatch_custom_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_postmatch_custom_action, 0, __ATOMIC_RELEASE);
  match_postmatch_window = NULL;
  match_result_dispatch_event(window, "match_topmenu");
}

static void match_postmatch_process_input(void *window) {
  const uint32_t action = __atomic_exchange_n(
      &match_postmatch_custom_action, 0, __ATOMIC_ACQ_REL);
  if (!action)
    return;
  const int modal = result_exit_confirm_input(&match_result_top_menu_confirm,
      action==PES_PAUSE_INPUT_LEFT || action==PES_PAUSE_INPUT_RIGHT ||
      action==PES_PAUSE_INPUT_UP || action==PES_PAUSE_INPUT_DOWN,
      action==PES_PAUSE_INPUT_BACK,action==PES_PAUSE_INPUT_DECIDE);
  if (!modal) return;
  const int confirmed_exit = modal==1;
  const uint32_t page = __atomic_load_n(&match_postmatch_custom_page,
                                         __ATOMIC_ACQUIRE);
  if (page == MATCH_POSTMATCH_PAGE_ROOT) {
    uint32_t focus = __atomic_load_n(&match_postmatch_custom_focus,
                                     __ATOMIC_ACQUIRE) & 1u;
    if (action == PES_PAUSE_INPUT_UP || action == PES_PAUSE_INPUT_DOWN) {
      __atomic_store_n(&match_postmatch_custom_focus, focus ^ 1u,
                       __ATOMIC_RELEASE);
    } else if (confirmed_exit || action == PES_PAUSE_INPUT_BACK ||
               (action == PES_PAUSE_INPUT_DECIDE && focus == 1)) {
      if (confirmed_exit) match_postmatch_go_home(window);
      else result_exit_confirm_open(&match_result_top_menu_confirm);
    } else if (action == PES_PAUSE_INPUT_DECIDE && focus == 0) {
      match_gameplan_refresh_players(1);
      __atomic_store_n(&match_gameplan_focus, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&match_postmatch_custom_page,
                       MATCH_POSTMATCH_PAGE_GAMEPLAN, __ATOMIC_RELEASE);
    }
    return;
  }
  if (page == MATCH_POSTMATCH_PAGE_GAMEPLAN) {
    uint32_t focus = match_gameplan_focus;
    if (action == PES_PAUSE_INPUT_UP) {
      match_gameplan_focus = focus ? focus - 1 : 2;
    } else if (action == PES_PAUSE_INPUT_DOWN) {
      match_gameplan_focus = (focus + 1) % 3;
    } else if (action == PES_PAUSE_INPUT_BACK ||
               (action == PES_PAUSE_INPUT_DECIDE && focus == 2)) {
      if (__atomic_exchange_n(&match_postmatch_from_result, 0,
                              __ATOMIC_ACQ_REL)) {
        // Game Plan was opened from a custom result menu, so leaving it goes
        // back to that menu instead of the standalone postmatch root.
        __atomic_store_n(&match_postmatch_custom_active, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&match_postmatch_custom_action, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&match_postmatch_custom_page,
                         MATCH_POSTMATCH_PAGE_ROOT, __ATOMIC_RELEASE);
        __atomic_store_n(&match_result_surface_focus, 0, __ATOMIC_RELEASE);
        match_postmatch_window = NULL;
        return;
      }
      __atomic_store_n(&match_postmatch_custom_page,
                       MATCH_POSTMATCH_PAGE_ROOT, __ATOMIC_RELEASE);
      __atomic_store_n(&match_postmatch_custom_focus, 0,
                       __ATOMIC_RELEASE);
    } else if (action == PES_PAUSE_INPUT_DECIDE && focus == 0) {
      match_gameplan_focus = 0;
      __atomic_store_n(&match_postmatch_custom_page,
                       MATCH_POSTMATCH_PAGE_SUBSTITUTION,
                       __ATOMIC_RELEASE);
    } else if (action == PES_PAUSE_INPUT_DECIDE && focus == 1) {
      match_gameplan_focus = 0;
      __atomic_store_n(&match_postmatch_custom_page,
                       MATCH_POSTMATCH_PAGE_FORMATION, __ATOMIC_RELEASE);
    }
    return;
  }
  if (page == MATCH_POSTMATCH_PAGE_SUBSTITUTION) {
    const uint32_t focus = match_gameplan_focus & 1u;
    if (action == PES_PAUSE_INPUT_UP || action == PES_PAUSE_INPUT_DOWN) {
      match_gameplan_focus = focus ^ 1u;
    } else if (action == PES_PAUSE_INPUT_LEFT ||
               action == PES_PAUSE_INPUT_RIGHT) {
      const int direction = action == PES_PAUSE_INPUT_RIGHT ? 1 : -1;
      uint32_t *selection = focus == 0 ? &match_gameplan_starter_index
                                       : &match_gameplan_bench_index;
      const uint32_t count = focus == 0 ? match_gameplan_starter_count
                                         : match_gameplan_bench_count;
      if (count)
        *selection = direction > 0 ? (*selection + 1) % count
                                   : (*selection ? *selection - 1
                                                 : count - 1);
    } else if (action == PES_PAUSE_INPUT_DECIDE) {
      match_gameplan_swap_selected();
    } else if (action == PES_PAUSE_INPUT_BACK) {
      match_gameplan_focus = 0;
      __atomic_store_n(&match_postmatch_custom_page,
                       MATCH_POSTMATCH_PAGE_GAMEPLAN, __ATOMIC_RELEASE);
    }
    return;
  }
  if (page == MATCH_POSTMATCH_PAGE_FORMATION) {
    if (action == PES_PAUSE_INPUT_LEFT ||
        action == PES_PAUSE_INPUT_RIGHT) {
      match_gameplan_tactics ^= 1u;
    } else if (action == PES_PAUSE_INPUT_DECIDE) {
      if (match_gameplan_squad_data && match_squad_data_set_tactics) {
        match_squad_data_set_tactics(match_gameplan_squad_data,
                                      match_gameplan_tactics);
        if (matchplan_squad_save)
          matchplan_squad_save();
      }
    } else if (action == PES_PAUSE_INPUT_BACK) {
      match_gameplan_focus = 1;
      __atomic_store_n(&match_postmatch_custom_page,
                       MATCH_POSTMATCH_PAGE_GAMEPLAN, __ATOMIC_RELEASE);
    }
  }
}

static void pes_match_result_update(void *window) {
  static uint32_t exit_wait_frames;
  if (match_result_update_original)
    match_result_update_original(window);
  /* Keep the native update running, but do not publish a custom overview or
   * reactivate its cursor over a loading/playing Cup-final ceremony. */
  if (fixdemo_trophy_ui_active()) {
    match_result_ceremony_hold(window);
    return;
  }
  if (__atomic_load_n(&match_result_exit_requested, __ATOMIC_ACQUIRE)) {
    exit_wait_frames++;
    if (exit_wait_frames <= 5u || exit_wait_frames % 300u == 0u)
      debugPrintf("result-exit-v3: final page still updating frame=%u "
                  "window=%p phase=%u\n", exit_wait_frames, window,
                  match_result_current_phase());
  } else {
    exit_wait_frames = 0;
  }
  if (window) {
    match_result_window = window;
    __atomic_store_n(&match_result_seen_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    // MatchResultMainMenu is the second/final result page. Refresh FULL_TIME
    // unconditionally here; checking the previous cursor context made a
    // single stale gameplay poll permanently disable A and its helper.
    if (!__atomic_load_n(&match_result_exit_requested, __ATOMIC_ACQUIRE) &&
        !match_result_handoff_active()) {
      if (!pes_controller_custom_postmatch_active()) {
        __atomic_store_n(&match_result_page, MATCH_RESULT_PAGE_FINAL,
                         __ATOMIC_RELEASE);
        match_result_set_surface(MATCH_RESULT_SURFACE_FULL_MENU);
        match_result_prepare_skin(window);
      }
      pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_FULL_TIME, 56753, 61734);
    }
  }
  match_result_process_controller_input(window);
  if (window && pes_controller_custom_postmatch_active()) {
    match_postmatch_window = window;
    match_postmatch_process_input(window);
  }
}

uintptr_t pes_match_pause_update_entry(void *window, uint32_t pad_status) {
  static unsigned int trace_calls;
  if (++trace_calls <= 4 || trace_calls % 300 == 0)
    debugPrintf("asset-trace-v5: pause update call=%u window=%p pad=%u\n",
                trace_calls, window, pad_status);
  (void)pad_status;
  if (window) {
    match_pause_apply_owner_side();
    // Visual-only replacement. Keep native choice activation, event routing
    // and confirmation dialogs intact. Fail open if this layout is absent.
    void *root = match_setplay_get_root ? match_setplay_get_root(window) : NULL;
    void *buttons[3] = {0};
    for (uint32_t i = 0; i < 3; ++i) {
      char name[] = "c_button_0";
      name[9] = (char)('0' + i);
      buttons[i] = exhibition_find_root_node(root, name);
    }
    const int skin_ready = match_node_set_alpha && buttons[0] && buttons[1] && buttons[2];
    // Hide the actual SWF window, not only NodeRoot/individual choices.
    // Score/header is a separate sibling. Alpha does not deactivate events.
    if (skin_ready && exhibition_window_get_window) {
      void *surface = exhibition_window_get_window(window);
      if (surface) match_node_set_alpha(surface, 0.0f);
    }
    if (skin_ready)
      for (uint32_t i = 0; i < 3; ++i) match_node_set_alpha(buttons[i], 0.0f);
    // Some builds recreate the choice nodes after PauseButton's update. Hide
    // the complete native choice subtree every frame; the custom overlay is
    // the sole visible pause menu while the native window remains alive.
    if (root && match_node_set_alpha) {
      // Keep the team/score header (owned by its sibling window), but suppress
      // the native pause choices and footer that can be reattached after the
      // first update. The custom overlay draws the only visible controls.
      for (uint32_t i = 0; i < 3; ++i)
        if (buttons[i]) match_node_set_alpha(buttons[i], 0.0f);
    }
    __atomic_store_n(&match_pause_skin_ready, skin_ready, __ATOMIC_RELEASE);
    __atomic_store_n(&match_pause_seen_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_pause_custom_active, skin_ready, __ATOMIC_RELEASE);
    // Opening cover remains until the normal heartbeat/context is ready.
    const uint32_t action = __atomic_exchange_n(&match_pause_custom_action, 0, __ATOMIC_ACQ_REL);
    uint32_t focus = pes_controller_pause_skin_focus();
    if (skin_ready) {
#if PES_MINI_SOCCER_EXPERIMENT
      if (pes_controller_mini_soccer_rules_active()) {
        if (action == PES_PAUSE_INPUT_BACK || action == PES_PAUSE_INPUT_DECIDE)
          main_menu_info_close();
        return match_pause_update_resume;
      }
      if (mini_soccer_active() && action == PES_PAUSE_INPUT_DECIDE && focus == 0u) {
        main_menu_info_open(MAIN_MENU_INFO_MINI_SOCCER);
        return match_pause_update_resume;
      }
#endif
      if (pes_controller_pause_top_menu_confirm_active()) {
        if (action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_UP ||
            action == PES_PAUSE_INPUT_RIGHT || action == PES_PAUSE_INPUT_DOWN) {
          __atomic_store_n(&match_pause_top_menu_confirm_focus,
                           pes_controller_pause_top_menu_confirm_focus() ^ 1u,
                           __ATOMIC_RELEASE);
        } else if (action == PES_PAUSE_INPUT_BACK ||
                   (action == PES_PAUSE_INPUT_DECIDE &&
                    pes_controller_pause_top_menu_confirm_focus() == 1u)) {
          __atomic_store_n(&match_pause_top_menu_confirm, 0,
                           __ATOMIC_RELEASE);
        } else if (action == PES_PAUSE_INPUT_DECIDE &&
                   pes_controller_pause_top_menu_confirm_focus() == 0u) {
          // Enter the accepted callback branch directly. Going through
          // ExecEventDecide would create the stock confirmation dialog again.
          __atomic_store_n(&match_pause_top_menu_confirm, 0,
                           __ATOMIC_RELEASE);
          __atomic_store_n(&pause_top_menu_transition_tick,
                           armGetSystemTick(), __ATOMIC_RELEASE);
          match_pause_go_top_menu(window);
          return match_pause_update_resume;
        }
        return match_pause_update_resume;
      }
      if (action == PES_PAUSE_INPUT_LEFT || action == PES_PAUSE_INPUT_UP)
        focus = focus ? focus - 1u : 3u;
      else if (action == PES_PAUSE_INPUT_RIGHT || action == PES_PAUSE_INPUT_DOWN)
        focus = (focus + 1u) % 4u;
      __atomic_store_n(&match_pause_custom_focus, focus, __ATOMIC_RELEASE);
      if (action == PES_PAUSE_INPUT_BACK && match_pause_pad_event_back) {
        __atomic_store_n(&pause_resume_transition_tick, armGetSystemTick(), __ATOMIC_RELEASE);
        __atomic_store_n(&pause_open_cover_tick, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&pause_editor_transition_tick, 0, __ATOMIC_RELEASE);
        match_pause_pad_event_back(window);
        return match_pause_update_resume;
      }
      if (action == PES_PAUSE_INPUT_DECIDE && focus == 3u) {
        __atomic_store_n(&match_pause_top_menu_confirm, 1,
                         __ATOMIC_RELEASE);
        // Default to Cancel, matching the console's safe confirmation flow.
        __atomic_store_n(&match_pause_top_menu_confirm_focus, 1,
                         __ATOMIC_RELEASE);
        return match_pause_update_resume;
      }
      if (action == PES_PAUSE_INPUT_DECIDE && match_pause_choice_touch) {
        __atomic_store_n(&pause_open_cover_tick, 0, __ATOMIC_RELEASE);
        debugPrintf("pause-v9: decide focus=%u window=%p\n", focus, window);
        if (focus == 0) {
          __atomic_store_n(&live_gameplan_returning_to_pause, 0, __ATOMIC_RELEASE);
          live_gameplan_open_requested = 1;
          __atomic_store_n(&pause_editor_transition_tick, armGetSystemTick(), __ATOMIC_RELEASE);
        } else {
          __atomic_store_n(&pause_settings_page,
                           focus == 2u ? PAUSE_SETTINGS_PAGE_CAMERA
                                       : PAUSE_SETTINGS_PAGE_GENERAL,
                           __ATOMIC_RELEASE);
          pause_settings_focus = 0;
        }
        // Verified native handler consumes only TouchEventInfo index at +8.
        // MatchPause has one native settings route. Both custom settings cards
        // host their page in that safe child and select content through
        // pause_settings_page.
        const uint32_t native_route = focus == 2u ? 1u : focus;
        const uint32_t event[4] = {0, 0, native_route, 0};
        match_pause_choice_touch(window, event);
        return match_pause_update_resume;
      }
    }
    const uint64_t gameplan_seen = __atomic_load_n(&match_gameplan_seen_tick,
                                                   __ATOMIC_ACQUIRE);
    if (!gameplan_seen ||
        armTicksToNs(armGetSystemTick() - gameplan_seen) > 500000000ULL) {
      // A live Pause root is not the Game Plan child. Clear any route left by
      // the previous visit before drawing the native Back helper.
      __atomic_store_n(&match_gameplan_pause_route, 0, __ATOMIC_RELEASE);
      pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_PAUSE, 32768, 32768);
      if (skin_ready) __atomic_store_n(&pause_open_cover_tick, 0, __ATOMIC_RELEASE);
      if (skin_ready && !live_gameplan_open_requested) {
        // Only a fresh Game Plan request clears the closing guard. Pause can
        // Update behind the child before its close animation has completed.
        __atomic_store_n(&pause_editor_transition_tick, 0, __ATOMIC_RELEASE);
      }
    }
    if (__atomic_exchange_n(&match_pause_back_requested, 0,
                            __ATOMIC_ACQ_REL) &&
        match_pause_pad_event_back) {
      __atomic_store_n(&pause_resume_transition_tick, armGetSystemTick(), __ATOMIC_RELEASE);
      match_pause_pad_event_back(window);
    }
  }
  return match_pause_update_resume;
}

void pes_controller_pause_back_request(void) {
  if (pes_controller_virtual_cursor_context() == PES_VIRTUAL_CURSOR_PAUSE)
    __atomic_store_n(&match_pause_back_requested, 1, __ATOMIC_RELEASE);
}

static void pes_match_pause_destroyed(void *window) {
  __atomic_store_n(&pause_open_cover_tick, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_skin_ready, 0, __ATOMIC_RELEASE);
  // Keep the last Pause heartbeat briefly. The native Pause object is
  // destroyed before its MyClubSquadEdit child receives the first Update, so
  // clearing this here made that child look like the pre-match Game Plan and
  // left an A helper at the bottom-right. The normal 5 s age check in the child
  // safely expires this route after returning to gameplay.
  __atomic_store_n(&match_pause_back_requested, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_custom_active, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_custom_action, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_custom_focus, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_top_menu_confirm, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_top_menu_confirm_focus, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_custom_page, MATCH_PAUSE_PAGE_ROOT,
                   __ATOMIC_RELEASE);
  __atomic_store_n(&match_pause_camera_seen_tick, 0, __ATOMIC_RELEASE);
  match_pause_camera_window = NULL;
  // Preserve ownership across Pause -> MyClubSquadEdit. The native Pause
  // object is destroyed before the Game Plan child receives its first update;
  // the next +/- request replaces this value when a new pause flow starts.
  match_gameplan_squad_data = NULL;
  match_gameplan_player_count = 0;
  uint32_t expected = PES_VIRTUAL_CURSOR_PAUSE;
  const int cleared = __atomic_compare_exchange_n(
      &virtual_cursor_context, &expected, PES_VIRTUAL_CURSOR_NONE, 0,
      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
  debugPrintf("input: MatchPause destroyed window=%p cursor_cleared=%d\n",
              window, cleared);
}

uintptr_t pes_match_pause_d1_entry(void *window) {
  pes_match_pause_destroyed(window);
  return match_pause_d1_resume;
}

uintptr_t pes_match_pause_d0_entry(void *window) {
  pes_match_pause_destroyed(window);
  return match_pause_d0_resume;
}

uintptr_t pes_match_result_full_entry(void *result, const char *name,
                                       uint32_t modal) {
  (void)name;
  (void)modal;
  if (result) {
    match_result_clear_handoff();
    match_result_window = result;
    __atomic_store_n(&match_result_seen_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    void *listener = match_listener_instance ? *match_listener_instance : NULL;
    uint8_t final_result = 0;
    if (listener)
      memcpy(&final_result, (unsigned char *)listener + 0x18ff3,
             sizeof(final_result));
    __atomic_store_n(&match_result_final_seen, final_result ? 1u : 0u,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_postmatch_custom_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&match_result_page, MATCH_RESULT_PAGE_FINAL,
                     __ATOMIC_RELEASE);
    match_result_set_surface(MATCH_RESULT_SURFACE_FULL_MENU);
    if (fixdemo_trophy_ui_active()) {
      // The constructor has not initialized its nodes yet. Its update hook
      // hides the live layout; never activate the result cursor in between.
      match_result_ceremony_hold(NULL);
    } else if (final_result) {
      // Keep the native bottom-right Next footer reachable with A while the
      // result tile list itself stays hidden. B is handled as Top Menu.
      pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_FULL_TIME, 56753, 61734);
    } else {
      pes_virtual_cursor_activate(PES_VIRTUAL_CURSOR_FULL_TIME, 32768, 32768);
    }
  }
  return match_result_full_resume;
}

uintptr_t pes_match_result_half_entry(void *result, const char *name,
                                       uint32_t modal) {
  (void)name;
  (void)modal;
  debugPrintf("ml-v5-diag: halftime menu enter window=%p\n",result);
  if (result) {
    match_result_clear_handoff();
    match_result_window = result;
    __atomic_store_n(&match_result_seen_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    // Reaching the half-time menu is the marker that the next overview and
    // menu belong to the full-time flow.
    __atomic_store_n(&match_result_page, MATCH_RESULT_PAGE_INTERVAL,
                     __ATOMIC_RELEASE);
    const uint32_t surface = match_result_interval_surface(
        MATCH_RESULT_SURFACE_HALF_MENU, MATCH_RESULT_SURFACE_FULL_MENU);
    match_result_set_surface(surface);
    __atomic_store_n(&match_result_half_menu_seen, 1, __ATOMIC_RELEASE);
    if (fixdemo_trophy_ui_active())
      match_result_ceremony_hold(NULL);
    else
      pes_virtual_cursor_activate(surface == MATCH_RESULT_SURFACE_HALF_MENU
                                      ? PES_VIRTUAL_CURSOR_HALF_TIME
                                      : PES_VIRTUAL_CURSOR_FULL_TIME,
                                  32768, 32768);
  }
  debugPrintf("ml-v5-diag: halftime menu resume native window=%p\n",result);
  return match_result_half_resume;
}

uintptr_t pes_match_result_half_update_entry(void *result) {
  if (fixdemo_trophy_ui_active()) {
    match_result_ceremony_hold(result);
    return match_result_half_update_resume;
  }
  if (result && !__atomic_load_n(&match_result_exit_requested,
                                 __ATOMIC_ACQUIRE) &&
      !match_result_handoff_active()) {
    match_result_window = result;
    __atomic_store_n(&match_result_seen_tick, armGetSystemTick(),
                     __ATOMIC_RELEASE);
    __atomic_store_n(&match_result_page, MATCH_RESULT_PAGE_INTERVAL,
                     __ATOMIC_RELEASE);
    const uint32_t surface = match_result_interval_surface(
        MATCH_RESULT_SURFACE_HALF_MENU, MATCH_RESULT_SURFACE_FULL_MENU);
    match_result_set_surface(surface);
    match_result_prepare_skin(result);
    pes_virtual_cursor_activate(surface == MATCH_RESULT_SURFACE_HALF_MENU
                                    ? PES_VIRTUAL_CURSOR_HALF_TIME
                                    : PES_VIRTUAL_CURSOR_FULL_TIME,
                                32768, 32768);
  }
  match_result_process_controller_input(result);
  return match_result_half_update_resume;
}

void pes_main_menu_graphics_destroyed(void) {
  if (!__atomic_exchange_n(&main_menu_graphics_active, 0,
                           __ATOMIC_ACQ_REL))
    return;
  if (main_menu_match_page && exhibition_node_set_visible)
    exhibition_node_set_visible(main_menu_match_page, 1, 2);
  __atomic_store_n(&main_menu_controller_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&virtual_cursor_context, PES_VIRTUAL_CURSOR_NONE,
                   __ATOMIC_RELEASE);
  main_menu_focus_painted = 0;
  debugPrintf("UE4 menu: graphics settings closed parent_page=%p restored=%u\n",
              main_menu_match_page, main_menu_match_page != NULL);
}

uintptr_t pes_main_menu_graphics_d1_entry(void *object) {
  (void)object;
  pes_main_menu_graphics_destroyed();
  return pes_main_menu_graphics_d1_resume;
}

uintptr_t pes_main_menu_graphics_d0_entry(void *object) {
  (void)object;
  pes_main_menu_graphics_destroyed();
  return pes_main_menu_graphics_d0_resume;
}

// Entry hook for ScreenTapManager::Update. ControlModeInfo is the original x2
// argument here, so its methods provide authoritative offense/defense context
// even while every ButtonObject is idle.
uintptr_t pes_mobile_screen_tap_entry(void *control_mode_ptr) {
  const uint64_t now = armGetSystemTick();
  const uint64_t previous_seen =
      __atomic_load_n(&mobile_control_seen_tick, __ATOMIC_ACQUIRE);
  const int resumed =
      !previous_seen || armTicksToNs(now - previous_seen) > 500000000ULL;
  int mode = PES_MOBILE_CONTROL_UNKNOWN;
  if (control_mode_ptr && mobile_is_mode_defense &&
      mobile_is_mode_defense(control_mode_ptr))
    mode = PES_MOBILE_CONTROL_DEFENSE;
  else if (control_mode_ptr && mobile_is_mode_offense &&
           mobile_is_mode_offense(control_mode_ptr))
    mode = PES_MOBILE_CONTROL_OFFENSE;
  __atomic_store_n(&mobile_control_mode, (uint32_t)mode, __ATOMIC_RELEASE);
  // Fallback for matches configured without an entrance cinematic.
  if (mode == PES_MOBILE_CONTROL_OFFENSE || mode == PES_MOBILE_CONTROL_DEFENSE) {
    kickoff_loading_reveal();
    pause_resume_reveal();
  }
  __atomic_store_n(&mobile_control_seen_tick, now, __ATOMIC_RELEASE);
  // MatchSetup owns normal rule commits. Reassert only when ScreenTap resumes
  // after a lifecycle gap (half/extra-time, suspend or menu hand-off). Calling
  // four native setters plus debug logging on every rendered frame caused the
  // visible 60-fps pacing spikes reported on hardware.
  if (resumed &&
      __atomic_load_n(&exhibition_match_settings_armed, __ATOMIC_ACQUIRE))
    exhibition_apply_match_settings(NULL);
  static int previous_mode = -1;
  uint32_t generation =
      __atomic_load_n(&mobile_control_generation, __ATOMIC_ACQUIRE);
  if (resumed || mode != previous_mode)
    generation = __atomic_add_fetch(&mobile_control_generation, 1,
                                    __ATOMIC_RELEASE);
  if (mode != previous_mode && mobile_context_log_count < 24) {
    mobile_context_log_count++;
    debugPrintf("input: ScreenTapManager entry control=%p mode=%d "
                "generation=%u\n",
                control_mode_ptr, mode, generation);
  }
  previous_mode = mode;
  return mobile_screen_tap_entry_resume;
}

// The Android/mobile match initializer calls SetPadNo(1), which this binary
// deliberately collapses to -1. In the 2P lab, use CursorData's side marker
// (HOME=0, AWAY=2) to bind both stock cursors to their real Switch pad ports.
// Outside the lab, bind only HOME to port zero and leave AWAY CPU-owned.
static void pes_cursor_set_pad_no(void *cursor_ptr, uint32_t requested) {
  if (!cursor_ptr)
    return;
  const int connected = cobra_controller_is_connected();
  uint8_t side = 0xff;
  memcpy(&side, cursor_ptr, sizeof(side));
  int32_t pad_no = requested == 1 ? 0 : (requested ? -1 : 0);
  if (pes_controller_native_pad_lab_two_player()) {
    if (side == 0)
      pad_no = 0;
    else if (side == 2)
      pad_no = 1;
  } else if (side == 2) {
    // AWAY remains CPU-owned in one-player Exhibition. Mapping this cursor to
    // pad zero made the selected COM defender user-controlled while the 1P
    // command router correctly refused AWAY input, leaving it motionless when
    // HOME had possession.
    pad_no = -1;
  }
  memcpy((unsigned char *)cursor_ptr + 16, &pad_no, sizeof(pad_no));
  if (cursor_pad_log_count < 16) {
    cursor_pad_log_count++;
    debugPrintf("input: CursorData::SetPadNo cursor=%p requested=%u "
                "side=%u connected=%d stored=%d twoP=%d\n",
                cursor_ptr, requested, side, connected, pad_no,
                pes_controller_native_pad_lab_two_player());
  }
}

// Mobile setup also disables all real-pad slots. The 2P lab re-enables exactly
// ports 0 and 1 from the HID connection mask. Normal Exhibition keeps the
// original port-zero compatibility behavior.
static void pes_set_real_pad_is_enable(void *pad_input_ptr, uint32_t pad_no,
                                       uint32_t requested_enable) {
  if (!pad_input_ptr || pad_no > 7)
    return;
  const uint32_t connected_mask =
      pes_controller_native_hid_connected_mask();
  const int connected = pad_no < 2 &&
                        (connected_mask & (1u << pad_no)) != 0;
  uint8_t enabled = (requested_enable != 0 || pad_no == 0) ? 1 : 0;
  if (pes_controller_native_pad_lab_two_player())
    enabled = pad_no < 2 && connected ? 1 : 0;
  *((unsigned char *)pad_input_ptr + 0x86ca0 + pad_no) = enabled;
  if ((pad_no < 2 || requested_enable) && real_pad_log_count < 24) {
    real_pad_log_count++;
    debugPrintf("input: PadInput::SetRealPadIsEnable object=%p pad=%u "
                "requested=%u connected=%d mask=0x%x stored=%u twoP=%d\n",
                pad_input_ptr, pad_no, requested_enable != 0, connected,
                connected_mask, enabled,
                pes_controller_native_pad_lab_two_player());
  }
}

static int custom_playlist_scene_mode(int visible_watch) {
  if (visible_watch || pes_controller_pause_skin_active() ||
      pes_controller_match_result_skin()) return CUSTOM_PLAYLIST_SCENE_OFF;
  /* Loading is itself a frontend owner. Team selection and the hub are
   * deliberately retired before their replacement finishes constructing.
   * VS remains loading until kickoff_loading_reveal sees real presentation. */
  if (pes_controller_2p_transition_active()) return CUSTOM_PLAYLIST_SCENE_LOADING;
  if (pes_mobile_control_active_mode() != PES_MOBILE_CONTROL_UNKNOWN)
    return CUSTOM_PLAYLIST_SCENE_OFF;
  return (pes_main_menu_controller_active() ||
      competition_frontend_state() != COMPETITION_FRONTEND_NONE ||
      pes_controller_2p_team_selector_active() || pes_controller_2p_prematch_hub_active())
      ? CUSTOM_PLAYLIST_SCENE_MENU : CUSTOM_PLAYLIST_SCENE_OFF;
}

// Called on cobra's game thread at the end of Pad::Update's clear/touch phase,
// immediately before the game computes clicked/released/repeated edges.
uintptr_t cobra_pad_apply_input(void *pad_ptr) {
  // A mode transition changes the effective crowd policy. This is cached:
  // no native audio write occurs while that policy remains unchanged.
  mini_soccer_presentation_sync(__atomic_load_n(
      &pause_settings_chant, __ATOMIC_ACQUIRE));
#if PES_MINI_SOCCER_EXPERIMENT
  mini_soccer_check_setup();
#endif
  const uint32_t menu_confirm = __atomic_exchange_n(
      &main_menu_confirm_pending, 0, __ATOMIC_ACQ_REL);
  if (menu_confirm && pes_main_menu_controller_active() &&
      !pes_controller_start_prompt(NULL, NULL)) {
    /* Controller A is also delivered through the mobile/menu tap bridge.
     * Once the modular frontend owns the screen, the pending value still
     * contains the native tile focus (usually Modes), not the submenu focus.
     * Route that confirm into the frontend instead of reopening the native
     * tile and resetting Cup/League/Master League back to Cup.  Feeding the
     * same A edge into the frontend latch also prevents the later raw-pad
     * pass in this frame from double-confirming it. */
    if (competition_frontend_active())
      competition_frontend_pad_event(1u << 1, 0);
    else
      main_menu_activate_choice(menu_confirm - 1u);
  }
  main_menu_2p_team_selector_refresh_ratings();
  main_menu_2p_team_selector_process_pending();
  { const uint64_t stamp=scene_runtime_ms();ManagerLeagueAudioFrame frame;
    manager_client_audio_frame(&frame,stamp);
    if(competition_frontend_state()!=COMPETITION_FRONTEND_MANAGER_DUMMY)frame.visible_watch=0;
    custom_playlist_native_tick(custom_playlist_scene_mode(frame.visible_watch),stamp);
    manager_league_audio_publish(&frame);manager_league_audio_native_pump(stamp);
  }
  league_process_portrait_requests();
  match_hud_process_portrait_requests();
  editor_process_portrait_requests();
  player_commentary_roster_tick();
  main_menu_2p_prematch_hub_process_pending();
  // Cobra::Pad::Update runs on the match game thread every frame, including
  // frames where PauseButton itself is not scheduled. Consume the frontend
  // request here first; the PauseButton wrapper remains a UI-thread fallback.
  match_pause_dispatch_pending();
  if (native_two_player_recovery_tick()) {
    // The Controller Support applet owns the foreground while pairing.  Do
    // not let the stale frame that opened it reach Cobra as a gameplay press.
    unsigned char *recovery_pad = pad_ptr;
    if (recovery_pad) {
      const uint32_t zero = 0;
      memcpy(recovery_pad + 16, &zero, sizeof(zero));
      for (int index = 0; index < 24; index++)
        memcpy(recovery_pad + 140 + index * 4, &zero, sizeof(zero));
    }
    return cobra_pad_update_resume;
  }
  unsigned char *pad = pad_ptr;
  if (pad) {
    int32_t pad_id;
    uint32_t previous;
    uint32_t current;
    memcpy(&pad_id, pad + 4, sizeof(pad_id));
    memcpy(&previous, pad + 12, sizeof(previous));
    memcpy(&current, pad + 16, sizeof(current));
    const int lab_active = pes_controller_native_pad_lab_active();
    const int two_player = pes_controller_native_pad_lab_two_player();
    const int use_p2 = two_player && pad_id == 1;
    const int reject_pad = lab_active &&
                           (pad_id < 0 || pad_id > (two_player ? 1 : 0));
    const uint64_t packed = reject_pad
                                ? 0
                                : __atomic_load_n(
                                      use_p2 ? &cobra_pad_input_p2
                                             : &cobra_pad_input,
                                      __ATOMIC_ACQUIRE);
    const uint32_t right_packed = reject_pad
                                      ? 0
                                      : __atomic_load_n(
                                            use_p2
                                                ? &cobra_pad_right_input_p2
                                                : &cobra_pad_right_input,
                                            __ATOMIC_ACQUIRE);
    uint32_t buttons = (uint32_t)packed;
    const int32_t x = (int16_t)(packed >> 32);
    const int32_t y = (int16_t)(packed >> 48);
    const int32_t right_x = (int16_t)right_packed;
    const int32_t right_y = (int16_t)(right_packed >> 16);
    const uint32_t current_before = current;
    current |= buttons;
    memcpy(pad + 16, &current, sizeof(current));
    for (int index = 0; index < 16; index++) {
      const int32_t value = buttons & (1u << index) ? 0x7fff : 0;
      memcpy(pad + 140 + index * 4, &value, sizeof(value));
    }
    const int32_t directions[4] = {
        y < 0 ? -y : 0,
        y > 0 ? y : 0,
        x < 0 ? -x : 0,
        x > 0 ? x : 0,
    };
    memcpy(pad + 140 + 16 * 4, directions, sizeof(directions));
    // cobra::game::Pad::GetAxis maps axes 2/3 to the four values at
    // 0xdc..0xe8. PadInputUnit then stores them as StickKind 1, alongside
    // the left-stick StickKind 0 history. Keep both sticks genuinely native.
    const int32_t right_directions[4] = {
        right_y < 0 ? -right_y : 0,
        right_y > 0 ? right_y : 0,
        right_x < 0 ? -right_x : 0,
        right_x > 0 ? right_x : 0,
    };
    memcpy(pad + 140 + 20 * 4, right_directions,
           sizeof(right_directions));
    /* Competition setup is a P1-owned surface.  P2 stays available for the
     * later Hub assignment, but cannot move the Match/Modes/Cup menus. */
    const int p1_menu_input = pad_id == 0;
    if (p1_menu_input)
      pes_main_menu_pad_event(current, previous);
    pes_exhibition_search_pad_event(current, previous);
    if (nx_loading_active() || (p1_menu_input && competition_frontend_take_input_consumed()) ||
        (competition_frontend_active() && !p1_menu_input) ||
        __atomic_load_n(&main_menu_info_popup, __ATOMIC_ACQUIRE) !=
            MAIN_MENU_INFO_CLOSED ||
        __atomic_load_n(&main_menu_video_settings_open, __ATOMIC_ACQUIRE)) {
      // Navigation was consumed by the custom overlay. Keep its buttons and
      // axes away from the four native tiles underneath the modal.
      current &= ~buttons;
      memcpy(pad + 16, &current, sizeof(current));
      const int32_t zero = 0;
      for (int index = 0; index < 24; index++)
        memcpy(pad + 140 + index * 4, &zero, sizeof(zero));
    }
    if (packed != cobra_pad_last_applied && cobra_pad_apply_log_count < 64) {
      cobra_pad_apply_log_count++;
      debugPrintf("input: cobra apply pad=%p id=%d packed=0x%llx "
                  "buttons=0x%x previous=0x%x current=0x%x->0x%x "
                  "axis=%d,%d right=%d,%d raw=%d,%d,%d,%d resume=%p\n",
                  pad_ptr, pad_id, (unsigned long long)packed, buttons,
                  previous, current_before, current, x, y, right_x, right_y,
                  directions[0], directions[1], directions[2], directions[3],
                  (void *)cobra_pad_update_resume);
      cobra_pad_last_applied = packed;
    }
  }
  return cobra_pad_update_resume;
}

extern void cobra_pad_update_hook(void);
extern void pes_match_cursor_info_from_tmpdb_hook(void);
extern void pes_match_replay_check_skip_hook(void);
extern void pes_match_goal_demo_update_hook(void);
extern void pes_match_goal_demo_init_hook(void);
extern void pes_match_tutorial_guide_update_hook(void);
extern void pes_match_flow_check_skip_fix_demo_hook(void);
extern void pes_match_pause_update_hook(void);
extern void pes_match_squad_edit_update_hook(void);
extern void pes_match_team_stats_update_hook(void);
extern void pes_match_pause_d1_hook(void);
extern void pes_match_pause_d0_hook(void);
extern void pes_match_result_full_hook(void);
extern void pes_match_result_half_hook(void);
extern void pes_match_result_half_update_hook(void);
extern void pes_exhibition_match_setup_data_hook(void);
extern void pes_main_menu_graphics_d1_hook(void);
extern void pes_main_menu_graphics_d0_hook(void);
extern void pes_mobile_screen_tap_entry_hook(void);
extern void pes_exhibition_flow_create_hook(void);
extern void pes_exhibition_tutorial_main_hook(void);
extern void pes_exhibition_strategy_main_hook(void);
extern void pes_exhibition_strategy_created_hook(void);
extern void pes_exhibition_training_touch_hook(void);
extern void pes_exhibition_training_list_hook(void);
extern void pes_exhibition_training_child_hook(void);
extern void pes_exhibition_training_footer_hook(void);
extern void pes_exhibition_search_post_hook(void);
extern void pes_exhibition_search_user_name_hook(void);
extern void pes_exhibition_search_task_ready_hook(void);
extern void pes_exhibition_filter_teams_hook(void);
extern void pes_exhibition_string_get_hook(void);
extern void pes_title_prompt_ready_hook(void);
extern void pes_main_menu_simplify_hook(void);
extern void pes_main_menu_selected_hook(void);
extern void ue4_tickrate_clamp_hook(void);
extern void pes_virtual_pad_update_original(void *virtual_pad);

// Called only on the UE game thread, never from a renderer callback. Use the
// native console setter so render-thread-safe CVar propagation stays intact.
static void stadium_shadow_budget_tick(void) {
  static uint64_t last_tick;
  const uint64_t now = armGetSystemTick();
  if (last_tick && armTicksToNs(now - last_tick) < 500000000ULL)
    return;
  last_tick = now;
  const uint32_t mode = __atomic_load_n(&stadium_shadow_budget_requested,
                                       __ATOMIC_ACQUIRE);
  const int day = mode == 1u;
  int observed_cascades = -1;
  static StadiumShadowBudget budgets[STADIUM_SHADOW_LIMIT_COUNT];
  static uint32_t observed_match[STADIUM_SHADOW_LIMIT_COUNT];
  static uint32_t unavailable;
  void *manager = stadium_console_manager ? *stadium_console_manager : NULL;
  if (manager && stadium_find_cvar && stadium_cvar_int && stadium_cvar_set &&
      stadium_cvar_flags && stadium_int_cvar_vtable) {
    for (unsigned i = 0; i < STADIUM_SHADOW_LIMIT_COUNT; ++i) {
      const char *setting = stadium_shadow_limits[i].name;
      // High Day replaces CSM with the shared analytic roof receiver.
      // Negative caps leave native resolution alone; other modes restore CSM.
      const int cap = stadium_shadow_limits[i].cap;
      uint16_t name[48] = {0}, value[16] = {0};
      for (unsigned j = 0; setting[j]; ++j) name[j] = (uint8_t)setting[j];
      void *cvar = stadium_find_cvar(manager, name);
      uintptr_t vtable = 0;
      if (cvar) memcpy(&vtable, cvar, sizeof(vtable));
      // Do not call FConsoleVariable<int> methods on a reference/float CVar.
      if (vtable != stadium_int_cvar_vtable) {
        if (cap == 0) observed_cascades = -2;
#ifdef PERF_TRACE
        if (!(unavailable & (1u << i))) {
          char line[128];
          snprintf(line, sizeof(line), "[SHADOWBUDGET] %s unavailable/type-mismatch; native retained\n", setting);
          perf_trace_log_line(line);
        }
#endif
        unavailable |= 1u << i;
        continue;
      }
      const int before = stadium_cvar_int(cvar);
      if (cap == 0) observed_cascades = before;
      const uint32_t priority = stadium_cvar_flags(cvar) & 0xff000000u;
      const int target = stadium_shadow_budget_target(&budgets[i], day, before, priority, cap);
#ifdef PERF_TRACE
      // Include already-low values once per match, so absence of a write is
      // distinguishable from a missing cascade CVar in the final test log.
      const uint32_t match = __atomic_load_n(&stadium_perf_match_id, __ATOMIC_ACQUIRE);
      if (mode && match != observed_match[i]) {
        char line[192];
        snprintf(line, sizeof(line), "[SHADOWBUDGET] observe match=%u day=%u %s current=%d cap=%d target=%d\n",
                 match, day, setting, before, cap, target);
        perf_trace_log_line(line);
        observed_match[i] = match;
      }
#endif
      if (target == before || target < 0) continue;
      char digits[16];
      snprintf(digits, sizeof(digits), "%d", target);
      for (unsigned j = 0; digits[j]; ++j) value[j] = (uint8_t)digits[j];
      stadium_cvar_set(cvar, value, priority);
      const int after = stadium_cvar_int(cvar);
      if (cap == 0) observed_cascades = after;
      stadium_shadow_budget_applied(&budgets[i], day, before, after, priority, cap);
#ifdef PERF_TRACE
      char line[192];
      snprintf(line, sizeof(line), "[SHADOWBUDGET] day=%u %s before=%d target=%d actual=%d priority=%08x\n",
               day, setting, before, target, after, priority);
      perf_trace_log_line(line);
#endif
    }
  }
  (void)unavailable;
  (void)observed_match;
  /* -1 = unavailable/not yet observed, -2 = wrong native CVar type. Include
   * mode so a Day observation cannot be reported as a new Night setting. */
  const uint32_t observed_value = observed_cascades >= -2 && observed_cascades < 65533
      ? (uint32_t)(observed_cascades + 2) : 1u;
  __atomic_store_n(&stadium_shadow_observed, (mode << 16) | observed_value, __ATOMIC_RELEASE);
#ifdef PERF_TRACE
  // Refresh labels once per prepared match, after native SaveData exists.
  // Its quality getter takes a mutex and reads JSON; never poll it at boot
  // or throughout gameplay. Video Settings already publishes later changes.
  static uint32_t last_profile_match;
  const uint32_t profile_match = __atomic_load_n(&stadium_perf_match_id, __ATOMIC_ACQUIRE);
  if (mode && profile_match != last_profile_match) {
    if (main_menu_get_graphics_quality) {
      uint32_t q = main_menu_get_graphics_quality();
      if (q <= 2u) __atomic_store_n(&main_menu_video_graphics, q, __ATOMIC_RELEASE);
    }
    if (main_menu_get_frame_rate_mode) {
      uint32_t f = main_menu_get_frame_rate_mode();
      if (f <= 1u) __atomic_store_n(&main_menu_video_frame_rate, f, __ATOMIC_RELEASE);
    }
    last_profile_match = profile_match;
  }
  static uint32_t last_speed_count, last_live;
  uint32_t count = __atomic_load_n(&pause_game_speed_debug_apply_count, __ATOMIC_ACQUIRE);
  if (count && pause_basic_status_get_pes_module_thread_fps) {
    float live = pause_basic_status_get_pes_module_thread_fps();
    uint32_t milli = isfinite(live) && live > 0 && live < 1000 ? (uint32_t)(live * 1000 + 0.5f) : 0;
    if (count != last_speed_count || milli != last_live) {
      char line[160];
      snprintf(line, sizeof(line), "[GAMESPEED] sample count=%u target=%u live_milli=%u paused=%u\n",
               count, __atomic_load_n(&pause_game_speed_debug_target_fps, __ATOMIC_ACQUIRE),
               milli, pes_controller_pause_skin_active());
      perf_trace_log_line(line);
    }
    last_live = milli;
  }
  last_speed_count = count;
#endif
}

uintptr_t ue4_tickrate_clamp(void *engine) {
  (void)engine;
  stadium_shadow_budget_tick();
  return ue4_tickrate_resume;
}

// Visibility is part of the mobile control state: forcing these MovieClips
// hidden also prevents their ButtonObjects from accepting the synthetic touch
// stream. Keep every clip logically visible and interactive, but make all six
// pieces fully transparent during native single-player Exhibition. This is an
// intentional hardware probe: movement and the four actions must continue
// through Cobra/native pad with no visible virtual-controller assistance.
void pes_virtual_pad_update_info(void *virtual_pad) {
  static void *tinted_clips[6];
  static uint8_t hidden_states[6];
  static const uint32_t clip_offsets[6] = {72, 80, 88, 96, 104, 112};

  pes_virtual_pad_update_original(virtual_pad);
  if (!virtual_pad || !virtual_pad_set_color)
    return;
  const int hide_native_single =
      pes_controller_native_pad_lab_active() &&
      !pes_controller_native_pad_lab_two_player();
  for (unsigned int index = 0; index < 6; index++) {
    void *clip = NULL;
    memcpy(&clip, (const uint8_t *)virtual_pad + clip_offsets[index],
           sizeof(clip));
    if (clip && (clip != tinted_clips[index] ||
                 hidden_states[index] != (uint8_t)hide_native_single)) {
      // Movement-stick layers remain transparent in every mode. The four
      // action clips normally retain the established faint tint, but become
      // completely transparent for the native single-Exhibition probe.
      const float alpha = hide_native_single || index < 2u ? 0.0f : 0.02f;
      virtual_pad_set_color(clip, 1.0f, 1.0f, 1.0f, alpha);
      tinted_clips[index] = clip;
      hidden_states[index] = (uint8_t)hide_native_single;
    }
  }
}

static void pes_match_visual_model_action(void *manager) {
  // Always keep native updates/registry locks/lifecycle running. Only suppress
  // the resulting assist draw objects; power/name/2D HUD paths are untouched.
  if (match_visual_model_action_original)
    match_visual_model_action_original(manager);
  const int show = 0;
  const uint32_t setplay_context =
      pes_controller_native_pad_lab_setplay_context();
  int native_setplay_trajectory = 0;
  if (pes_controller_native_pad_lab_active()) {
    if (setplay_context == PES_SETPLAY_GOAL_KICK ||
        setplay_context == PES_SETPLAY_CORNER ||
        setplay_context == PES_SETPLAY_FREE_KICK) {
      native_setplay_trajectory =
          pes_controller_native_pad_lab_trajectory_enabled();
    }
  }
  pes_hide_pitch_assists(manager, show, match_visual_model_set_disp);
  if (native_setplay_trajectory)
    pes_set_pitch_trajectory(manager, 1, match_visual_model_set_disp);
}

static void patch_checked_u32(uintptr_t address, uint32_t expected,
                              uint32_t replacement, const char *name) {
  const uint32_t found = *(const uint32_t *)address;
  if (found != expected)
    fatal_error("Unexpected %s instruction at %p: 0x%08x (expected "
                "0x%08x)",
                name, (void *)address, found, expected);
  *(uint32_t *)address = replacement;
}

static uintptr_t *find_vtable_method_slot(so_module *module,
                                           const char *vtable_symbol,
                                           uintptr_t method_runtime,
                                           uint32_t slot_limit) {
  const uintptr_t vtable = so_find_addr(module, vtable_symbol);
  if (!vtable || !method_runtime)
    return NULL;
  for (uint32_t index = 2; index < slot_limit; index++) {
    uintptr_t *slot = (uintptr_t *)(vtable + index * sizeof(uintptr_t));
    if (*slot == method_runtime)
      return slot;
  }
  return NULL;
}

#include "fixdemo_scene_trace.inc"
#include "native_prematch_reveal.inc"
#include "realface_load_probe.inc"
#include "model_quality_policy.inc"
#include "fixdemo_trophy_config.inc"
#define PESNX_TROPHY_SPARKS_RUNTIME 1
static uint64_t fixdemo_trophy_sparks_active_epoch(void);
#include "fixdemo_trophy_sparks.inc"
#include "fixdemo_trophy_props.inc"
#define PESNX_TROPHY_AUDIO_OBSERVE_RUNTIME 1
static void fixdemo_trophy_audio_observe(uint64_t now_ms);
#include "fixdemo_trophy_result.inc"
#include "fixdemo_trophy_audio.inc"

/* UE observes only atomic ceremony tokens and bounded prop metadata. No saved
 * native PES object is dereferenced from the world tick. */
static uint64_t fixdemo_trophy_sparks_active_epoch(void) {
  return __atomic_load_n(&fixdemo_trophy_ui_token, __ATOMIC_ACQUIRE);
}
static void fixdemo_trophy_sparks_update_world(void *world, float seconds) {
  if (!trophy_sparks.epoch) return;
  const uint64_t active = fixdemo_trophy_sparks_active_epoch();
  const uint64_t playing = __atomic_load_n(&fixdemo_trophy_ui_playing_token, __ATOMIC_ACQUIRE);
  const int skip = active && active == __atomic_load_n(&fixdemo_trophy_ui_skip, __ATOMIC_ACQUIRE);
  const uint64_t generation = fixdemo_spark_owner_generation(&fixdemo_trophy_prop_lifecycle, active);
  fixdemo_trophy_sparks_tick(world, seconds, active,
      active == playing ? playing : 0, generation, skip);
}

static ObjectInitializerArrayState *find_array_state(Ue4Array *array) {
  ObjectInitializerArrayState *empty = NULL;
  for (int i = 0; i < OBJECT_INITIALIZER_STATE_SLOTS; i++) {
    ObjectInitializerArrayState *state = &object_initializer_states[i];
    Ue4Array *key = __atomic_load_n(&state->array, __ATOMIC_ACQUIRE);
    if (key == array)
      return state;
    if (!key && !empty)
      empty = state;
  }

  if (empty) {
    Ue4Array *expected = NULL;
    if (__atomic_compare_exchange_n(&empty->array, &expected, array, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
      return empty;
    if (expected == array)
      return empty;
  }
  return NULL;
}

static int fields_are_sane(const Ue4Array *array, int32_t old_num) {
  return old_num >= 0 && old_num < OBJECT_INITIALIZER_MAX_ITEMS &&
         array->num == old_num + 1 && array->max >= 0 &&
         array->max < OBJECT_INITIALIZER_MAX_ITEMS;
}

// Returns the old element index so the assembly shim can repair callers that
// keep it in x19 across ResizeGrow.
int32_t ue4_object_initializer_resize_hook_c(Ue4Array *array,
                                             int32_t old_num) {
  ObjectInitializerArrayState *state = find_array_state(array);
  const void *incoming_data = array->data;
  const int32_t incoming_num = array->num;
  const int32_t incoming_max = array->max;
  const int sane = fields_are_sane(array, old_num);

  int32_t safe_old_num = old_num;
  if (!sane) {
    // The observed crash had both Num and the high half of Data overwritten.
    // Resetting the transient initializer stack is safer than honoring an
    // index that would request hundreds of MiB and write far out of bounds.
    safe_old_num = 0;
    array->num = 1;
    debugPrintf("UE4 ResizeGrow: CORRUPT array=%p data=%p num=%d max=%d "
                "old=%d; reset old=0\n",
                array, incoming_data, incoming_num, incoming_max, old_num);
  }

  void *old_data = NULL;
  int32_t old_capacity = 0;
  if (state && state->data) {
    old_data = state->data;
    old_capacity = state->max;
    if (incoming_data != state->data)
      debugPrintf("UE4 ResizeGrow: repaired Data %p -> %p for array=%p\n",
                  incoming_data, state->data, array);
  } else if (sane && incoming_data &&
             (uintptr_t)incoming_data >= 0x100000000ULL) {
    old_data = (void *)incoming_data;
    old_capacity = incoming_max;
  }

  int32_t required = array->num;
  int32_t new_max = old_capacity > 0
                        ? old_capacity + old_capacity / 2 + 16
                        : 4;
  if (new_max < required)
    new_max = required;
  if (new_max > OBJECT_INITIALIZER_MAX_ITEMS)
    fatal_error("UE4 object-initializer array exceeded safe capacity: %d",
                new_max);

  void *new_data = ue4_fmemory_malloc((uint64_t)new_max * sizeof(void *), 0);
  if (!new_data)
    fatal_error("UE4 object-initializer allocation failed: %d items", new_max);
  memset(new_data, 0, (size_t)new_max * sizeof(void *));

  int32_t copy_count = safe_old_num;
  if (copy_count > old_capacity)
    copy_count = old_capacity;
  if (old_data && copy_count > 0)
    memcpy(new_data, old_data, (size_t)copy_count * sizeof(void *));

  array->data = new_data;
  array->max = new_max;
  if (state) {
    state->data = new_data;
    state->max = new_max;
    state->growths++;
  }

  debugPrintf("UE4 ResizeGrow: array=%p old=%d num=%d max=%d -> data=%p "
              "max=%d growth=%u\n",
              array, safe_old_num, array->num, incoming_max, new_data, new_max,
              state ? state->growths : 0);
  return safe_old_num;
}

extern void ue4_object_initializer_resize_hook(void);

#include "friend_press.inc"
#include "native_skill_controls.inc"
#include "com_defence.inc"
#include "native_pad_lab.inc"
#if PES_MINI_SOCCER_EXPERIMENT
#include "mini_soccer_pitch.inc"
#include "mini_soccer_intro.inc"
#endif
#include "stadium_canary.inc"
#include "native_weather.inc"
#if PES_MINI_SOCCER_EXPERIMENT
#include "mini_soccer_players.inc"
#include "mini_soccer_setpieces.inc"
#include "mini_soccer_fence.inc"
#endif
#include "mini_soccer_presentation.inc"
#include "referee_presentation.h"
static uint32_t referee_presentation_layout_ok;

static const unsigned char *referee_presentation_code(
    so_module *module, const char *symbol, size_t bytes) {
  if (!module || !module->load_base || !module->load_virtbase) return NULL;
  const uintptr_t rx = so_try_find_addr_rx(module, symbol);
  const uintptr_t alias = (uintptr_t)module->load_virtbase;
  if (!rx || rx < alias || rx - alias > module->load_size ||
      bytes > module->load_size - (rx - alias)) return NULL;
  return (const unsigned char *)module->load_base + (rx - alias);
}

static void referee_presentation_install(so_module *module) {
  const uint32_t id_guard[] = {0xb9400000, 0xd65f03c0};
  const uint32_t exec_guard[] = {0x3941f400, 0xd65f03c0};
  const uint32_t scene_guard[] = {0x91005000, 0xd65f03c0};
  const uint32_t classifier_guard[] = {
      0x52802f48, 0x72a00068, 0x6b08001f, 0x1a9f17e0, 0xd65f03c0};
  const unsigned char *id = referee_presentation_code(module,
      "_ZNK5match8registry8DemoInfo12GetFixDemoIdEv", sizeof(id_guard));
  const unsigned char *exec = referee_presentation_code(module,
      "_ZNK5match8registry8DemoInfo13IsFixDemoExecEv", sizeof(exec_guard));
  const unsigned char *scene = referee_presentation_code(module,
      "_ZNK5match8registry11FixDemoInfo19getDemoSceneInfoAdrEi", sizeof(scene_guard));
  const unsigned char *classifier = referee_presentation_code(module,
      "_ZN5match8registry11FixDemoInfo26chkIsOffsideGoalStartSceneEj", sizeof(classifier_guard));
  const unsigned char *flow = referee_presentation_code(module,
      "_ZN5match4Flow8ExecDemoENS_8FlowTaskEbPKN5cobra4game7ContextEPNS_8registry11FixDemoInfoE", 0x10cu);
  const unsigned char *sound = referee_presentation_code(module,
      "_ZN5sound3app11ai_selector26CheckDemoTypeFoulJudgementERKNS1_18CFunctionInputDataE", 0x40u);
  const uint32_t demo_ptr = 0xf941b119, fixed_ptr[] = {0xf9400108,0xf9420108};
  const uint32_t current_scene = 0xb9400c00;
  referee_presentation_layout_ok = id && exec && scene && classifier && flow && sound &&
      !memcmp(id,id_guard,sizeof(id_guard)) && !memcmp(exec,exec_guard,sizeof(exec_guard)) &&
      !memcmp(scene,scene_guard,sizeof(scene_guard)) &&
      !memcmp(classifier,classifier_guard,sizeof(classifier_guard)) &&
      !memcmp(flow+0x108u,&demo_ptr,sizeof(demo_ptr)) &&
      !memcmp(sound+0x0cu,fixed_ptr,sizeof(fixed_ptr)) &&
      !memcmp(sound+0x3cu,&current_scene,sizeof(current_scene));
  scene_runtime_note("referee presentation", referee_presentation_layout_ok
      ? "v61 offside fixed-demo layout admitted" : "offside layout unavailable; recorded replay only");
}

static int referee_offside_presentation_active(void) {
  return referee_presentation_layout_ok && match_global_registry_get_instance &&
      referee_offside_presentation(match_global_registry_get_instance());
}

static int referee_probe_scene_active(void) {
#if PES_MINI_SOCCER_EXPERIMENT
  if (mini_soccer_active()) return 0;
#endif
  const uint32_t phase=match_result_current_phase();
  if (phase>7u || phase==MATCH_PHASE_HALFTIME || phase==MATCH_PHASE_EX_TIME ||
      phase==MATCH_PHASE_EX_INTERVAL) return 0;
  // Only ReplayMode owns recorded playback. Generic demo/skip owners also
  // cover ordinary throw-ins, fouls and set pieces: hiding for those owners
  // made the referee disappear at every stoppage. Keep its live actor there.
  // Replay takes priority over stale pause/cursor flags during its handoff.
  if (referee_recorded_replay_active() || referee_offside_presentation_active()) return 4;
  if (pes_controller_pause_skin_active() || pes_controller_pause_transition() ||
      pes_controller_match_result_skin() || pes_controller_match_result_transition()) return 1;
  const int cursor=pes_controller_virtual_cursor_context();
  if (cursor!=PES_VIRTUAL_CURSOR_NONE && cursor!=PES_VIRTUAL_CURSOR_SET_PIECE_TAKER) return 1;
  return 2;
}
static int referee_probe_restart_active(void) {
  switch (pes_controller_setplay_context()) {
    case PES_SETPLAY_THROW_IN: return 2;
    case PES_SETPLAY_GOAL_KICK: return 3;
    case PES_SETPLAY_CORNER: return 4;
    case PES_SETPLAY_FREE_KICK: return 5;
    case PES_SETPLAY_PENALTY: return 6;
    default: return 0;
  }
}
#include "referee_probe.inc"
/* Reuse the already active native name camera; never retain its model/Info.
 * A wide margin keeps arms and rapid pans clear of the culling boundary. */
static void referee_probe_project(void *model) {
  if(!referee_probe_enabled)return;
  const uint64_t now=armGetSystemTick();
  const uint64_t tick=__atomic_load_n(&referee_world_tick,__ATOMIC_ACQUIRE);
  if(!model || !tick || now<tick || referee_elapsed_ns(tick,now)>100000000ull ||
      !pes_controller_match_hud_inplay() || !match_model_project_pos_3d_to_screen ||
      !match_projection_display_width || !match_projection_display_height) {
    __atomic_store_n(&referee_screen_sample,0,__ATOMIC_RELEASE);return;
  }
  const uint64_t point=__atomic_load_n(&referee_world_point,__ATOMIC_RELAXED);
  const Match2DVector3 torso={(int32_t)(uint32_t)point*.001f,1.1f,(int32_t)(uint32_t)(point>>32)*.001f};
  float x=NAN,y=NAN;
  match_model_project_pos_3d_to_screen(model,torso,&x,&y);
  const float width=match_projection_display_width(),height=match_projection_display_height();
  if(!isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) || width<=0 || height<=0) {
    __atomic_store_n(&referee_screen_sample,0,__ATOMIC_RELEASE);return;
  }
  const int outside=x<-.20f*width || x>1.20f*width || y<-.20f*height || y>1.20f*height;
  __atomic_store_n(&referee_screen_sample,(now<<1)|(uint64_t)outside,__ATOMIC_RELEASE);
}
/* Bounded v73 rain field; native surface physics remains active. */
#include "weather_scene.inc"
#include "scoreboard_runtime.inc"
#include "match_banner_runtime.inc"

static int match_gauge_project_to_overlay(float *x, float *y,
                                          float projection_w,
                                          float projection_h) {
  if (!isfinite(projection_w) || !isfinite(projection_h) ||
      projection_w <= 0.0f || projection_h <= 0.0f)
    return 0;
  *x *= (float)screen_width / projection_w;
  *y *= (float)screen_height / projection_h;
  return isfinite(*x) && isfinite(*y);
}

static uint32_t pes_match_cursor_name_get_position(
    void *model, uint32_t index, Match2DVector3 *position) {
  const uint32_t result = match_cursor_name_get_position_original
                              ? match_cursor_name_get_position_original(
                                    model, index, position)
                              : 0;

  // Both models hold the same Utility::Info at +0x18. Refresh from the live
  // name renderer, not the intentionally disabled stamina draw predicate.
  // NPC slots 2/3 also refresh their side when its controller name is absent.
  if (index < 4u)
    match_stamina_publish_from_model(model, index & 1u);
  if(index==0u)referee_probe_project(result ? model : NULL);

  // Reuse ModelCursorName's own world-space target so the custom stamina line
  // remains visually attached to the native nameplate instead of becoming a
  // second fixed HUD. This publication is independent from the controller
  // power-gauge lab below and is consumed only while live play is confirmed.
  if (index < 2u) {
    int anchor_valid = 0;
    if (result && position && match_model_project_pos_3d_to_screen &&
        match_projection_display_width && match_projection_display_height) {
      float anchor_x = 0.0f;
      float anchor_y = 0.0f;
      match_model_project_pos_3d_to_screen(model, *position,
                                           &anchor_x, &anchor_y);
      const float projection_w = match_projection_display_width();
      const float projection_h = match_projection_display_height();
      anchor_valid = match_gauge_project_to_overlay(
          &anchor_x, &anchor_y, projection_w, projection_h) &&
          fabsf(anchor_x) < 100000.0f && fabsf(anchor_y) < 100000.0f;
      if (anchor_valid) {
        __atomic_store_n(&match_stamina_anchor_x_milli[index],
                         (int32_t)(anchor_x * 1000.0f), __ATOMIC_RELEASE);
        __atomic_store_n(&match_stamina_anchor_y_milli[index],
                         (int32_t)(anchor_y * 1000.0f), __ATOMIC_RELEASE);
        __atomic_store_n(&match_stamina_anchor_seen_tick[index],
                         armGetSystemTick(), __ATOMIC_RELEASE);
      }
    }
    if (!anchor_valid)
      __atomic_store_n(&match_stamina_anchor_seen_tick[index], 0,
                       __ATOMIC_RELEASE);
  }

  // ModelCursorName owns four draw models: indices 0/1 are the always-visible
  // HOME/AWAY controlled-player names, while 2/3 are NPC name layers. Unlike
  // ModelStaminaGauge this source is live even when stamina display is disabled.
  // Its returned position, however, is the name target above the player's
  // head. Resolve PlayerMove::trans (+0x55c, confirmed by InplayCamera and
  // SnapShot call sites) so the custom gauge is anchored at the model's feet.
  if (!result || !position || index > 1u ||
      !pes_controller_native_pad_lab_active() ||
      !match_model_project_pos_3d_to_screen ||
      !match_global_registry_get_instance ||
      !match_global_registry_get_player_move)
    return result;

  const uint32_t active_mask = __atomic_load_n(
      &native_lab_gauge_active_mask, __ATOMIC_ACQUIRE);
  const uint32_t charging_mask = __atomic_load_n(
      &native_lab_gauge_charging_mask, __ATOMIC_ACQUIRE);
  const void *registry = match_global_registry_get_instance();
  if (!registry)
    return result;

  // CursorName indices describe HOME/AWAY, not controller ports. Resolve each
  // active pad by its latched action PlayerNo so Exhibition-away and P2 never
  // inherit index 0's home goalkeeper anchor.
  for (uint32_t pad = 0; pad < 2; ++pad) {
    const uint32_t pad_bit = 1u << pad;
    if (!(active_mask & pad_bit))
      continue;
    const uint32_t action_player_no = __atomic_load_n(
        &native_lab_gauge_player_no_by_pad[pad], __ATOMIC_ACQUIRE);
    if (action_player_no > 21u ||
        (action_player_no >= 11u ? 1u : 0u) != index)
      continue;

    const void *player_move = match_global_registry_get_player_move(
        registry, action_player_no);
    if (!player_move) {
      __atomic_store_n(&native_lab_gauge_anchor_ttl[pad], 0,
                       __ATOMIC_RELEASE);
      continue;
    }

    Match2DVector3 foot_position;
    memcpy(&foot_position, (const char *)player_move + 0x55c,
           sizeof(foot_position));
    float screen_x = 0.0f;
    float screen_y = 0.0f;
    match_model_project_pos_3d_to_screen(model, foot_position,
                                         &screen_x, &screen_y);
    // ProjectPos3DToScreen uses basic::Status display units, not cfg pixels.
    // Convert both axes independently into the overlay's logical coordinate
    // space; the overlay then maps that space onto the actual GL viewport.
    const float projection_w = match_projection_display_width();
    const float projection_h = match_projection_display_height();
    if (!match_gauge_project_to_overlay(&screen_x, &screen_y,
                                        projection_w, projection_h)) {
      __atomic_store_n(&native_lab_gauge_anchor_ttl[pad], 0, __ATOMIC_RELEASE);
      continue;
    }
    if (isfinite(screen_x) && isfinite(screen_y) &&
        fabsf(screen_x) < 100000.0f && fabsf(screen_y) < 100000.0f) {
      __atomic_store_n(&native_lab_gauge_anchor_x_milli[pad],
                       (int32_t)(screen_x * 1000.0f), __ATOMIC_RELEASE);
      __atomic_store_n(&native_lab_gauge_anchor_y_milli[pad],
                       (int32_t)(screen_y * 1000.0f), __ATOMIC_RELEASE);
      __atomic_store_n(&native_lab_gauge_anchor_ttl[pad], 12u,
                       __ATOMIC_RELEASE);
    } else {
      __atomic_store_n(&native_lab_gauge_anchor_ttl[pad], 0,
                       __ATOMIC_RELEASE);
    }

    // Releasing a button only freezes the visible power. Completion is real
    // displacement of BallInfo followed by separation from the action
    // player's foot, so the bar survives the remaining kick animation.
    if (!(charging_mask & pad_bit) && match_ball_info_get_trans) {
      const void *ball_info = NULL;
      // GlobalRegistry::OpenRead stores its live BallInfo read pointer at +0x90.
      memcpy(&ball_info, (const char *)registry + 0x90, sizeof(ball_info));
      const float *ball =
          ball_info ? match_ball_info_get_trans(ball_info) : NULL;
      if (ball && isfinite(ball[0]) && isfinite(ball[1]) &&
          isfinite(ball[2]))
        native_lab_gauge_observe_released_ball(
            pad, ball[0], ball[1], ball[2], foot_position.x,
            foot_position.y, foot_position.z);
    }
  }
  return result;
}

static void native_pad_lab_enable_exhibition(void) {
  // Reuse the exact native-pad state reset used by the two-player lab. The
  // Exhibition bridge owns only P1, so P2 remains disconnected from gameplay
  // while the action/set-piece implementation stays identical.
  native_pad_lab_reset();
  __atomic_store_n(&native_gamepad_lab_active, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_autostart, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&native_gamepad_lab_two_player, 0, __ATOMIC_RELEASE);
  debugPrintf("native pad: Exhibition gameplay bridge armed (P1)\n");
}

void install_ue4_hooks(so_module *module) {
  exhibition_selection_groups_init();
  /* Begin once, before any boot status is published. The stadium installer
   * must not later truncate package validation or first-launch evidence. */
  scene_runtime_begin();
  /* Validate the package before opting into any presentation hooks. This is
   * the same full-loose check as the binder setup, moved ahead of optional
   * probes so they cannot occupy the trophy canary's audited PLT entries. */
  char loose_error[256];
  const int loose_enabled = pes_loose_cpk_init(
#if PES_PLAYER_MIGRATION_CANARY
      (const char *)exhibition_player_migration_build_id,
#else
      NULL,
#endif
      PES_LOOSE_CPK_FULL, loose_error, sizeof(loose_error));
  fixdemo_trophy_config_bootstrap(loose_enabled,
                                  loose_enabled < 0 ? loose_error : NULL);
  if (loose_enabled < 0) fatal_error("%s", loose_error);
  if (PESNX_ENTRANCE_CANARY_ENABLED)
    install_fixdemo_scene_trace(module);
  else
    install_native_prematch_reveal(module);
#ifdef NEAR_CAMERA_TRACE
  install_realface_load_probe(module);
#endif
  install_friend_press_prototype(module);
  native_skill_controls_install(module);
  install_com_defence(module);
  install_native_pad_lab(module);
  install_stadium_canary(module);
  install_native_weather(module);
  const int mini_presentation_ready = mini_soccer_presentation_install(module);
#if PES_MINI_SOCCER_EXPERIMENT
  mini_soccer_set_capability(MINI_SOCCER_CAP_PRESENTATION, mini_presentation_ready);
  mini_soccer_players_install(module);
  if (stadium_canary_installed)
    mini_soccer_pitch_install(module);
  else
    scene_runtime_note("mini soccer geometry", "Stadium load adapter unavailable; experiment disabled");
  mini_soccer_intro_install(module);
  mini_soccer_arena_install();
  mini_soccer_setpieces_install(module);
  mini_soccer_fence_install(module);
#else
  (void)mini_presentation_ready;
#endif
  install_referee_probe(module);
  install_model_quality_policy(module);
  install_weather_scene(module);
  scene_runtime_note("weather surface", "v77 independent Cloudy drift; fixed world-space rain/snow and thin Winter haze retained");
  install_scoreboard_runtime(module);
  install_match_banner_runtime(module);

  // Keep native Day/Night board choice. Only the player-shadow quality decision
  // uses the simple low-quality board while dynamic player casting is filtered separately.
  // RenderManager's real time, lighting, quality, player LOD, ball and pitch
  // remain native. w20 after GetQuality is used solely for shadow visibility.
  // Native spawning, weak-object lifetime, transform and visibility are kept.
  const uintptr_t player_tick = so_find_addr(module, "_ZN13UEPlayerModel4TickEv");
  patch_checked_u32(player_tick + 0x1e4, 0x2a0003f4, 0x52800034,
                    "player contact shadow: native low-quality board visibility");

  // Keep native roof casting. Exclude the audited skeletal proxy class only
  // from Day directional shadow gathering, leaving its receiving unchanged.
  // Use virtual creation/destruction for lifetime-safe identity registration.
  stadium_console_manager = (void *)so_find_addr_rx(module, "_ZN15IConsoleManager9SingletonE");
  stadium_find_cvar = (void *)so_find_addr_rx(module, "_ZNK15FConsoleManager19FindConsoleVariableEPKDs");
  stadium_cvar_int = (void *)so_find_addr_rx(module, "_ZNK16FConsoleVariableIiE6GetIntEv");
  stadium_cvar_flags = (void *)so_find_addr_rx(module, "_ZNK20FConsoleVariableBase8GetFlagsEv");
  stadium_cvar_set = (void *)so_find_addr_rx(module, "_ZN16FConsoleVariableIiE3SetEPKDs21EConsoleVariableFlags");
  stadium_int_cvar_vtable = so_find_addr_rx(module, "_ZTV16FConsoleVariableIiE") + 16;
  const char *mesh_create_symbol = "_ZN20UStaticMeshComponent16CreateSceneProxyEv";
  const uintptr_t mesh_create_runtime = so_find_addr_rx(module, mesh_create_symbol);
  const uintptr_t mesh_create_backing = so_find_addr(module, mesh_create_symbol);
  static const uint32_t mesh_create_words[4] = {
    0xa9be4ff4, 0xa9017bfd, 0x910043fd, 0xf942d809,
  };
  if (memcmp((void *)mesh_create_backing, mesh_create_words, sizeof(mesh_create_words)))
    fatal_error("Unexpected StaticMesh CreateSceneProxy / mesh offset");
  const uintptr_t mesh_destroy_runtime = so_find_addr_rx(module, "_ZN21FStaticMeshSceneProxyD1Ev");
  const uintptr_t mesh_delete_runtime = so_find_addr_rx(module, "_ZN21FStaticMeshSceneProxyD0Ev");
  uintptr_t *mesh_create_slot = find_vtable_method_slot(
      module, "_ZTV20UStaticMeshComponent", mesh_create_runtime, 312);
  uintptr_t *mesh_destroy_slot = find_vtable_method_slot(
      module, "_ZTV21FStaticMeshSceneProxy", mesh_destroy_runtime, 52);
  uintptr_t *mesh_delete_slot = find_vtable_method_slot(
      module, "_ZTV21FStaticMeshSceneProxy", mesh_delete_runtime, 52);
  if (!mesh_create_slot || !mesh_destroy_slot || !mesh_delete_slot)
    fatal_error("Stadium roof proxy lifecycle vtable slot not found");
  stadium_mesh_path = (void *)so_find_addr_rx(module,
      "_ZNK18UObjectBaseUtility11GetPathNameEPK7UObjectR7FString");
  stadium_string_free = (void *)so_find_addr_rx(module, "_ZN7FMemory4FreeEPv");
  stadium_roof_proxy_vtable = so_find_addr_rx(module, "_ZTV21FStaticMeshSceneProxy") + 16;
  const uintptr_t player_proxy = so_find_addr_rx(module, "_ZTV23FSkeletalMeshSceneProxy");
  if (!player_proxy) fatal_error("Native skeletal shadow proxy class not found");
  stadium_player_proxy_vtable = player_proxy + 16;
  stadium_mesh_create_original = (void *)mesh_create_runtime;
  stadium_mesh_destroy_original = (void *)mesh_destroy_runtime;
  stadium_mesh_delete_original = (void *)mesh_delete_runtime;
  *mesh_create_slot = (uintptr_t)&pes_stadium_mesh_create;
  *mesh_destroy_slot = (uintptr_t)&pes_stadium_mesh_destroy;
  *mesh_delete_slot = (uintptr_t)&pes_stadium_mesh_delete;

  const char *shadow_filter_symbol =
      "_ZN29FGatherShadowPrimitivesPacket25FilterPrimitiveForShadowsERK16FBoxSphereBounds22FPrimitiveFlagsCompactP19FPrimitiveSceneInfoP20FPrimitiveSceneProxy";
  const uintptr_t shadow_filter = so_find_addr(module, shadow_filter_symbol);
  static const uint32_t shadow_filter_words[4] = {
    0xd101c3ff, 0xa9016ffc, 0xa90267fa, 0xa9035ff8,
  };
  if (memcmp((void *)shadow_filter, shadow_filter_words, sizeof(shadow_filter_words)))
    fatal_error("Unexpected stadium shadow filter entry");
  stadium_shadow_filter_resume = so_find_addr_rx(module, shadow_filter_symbol) + 16;
  hook_arm64(shadow_filter, (uintptr_t)&pes_stadium_shadow_filter);
  debugPrintf("roof-caster-v4: installed native roof / Day skeletal caster filter\n");
  // The offline bundle already seeds the profile, club, coach, and squad.
  // Retain ModeEntry's command handshake (states 0..2), then send its completed
  // state 5 directly to the normal "proceed" exit. This removes the obsolete
  // season/profile and onboarding screens from start-up without bypassing the
  // login response that populates ParameterMyClub.
  const char *mode_entry_symbol =
      "_ZN4menu19MyClubFlowModeEntry4MainEv";
  const uintptr_t mode_entry_main =
      so_find_addr(module, mode_entry_symbol);
  patch_checked_u32(mode_entry_main + 0x23c,
                    0xf9411a68, // ldr x8, [x19, #560]
                    0x52800268, // mov w8, #19 (proceed)
                    "MyClub ModeEntry direct-menu state");
  patch_checked_u32(mode_entry_main + 0x240,
                    0xf9411669, // ldr x9, [x19, #552]
                    0x14000067, // b state store/return
                    "MyClub ModeEntry direct-menu branch");
  debugPrintf("UE4 patch: completed MyClub ModeEntry goes directly to menu "
              "backing=%p\n",
              (void *)(mode_entry_main + 0x23c));

  // UE4's mobile quality path can return a 5-FPS effective max tick rate on
  // Horizon. Rendering itself is fast, but
  // UpdateTimeAndHandleMaxTickRate then sleeps about 180 ms every gameplay
  // frame. The assembly hook clamps only the final positive effective rate
  // below 30; zero/unlimited and normal 30/60-FPS settings remain untouched.
  const char *tickrate_symbol =
      "_ZN7UEngine30UpdateTimeAndHandleMaxTickRateEv";
  const uintptr_t tickrate_backing = so_find_addr(module, tickrate_symbol);
  const uintptr_t tickrate_runtime = so_find_addr_rx(module, tickrate_symbol);
  const uintptr_t tickrate_site = tickrate_backing + 0x2bc;
  static const uint32_t expected_tickrate_words[4] = {
      0x395e0268, // ldrb w8, [x19, #1920]
      0x36300048, // tbz w8, #6, +8
      0xbd478660, // ldr s0, [x19, #1924]
      0x1e202008, // fcmp s0, #0.0
  };
  if (memcmp((void *)tickrate_site, expected_tickrate_words,
             sizeof(expected_tickrate_words)) != 0)
    fatal_error("Unexpected UEngine tick-rate limiter bytes at %p",
                (void *)tickrate_site);
  ue4_tickrate_resume = tickrate_runtime + 0x2cc;
  hook_arm64(tickrate_site, (uintptr_t)&ue4_tickrate_clamp_hook);
  debugPrintf("UE4 hook: fixed tick-rate clamp backing=%p runtime=%p "
              "hook=%p resume=%p\n",
              (void *)tickrate_site, (void *)(tickrate_runtime + 0x2bc),
              ue4_tickrate_clamp_hook, (void *)ue4_tickrate_resume);

  // Reuse the first/tutorial match builder as a self-contained offline
  // exhibition bootstrap. The stock routine already copies both selected
  // clubs, coaches, formations and every roster player from CommonWork into
  // tmpdb::Match. Normally it is gated by the one-time tutorial save flag,
  // chooses team 108 vs team 100 through two availability booleans, and sets
  // game mode 0x45 (which enters TutorialLoadFirst). The FactoryMobile hook
  // below routes the eFootball tile to MyClub/TutorialMatch; these narrowly
  // checked patches make that node always build Barcelona (108) vs Madrid
  // Chamartin B (109), emit proceed_tutorial, and let Match/MatchSetup enter
  // the ordinary offline MatchIdle path through generic game mode 5. The
  // stock settings dispatcher does not cover mode 5, so its call is replaced
  // with the self-contained SetMatchSettingsBase initializer below.
  const char *tutorial_match_symbol =
      "_ZN4menu23MyClubFlowTutorialMatch4MainEv";
  const uintptr_t tutorial_main =
      so_find_addr(module, tutorial_match_symbol);
  const uintptr_t tutorial_main_runtime =
      so_find_addr_rx(module, tutorial_match_symbol);
  exhibition_flow_listener_instance =
      (void *)so_find_addr_rx(module,
                             "_ZN4flow12FlowListener11s_pInstanceE");
  exhibition_flow_direct_set =
      (void *)so_find_addr_rx(module,
                             "_ZN4flow14FlowTransition9DirectSetEPKc");

  /* Read-only admission ABI: native step and transition vector, plus the
   * fade-completion queue clear that makes SetupWindow alone insufficient. */
  const uintptr_t local_transition_main = so_find_addr(
      module, "_ZN4flow14FlowTransition4MainEv");
  static const uint32_t expected_local_transition_step = 0xb9400808;
  static const uint32_t expected_local_transition_queue[4] = {
      0xa9445a68, 0xeb16011f, 0x540041e0, 0xd10222d5,
  };
  static const uint32_t expected_local_transition_clear = 0xf9002679;
  local_rematch_transition_abi_ok =
      local_transition_main &&
      memcmp((void *)(local_transition_main + 0x24),
             &expected_local_transition_step, sizeof(uint32_t)) == 0 &&
      memcmp((void *)(local_transition_main + 0x58),
             expected_local_transition_queue,
             sizeof(expected_local_transition_queue)) == 0 &&
      memcmp((void *)(local_transition_main + 0xa68),
             &expected_local_transition_clear, sizeof(uint32_t)) == 0;
  if (!local_rematch_transition_abi_ok)
    scene_runtime_note("local rematch","automatic result actions disabled: native transition ABI differs");

  static const uint32_t expected_tutorial_main_entry[4] = {
      0xd101c3ff, // sub sp, sp, #0x70
      0xa9045bf7, // stp x23, x22, [sp, #64]
      0xa90553f5, // stp x21, x20, [sp, #80]
      0xa9067bf3, // stp x19, x30, [sp, #96]
  };
  if (memcmp((void *)tutorial_main, expected_tutorial_main_entry,
             sizeof(expected_tutorial_main_entry)) != 0)
    fatal_error("Unexpected MyClubFlowTutorialMatch::Main entry at %p",
                (void *)tutorial_main);

  patch_checked_u32(tutorial_main + 0x6c,
                    0x1a9f1128, // csel w8, w9, wzr, ne
                    0x2a0903e8, // mov w8, w9 (team 108 << 14)
                    "TutorialMatch home-team");
  patch_checked_u32(tutorial_main + 0x94,
                    0x7100011f, // cmp w8, #0
                    0x11409288, // add w8, w20, #0x24, lsl #12
                    "TutorialMatch away-team constant");
  patch_checked_u32(tutorial_main + 0x98,
                    0x1a9f1288, // csel w8, w20, wzr, ne
                    0xd503201f, // nop; w8 is team 109 << 14
                    "TutorialMatch away-team gate");
  patch_checked_u32(tutorial_main + 0x25c,
                    0x528008a1, // mov w1, #0x45 (first tutorial)
                    0x528000a1, // mov w1, #5 (generic offline match)
                    "TutorialMatch game mode");
  patch_checked_u32(tutorial_main + 0x264,
                    0x973d8635, // bl UtilityMatchSettings::SetMatchSettings
                    0x9406b872, // bl SetMatchSettingsBase
                    "TutorialMatch base settings");
  exhibition_tutorial_main_resume = tutorial_main_runtime + 0x10;
  hook_arm64(tutorial_main,
             (uintptr_t)&pes_exhibition_tutorial_main_hook);
  debugPrintf("UE4 patch: TutorialMatch exhibition bootstrap backing=%p "
              "runtime=%p hook=%p resume=%p teams=108v109 mode=5 scoped=1 "
              "listener=%p DirectSet=%p\n",
              (void *)tutorial_main, (void *)tutorial_main_runtime,
              pes_exhibition_tutorial_main_hook,
              (void *)exhibition_tutorial_main_resume,
              exhibition_flow_listener_instance, exhibition_flow_direct_set);

  // Seed the custom Exhibition roster after MyClubFlowMatchMenu's constructor
  // has created its matchPlan singleton, but before Main state 0 loads it into
  // the visible Team Strategy editor.
  const char *strategy_main_symbol =
      "_ZN4menu19MyClubFlowMatchMenu4MainEv";
  const uintptr_t strategy_main =
      so_find_addr(module, strategy_main_symbol);
  const uintptr_t strategy_main_runtime =
      so_find_addr_rx(module, strategy_main_symbol);
  static const uint32_t expected_strategy_main_entry[4] = {
      0xd10103ff, // sub sp, sp, #0x40
      0xa9037bf3, // stp x19, x30, [sp, #48]
      0x3948a001, // ldrb w1, [x0, #552]
      0xf90013f4, // str x20, [sp, #32]
  };
  if (memcmp((void *)strategy_main, expected_strategy_main_entry,
             sizeof(expected_strategy_main_entry)) != 0)
    fatal_error("Unexpected MyClubFlowMatchMenu::Main entry at %p",
                (void *)strategy_main);
  exhibition_matchplan_get_instance =
      (void *)so_find_addr_rx(module,
                              "_ZN9matchPlan4Data11GetInstanceEv");
  exhibition_matchplan_create_instance =
      (void *)so_find_addr_rx(module,
                              "_ZN9matchPlan4Data14CreateInstanceEv");
  exhibition_matchplan_setup_team =
      (void *)so_find_addr_rx(module,
          "_ZN9matchPlan4Data17SetupDataByTeamIdEN6common6TeamIdE8HomeAway");
  exhibition_matchplan_setup_tmpdb =
      (void *)so_find_addr_rx(module,
          "_ZN9matchPlan4Data23SetupDataFromTmpdbMatchEv");
  exhibition_matchplan_common_init = (void *)so_find_addr_rx(module,
      "_ZN9matchPlan14CommonDataInfo4InitEv");
  exhibition_matchplan_additional_construct = (void *)so_find_addr_rx(module,
      "_ZN9matchPlan18AdditionalDataInfoC2Ev");
  exhibition_squad_edit_begin_mode = (void *)so_find_addr_rx(module,
      "_ZN10onlinemode22UtilityMyClubSquadEdit12SetSquadModeEN5tmpdb9SquadEdit10SQUAD_MODEE8HomeAway");
  exhibition_matchplan_update_tmpdb =
      (void *)so_find_addr_rx(module,
          "_ZN9matchPlan4Data24UpdateTmpdbMatchTeamDataEv");
  exhibition_matchplan_set_pad_port =
      (void *)so_find_addr_rx(module,
          "_ZN9matchPlan4Data10SetPadPortE8HomeAwayj");
  exhibition_matchplan_get_pad_port =
      (void *)so_find_addr_rx(module,
          "_ZN9matchPlan4Data10GetPadPortE8HomeAway");
  exhibition_set_team =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb4util17SetExhibitionTeamEN6common6TeamIdEhb");
  exhibition_check_uniform =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb4util12checkUniformEN6common6TeamIdES2_b");
  exhibition_commonwork_get_team =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb10CommonWork7GetTeamEN6common6TeamIdE");
  exhibition_get_valid_uniform_regulation =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb4util25GetValidUniformRegulationERKN6common6TeamIdE");
  exhibition_uniform_get_index =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb7Uniform15GetUniformIndexEN6common4edit7Uniform10RegulationENS3_4TypeENS3_4KindE");
  exhibition_match_get_uni_id =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb5Match8GetUniIdE8HomeAway");
  exhibition_match_set_uni_id =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb5Match8SetUniIdE8HomeAwayj");
  exhibition_match_get_extra_uniform_list =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb5Match24GetExtraUniformUniIdListERK8HomeAwayRKj");
  exhibition_tmpdb_manager_get_instance =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb7Manager11GetInstanceEv");
  exhibition_tmpdb_match_get_team =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb5Match7GetTeamERK8HomeAway");
  exhibition_tmpdb_match_set_user_id =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb5Match9SetUserIdE8HomeAwayj");
  exhibition_online_parameter_get_instance =
      (void *)so_find_addr_rx(module,
          "_ZN12onlinesystem9Parameter11GetInstanceEv");
  exhibition_parameter_common_get_user_id =
      (void *)so_find_addr_rx(module,
          "_ZN12onlinesystem15ParameterCommon9GetUserIDEv");
  exhibition_get_match_my_side =
      (void *)so_find_addr_rx(module,
          "_ZN10onlinemode13UtilityCommon14GetMatchMySideEv");
  exhibition_commonwork_update_team =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb10CommonWork10UpdateTeamEN6common6TeamIdE");
  exhibition_commonwork_update_coach =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb10CommonWork11UpdateCoachEN6common7CoachIdE");
  exhibition_commonwork_update_player =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb10CommonWork12UpdatePlayerEN6common8PlayerIdE");
  exhibition_common_get_crypt_key = (void *)so_find_addr_rx(
      module, "_ZN6common11GetCryptKeyEv");
  exhibition_get_player_id_by_unique_id =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb4util21GetPlayerIdByUniqueIdERKj");
  exhibition_squad_edit_get_squad_data =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadEdit12GetSquadDataE8HomeAway");
  exhibition_squad_edit_set_my_side =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadEdit9SetMySideERK8HomeAway");
  exhibition_squad_edit_get_my_side =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadEdit9GetMySideEv");
  exhibition_squad_data_get_player_count =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData17GetSquadPlayerNumEv");
  exhibition_squad_data_get_player_by_index =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData14GetSquadPlayerERKj");
  exhibition_squad_edit_update_player =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadEdit23UpdateMemberTmpdbPlayerERKNS_8PlayerIdERKNS_6PlayerENS_11SquadPlayer14PARAMETER_TYPEE");
  exhibition_get_player_overall =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb11utilitycore16GetPlayerOverAllERKNS_6PlayerERK8PositionNS1_13ConditionTypeE");
  exhibition_get_position_overall =
      (void *)so_try_find_addr_rx(module,
          "_ZN5tmpdb4util18GetPositionOverAllERKN6common6TeamIdE13BroadRoleKind");
  exhibition_overall_to_grade =
      (void *)so_try_find_addr_rx(module,
          "_ZN9game_mode18convOverallToGradeEh");
  exhibition_strategy_main_resume = strategy_main_runtime + 0x10;
  hook_arm64(strategy_main,
             (uintptr_t)&pes_exhibition_strategy_main_hook);
  const uintptr_t strategy_created_site = strategy_main + 0x218;
  static const uint32_t expected_strategy_created[4] = {
      0xb40000a1, // cbz x1, state-2 path
      0xaa1303e0, // mov x0, x19
      0x973df93b, // bl sys::TaskUnit::AddUnit
      0x320003e8, // orr w8, wzr, #1
  };
  if (memcmp((void *)strategy_created_site, expected_strategy_created,
             sizeof(expected_strategy_created)) != 0)
    fatal_error("Unexpected MyClubFlowMatchMenu child-create bytes at %p",
                (void *)strategy_created_site);
  exhibition_strategy_created_resume = strategy_main_runtime + 0x16c;
  hook_arm64(strategy_created_site,
             (uintptr_t)&pes_exhibition_strategy_created_hook);

  const char *strategy_update_symbol =
      "_ZN4menu15MyClubSquadEdit23UpdatePostControlWindowEN10menusystem6Window10PAD_STATUSE";
  const uintptr_t demo_card_runtime = so_find_addr_rx(module,
      "_ZN7match2D6Screen13DemoMatchCard8NeedDispEv");
  uintptr_t *demo_card_slot = find_vtable_method_slot(module,
      "_ZTVN7match2D6Screen13DemoMatchCardE", demo_card_runtime, 128);
  if (demo_card_runtime && demo_card_slot) {
    prematch_card_need_disp_original = (void *)demo_card_runtime;
    *demo_card_slot = (uintptr_t)&pes_prematch_card_need_disp;
  }
  debugPrintf("pause-v9: prematch card hook runtime=%p slot=%p\n",
              (void *)demo_card_runtime, demo_card_slot);
  pause_node_get_position = (void *)so_find_addr_rx(module,
      "_ZNK10menusystem4Node11GetPositionERNS_3PosIfEE");
  pause_node_set_position = (void *)so_find_addr_rx(module,
      "_ZN10menusystem4Node11SetPositionERKNS_3PosIfEE");
  pause_duplicate_by_name = (void *)so_find_addr_rx(module,
      "_ZN10menusystem14NodeRectHolder18GetDuplicateByNameEPKc");
  const uintptr_t header_init = so_find_addr_rx(module,
      "_ZN4menu23MatchTouchIconMenuScore10InitMobileEv");
  uintptr_t *header_slot = find_vtable_method_slot(module,
      "_ZTVN4menu23MatchTouchIconMenuScoreE", header_init, 128);
  if (0 && header_init && header_slot) {
    pause_header_init_original = (void *)header_init;
    *header_slot = (uintptr_t)&pes_pause_header_init;
  }
  const uintptr_t guide_update = so_find_addr_rx(module,
      "_ZN10menusystem12GuiBarWindow23UpdatePostControlWindowENS_6Window10PAD_STATUSE");
  uintptr_t *guide_slot = find_vtable_method_slot(module,
      "_ZTVN10menusystem12GuiBarWindowE", guide_update, 128);
  if (guide_update && guide_slot) {
    pause_guide_update_original = (void *)guide_update;
    *guide_slot = (uintptr_t)&pes_pause_guide_update;
  }
  debugPrintf("pause-v10: layout hook header=%p guide=%p\n", header_slot, guide_slot);
  const char *strategy_footer_symbol =
      "_ZN4menu15MyClubSquadEdit19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE";
  const char *strategy_vtable_symbol = "_ZTVN4menu15MyClubSquadEditE";
  const uintptr_t strategy_update_runtime =
      so_find_addr_rx(module, strategy_update_symbol);
  const uintptr_t strategy_footer_runtime =
      so_find_addr_rx(module, strategy_footer_symbol);
  const uintptr_t strategy_vtable =
      so_find_addr(module, strategy_vtable_symbol);
  uintptr_t *strategy_update_slot = find_vtable_method_slot(
      module, strategy_vtable_symbol, strategy_update_runtime, 128);
  uintptr_t *strategy_footer_slot = find_vtable_method_slot(
      module, strategy_vtable_symbol, strategy_footer_runtime, 128);
  if (!strategy_update_slot || !strategy_footer_slot) {
    debugPrintf("UE4 hook: MyClubSquadEdit vtable slot not found; "
                "native Game Plan retained (update=%p footer=%p)\n",
                (void *)strategy_update_runtime,
                (void *)strategy_footer_runtime);
  } else {
    exhibition_strategy_update_original = (void *)strategy_update_runtime;
    exhibition_strategy_footer_original = (void *)strategy_footer_runtime;
    *strategy_update_slot = (uintptr_t)&pes_exhibition_strategy_update;
    *strategy_footer_slot = (uintptr_t)&pes_exhibition_strategy_footer;
  }
  debugPrintf("UE4 hook: Exhibition Strategy seed backing=%p runtime=%p "
               "hook=%p resume=%p childSite=%p childHook=%p childResume=%p "
               "get=%p create=%p setupTeam=%p setupTmpdb=%p setTeam=%p "
               "update=%p "
               "setPad=%p getPad=%p "
               "vtable=%p post=%p footer=%p\n",
               (void *)strategy_main, (void *)strategy_main_runtime,
               pes_exhibition_strategy_main_hook,
               (void *)exhibition_strategy_main_resume,
              (void *)strategy_created_site,
              pes_exhibition_strategy_created_hook,
              (void *)exhibition_strategy_created_resume,
              exhibition_matchplan_get_instance,
               exhibition_matchplan_create_instance,
               exhibition_matchplan_setup_team,
               exhibition_matchplan_setup_tmpdb,
               exhibition_set_team,
               exhibition_matchplan_update_tmpdb,
               exhibition_matchplan_set_pad_port,
               exhibition_matchplan_get_pad_port,
               (void *)strategy_vtable,
               pes_exhibition_strategy_update,
               pes_exhibition_strategy_footer);
  debugPrintf("UE4 hook: Exhibition master roster manager=%p updateTeam=%p "
              "updatePlayer=%p getPlayerId=%p getMatchTeam=%p "
              "setUser=%p getOnlineParam=%p getUser=%p getSide=%p "
              "positionOVR=%p grade=%p\n",
              exhibition_tmpdb_manager_get_instance,
              exhibition_commonwork_update_team,
              exhibition_commonwork_update_player,
              exhibition_get_player_id_by_unique_id,
              exhibition_tmpdb_match_get_team,
              exhibition_tmpdb_match_set_user_id,
              exhibition_online_parameter_get_instance,
              exhibition_parameter_common_get_user_id,
              exhibition_get_match_my_side,
              exhibition_get_position_overall,
              exhibition_overall_to_grade);
  debugPrintf("UE4 hook: Exhibition uniforms check=%p getUni=%p\n",
              exhibition_check_uniform, exhibition_match_get_uni_id);

  // Turn the stock Training Team Select window into the Exhibition matchup
  // screen. Both rows launch the normal master-club browser; only wrapper
  // roster entries survive its availability filter. This keeps all touch,
  // controller, badge, name and list rendering inside the game's own UI.
  const char *training_touch_symbol =
      "_ZN4menu29MyClubMatchTrainingTeamSelect13PadEventTouchERKN10menusystem14TouchEventInfoE";
  const char *training_list_symbol =
      "_ZN4menu29MyClubMatchTrainingTeamSelect13SetupListInfoEPN10menusystem8NodePageERKj";
  const char *training_child_symbol =
      "_ZN4menu29MyClubMatchTrainingTeamSelect21ChildPopupEndCallBackERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEEj";
  const char *training_footer_symbol =
      "_ZN4menu29MyClubMatchTrainingTeamSelect19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE";
  const char *filter_teams_symbol =
      "_ZN4menu20MyClubFlowTeamSelect18RemoveUnusableTeamERN5cobra3stl6vectorIN6common6TeamIdENS2_9AllocatorIS5_EEEE";
  const uintptr_t training_touch =
      so_find_addr(module, training_touch_symbol);
  const uintptr_t training_touch_runtime =
      so_find_addr_rx(module, training_touch_symbol);
  const uintptr_t training_list = so_find_addr(module, training_list_symbol);
  const uintptr_t training_list_runtime =
      so_find_addr_rx(module, training_list_symbol);
  const uintptr_t training_child =
      so_find_addr(module, training_child_symbol);
  const uintptr_t training_child_runtime =
      so_find_addr_rx(module, training_child_symbol);
  const uintptr_t training_footer =
      so_find_addr(module, training_footer_symbol);
  const uintptr_t training_footer_runtime =
      so_find_addr_rx(module, training_footer_symbol);
  const uintptr_t filter_teams = so_find_addr(module, filter_teams_symbol);
  const uintptr_t filter_teams_runtime =
      so_find_addr_rx(module, filter_teams_symbol);
  static const uint32_t expected_training_touch[4] = {
      0xd10103ff, 0xa9037bf3, 0xb9400428, 0xf90013f4,
  };
  static const uint32_t expected_training_list[4] = {
      0xa9bc63fc, 0xa9015bf7, 0xa90253f5, 0xa9037bf3,
  };
  static const uint32_t expected_training_child[4] = {
      0xf81e0ff4, 0xa9017bf3, 0x39400028, 0xf9400429,
  };
  static const uint32_t expected_training_footer[4] = {
      0xd10203ff, 0x71000c3f, 0xa9036bfb, 0xa90463f9,
  };
  static const uint32_t expected_filter_teams[4] = {
      0xd101c3ff, 0xa9016ffc, 0xa90267fa, 0xa9035ff8,
  };
  if (memcmp((void *)training_touch, expected_training_touch,
             sizeof(expected_training_touch)) != 0 ||
      memcmp((void *)training_list, expected_training_list,
             sizeof(expected_training_list)) != 0 ||
      memcmp((void *)training_child, expected_training_child,
             sizeof(expected_training_child)) != 0 ||
      memcmp((void *)training_footer, expected_training_footer,
             sizeof(expected_training_footer)) != 0 ||
      memcmp((void *)filter_teams, expected_filter_teams,
             sizeof(expected_filter_teams)) != 0)
    fatal_error("Unexpected Exhibition team-select function bytes");
  patch_checked_u32(training_touch + 0x2c,
                    0x34000448, // cbz row, stock user-team flow
                    0xd503201f, // nop; both rows open master-club picker
                    "Exhibition HOME team picker");
  patch_checked_u32(training_list + 0x58,
                    0x34000688, // cbz row, stock myClub squad formatter
                    0xd503201f, // nop; both rows use master-team formatter
                    "Exhibition HOME team summary");
  exhibition_set_test_match_team_id =
      (void *)so_find_addr_rx(module,
          "_ZN10onlinemode9DebugMode18SetTestMatchTeamIdEj");
  exhibition_training_touch_resume = training_touch_runtime + 0x10;
  exhibition_training_list_resume = training_list_runtime + 0x10;
  exhibition_training_child_resume = training_child_runtime + 0x10;
  exhibition_training_footer_resume = training_footer_runtime + 0x10;
  exhibition_filter_teams_resume = filter_teams_runtime + 0x10;
  hook_arm64(training_touch,
             (uintptr_t)&pes_exhibition_training_touch_hook);
  hook_arm64(training_list,
             (uintptr_t)&pes_exhibition_training_list_hook);
  hook_arm64(training_child,
             (uintptr_t)&pes_exhibition_training_child_hook);
  hook_arm64(training_footer,
             (uintptr_t)&pes_exhibition_training_footer_hook);
  hook_arm64(filter_teams,
             (uintptr_t)&pes_exhibition_filter_teams_hook);
  debugPrintf("UE4 hook: Exhibition matchup UI touch=%p list=%p child=%p "
              "footer=%p filter=%p setTeamId=%p valid=%u teams\n",
              (void *)training_touch_runtime,
              (void *)training_list_runtime,
              (void *)training_child_runtime,
              (void *)training_footer_runtime,
              (void *)filter_teams_runtime,
              exhibition_set_test_match_team_id,
              (unsigned int)EXHIBITION_TEAM_CATALOG_COUNT);

  // Convert the stock Match Searching window into the single Exhibition hub.
  // Its native footer already supports four slots; only the Training game mode
  // normally exposes Back/Next. The tail hook enables COM Level/Game Plan
  // after the stock state machine updates, while three class-local vtable
  // entries make the two team panels and popup callbacks interactive.
  const char *search_update_symbol =
      "_ZN4menu20MyClubMatchSearching23UpdatePostControlWindowEN10menusystem6Window10PAD_STATUSE";
  const char *search_footer_symbol =
      "_ZN4menu20MyClubMatchSearching19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE";
  const char *search_child_symbol =
      "_ZN4menu20MyClubMatchSearching21ChildPopupEndCallBackERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEEj";
  const char *base_touch_symbol =
      "_ZN10menusystem12WindowMobile13PadEventTouchERKNS_14TouchEventInfoE";
  const char *search_vtable_symbol =
      "_ZTVN4menu20MyClubMatchSearchingE";
  const uintptr_t search_update = so_find_addr(module, search_update_symbol);
  const uintptr_t search_update_runtime =
      so_find_addr_rx(module, search_update_symbol);
  const uintptr_t search_post_site = search_update + 0x4e0;
  static const uint32_t expected_search_post[4] = {
      0xaa1303e0, 0x973da7ce, 0xa9427bf3, 0xa94153f5,
  };
  if (memcmp((void *)search_post_site, expected_search_post,
             sizeof(expected_search_post)) != 0)
    fatal_error("Unexpected MatchSearching post-control tail at %p",
                (void *)search_post_site);

  const uintptr_t search_footer_runtime =
      so_find_addr_rx(module, search_footer_symbol);
  const uintptr_t search_child_runtime =
      so_find_addr_rx(module, search_child_symbol);
  const uintptr_t base_touch_runtime =
      so_find_addr_rx(module, base_touch_symbol);
  const uintptr_t search_vtable =
      so_find_addr(module, search_vtable_symbol);
  uintptr_t *search_touch_slot =
      (uintptr_t *)(search_vtable + 91 * sizeof(uintptr_t));
  uintptr_t *search_footer_slot =
      (uintptr_t *)(search_vtable + 98 * sizeof(uintptr_t));
  uintptr_t *search_child_slot =
      (uintptr_t *)(search_vtable + 46 * sizeof(uintptr_t));
  if (*search_touch_slot != base_touch_runtime ||
      *search_footer_slot != search_footer_runtime ||
      *search_child_slot != search_child_runtime)
    fatal_error("Unexpected MatchSearching vtable touch=%p footer=%p child=%p",
                (void *)*search_touch_slot, (void *)*search_footer_slot,
                (void *)*search_child_slot);

  exhibition_search_touch_original = (void *)base_touch_runtime;
  exhibition_search_footer_original = (void *)search_footer_runtime;
  exhibition_training_footer_original = (void *)training_footer_runtime;
  *search_touch_slot = (uintptr_t)&pes_exhibition_search_touch;
  *search_footer_slot = (uintptr_t)&pes_exhibition_search_footer;
  *search_child_slot = (uintptr_t)&pes_exhibition_search_child;

  exhibition_search_post_resume = search_update_runtime + 0x4f0;
  exhibition_search_update_disp =
      (void *)so_find_addr_rx(module,
          "_ZN4menu20MyClubMatchSearching18UpdateDispMatchingEv");
  exhibition_search_update_team_info =
      (void *)so_find_addr_rx(module,
          "_ZN4menu20MyClubMatchSearching14UpdateTeamInfoERK8HomeAway");
  exhibition_window_get_window =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem6Window9GetWindowEv");
  exhibition_holder_get_duplicate =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem14NodeRectHolder12GetDuplicateEj");
  exhibition_node_set_visible =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem4Node10SetVisibleEbj");
  match_node_set_alpha = (void *)so_find_addr_rx(
      module, "_ZN10menusystem4Node8SetAlphaEf");
  match_setplay_get_root = (void *)so_find_addr_rx(
      module, "_ZN10menusystem6Window7GetRootEv");
  if (!match_node_set_alpha || !match_setplay_get_root)
    fatal_error("ButtonSetplay visual-only alpha function not found");

  // Vtable dispatch wrapper: no inline trampoline, no altered input state,
  // no camera/render-loop hook and no asset/object pointer retained per match.
  const char *visual_action_symbol = "_ZN7match2D5Model7Manager6ActionEv";
  const char *visual_set_disp_symbol = "_ZN7match2D5Model4Base7SetDispEb";
  const uintptr_t visual_action = so_find_addr(module, visual_action_symbol);
  const uintptr_t visual_set_disp = so_find_addr(module, visual_set_disp_symbol);
  static const uint32_t visual_action_expected[4] = {
      0xa9bf7bf3, 0xb9415808, 0xaa0003f3, 0x71000d1f};
  static const uint32_t visual_set_disp_expected[4] = {
      0xf9400000, 0xb4000060, 0x12000021, 0x16ed7a85};
  if (!visual_action || !visual_set_disp ||
      memcmp((void *)visual_action, visual_action_expected, sizeof(visual_action_expected)) ||
      memcmp((void *)visual_set_disp, visual_set_disp_expected, sizeof(visual_set_disp_expected)))
    fatal_error("Unexpected on-pitch assist model code revision");
  const uintptr_t visual_action_runtime = so_find_addr_rx(module, visual_action_symbol);
  uintptr_t *visual_action_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D5Model7ManagerE", visual_action_runtime, 64);
  if (!visual_action_slot)
    fatal_error("On-pitch assist Model::Manager Action slot not found");
  match_visual_model_action_original = (void *)visual_action_runtime;
  match_visual_model_set_disp = (void *)so_find_addr_rx(module, visual_set_disp_symbol);
  *visual_action_slot = (uintptr_t)&pes_match_visual_model_action;

  // Reuse the engine's own active-cursor world position and camera projection
  // for the custom power gauge. This is the same always-live model that places
  // the stock cursor names, so P1/P2 anchors follow the controlled 3D players
  // through camera movement instead of being guessed from HUD coordinates.
  const char *cursor_position_symbol =
      "_ZN7match2D6Screen15ModelCursorName11GetPositionEjRN4math7Vector3E";
  const char *project_position_symbol =
      "_ZN7match2D6Screen9ModelBase20ProjectPos3DToScreenEN4math7Vector3ERfS4_";
  const char *player_move_symbol =
      "_ZNK5match8registry14GlobalRegistry13GetPlayerMoveE8PlayerNo";
  const uintptr_t cursor_position =
      so_find_addr(module, cursor_position_symbol);
  const uintptr_t cursor_position_runtime =
      so_find_addr_rx(module, cursor_position_symbol);
  const uintptr_t project_position =
      so_find_addr(module, project_position_symbol);
  const uintptr_t player_move = so_find_addr(module, player_move_symbol);
  static const uint32_t cursor_position_expected[4] = {
      0x6db92beb, 0x6d0123e9, 0xa90363f9, 0xa9045bf7};
  static const uint32_t project_position_expected[4] = {
      0xd10383ff, 0x6d0b23e9, 0xa90c53f5, 0xa90d7bf3};
  static const uint32_t player_move_expected[4] = {
      0x52800a08, 0x52865409, 0x9ba80028, 0x8b09000a};
  if (!cursor_position || !cursor_position_runtime || !project_position ||
      !player_move ||
      memcmp((const void *)cursor_position, cursor_position_expected,
             sizeof(cursor_position_expected)) != 0 ||
      memcmp((const void *)project_position, project_position_expected,
             sizeof(project_position_expected)) != 0 ||
      memcmp((const void *)player_move, player_move_expected,
             sizeof(player_move_expected)) != 0)
    fatal_error("Unexpected ModelCursorName projection ABI");
  uintptr_t *cursor_position_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen15ModelCursorNameE",
      cursor_position_runtime, 64);
  if (!cursor_position_slot)
    fatal_error("ModelCursorName GetPosition vtable slot not found");
  match_cursor_name_get_position_original =
      (void *)cursor_position_runtime;
  match_model_project_pos_3d_to_screen =
      (void *)so_find_addr_rx(module, project_position_symbol);
  match_projection_display_width = (void *)so_find_addr_rx(
      module, "_ZN5basic6Status8GetDispWEv");
  match_projection_display_height = (void *)so_find_addr_rx(
      module, "_ZN5basic6Status8GetDispHEv");
  match_utility_info_is_inplay_time = (void *)so_find_addr_rx(
      module, "_ZN7match2D7Utility4Info12IsInplayTimeEv");
  match_hud_uniform_number = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb4util12GetUniformNoERKN6common8PlayerIdERKNS1_6TeamIdE");
  match_hud_get_player_info = (void *)so_find_addr_rx(
      module, "_ZNK5match8registry14GlobalRegistry13GetPlayerInfoE8PlayerNo");
  match_hud_get_stamina_percentage = (void *)so_find_addr_rx(
      module, "_ZNK5match8registry10PlayerInfo20GetStaminaPercentageEv");
  if (!match_utility_info_is_inplay_time)
    fatal_error("Utility::Info::IsInplayTime unavailable for stamina HUD");
  match_global_registry_get_player_move =
      (void *)so_find_addr_rx(module, player_move_symbol);
  *cursor_position_slot =
      (uintptr_t)&pes_match_cursor_name_get_position;
  debugPrintf("UE4 input: dynamic gauge cursor anchor=%p/%p project=%p\n",
              (void *)cursor_position_runtime,
              (void *)cursor_position_slot,
              match_model_project_pos_3d_to_screen);

  // Gate the custom A prompt to the real title-window lifecycle. Initializing
  // it statically made the glyph visible during the long UE4 boot sequence.
  const uintptr_t title_post_init = so_find_addr(
      module, "_ZN4menu9TitleMenu14PostInitMobileEv");
  const uintptr_t title_prompt_ready_site = title_post_init + 0x10;
  static const uint32_t expected_title_prompt_ready[4] = {
      0x320003e8, 0xb9022268, 0xa8c17bf3, 0xd65f03c0,
  };
  if (memcmp((void *)title_prompt_ready_site,
             expected_title_prompt_ready,
             sizeof(expected_title_prompt_ready)) != 0)
    fatal_error("Unexpected TitleMenu::PostInitMobile tail at %p",
                (void *)title_prompt_ready_site);
  hook_arm64(title_prompt_ready_site,
             (uintptr_t)&pes_title_prompt_ready_hook);
  debugPrintf("UE4 menu: title prompt ready hook=%p\n",
              (void *)so_find_addr_rx(
                  module, "_ZN4menu9TitleMenu14PostInitMobileEv"));

  // Build only the Match page, force it selected, and retain just the native
  // Exhibition and Training choices. This is deliberately a UI/setup trim:
  // it avoids entering unsupported myClub pages without claiming to change
  // the separate in-match renderer/simulation cost.
  const char *main_setup_symbol =
      "_ZN4menu10MyClubMain11SetupWindowEv";
  const char *main_swipe_symbol =
      "_ZN4menu10MyClubMain16PadEventSwipeEndEjj";
  const uintptr_t main_setup = so_find_addr(module, main_setup_symbol);
  const uintptr_t main_setup_runtime =
      so_find_addr_rx(module, main_setup_symbol);
  const uintptr_t main_swipe = so_find_addr(module, main_swipe_symbol);
  const uintptr_t main_init = so_find_addr(
      module, "_ZN4menu10MyClubMain10InitMobileEv");
  const uintptr_t main_selected = so_find_addr(
      module,
      "_ZN4menu10MyClubMain15OnSelectedMatchERKN10menusystem14TouchEventInfoE");
  const uintptr_t main_selected_runtime = so_find_addr_rx(
      module,
      "_ZN4menu10MyClubMain15OnSelectedMatchERKN10menusystem14TouchEventInfoE");
  const uintptr_t header_four_visible = so_find_addr(
      module, "_ZN4menu12HeaderWindow26setDefautFourButtonVisibleEb");
  static const uint32_t expected_main_tail[4] = {
      0xa9427bf3, 0xa94153f5, 0xf84307f6, 0xd65f03c0,
  };
  static const uint32_t expected_main_selected[4] = {
      0xf81e0ff4, 0xa9017bf3, 0xb9400834, 0xaa0003f3,
  };
  if (memcmp((void *)(main_setup + 0x11c), expected_main_tail,
             sizeof(expected_main_tail)) != 0)
    fatal_error("Unexpected MyClubMain::SetupWindow tail at %p",
                (void *)(main_setup + 0x11c));
  if (memcmp((void *)main_selected, expected_main_selected,
             sizeof(expected_main_selected)) != 0)
    fatal_error("Unexpected MyClubMain::OnSelectedMatch entry at %p",
                (void *)main_selected);
  patch_checked_u32(main_setup + 0x20, 0x973cd496, 0xd503201f,
                    "MyClubMain Club House setup");
  patch_checked_u32(main_setup + 0x28, 0x973e458c, 0xd503201f,
                    "MyClubMain Contract setup");
  patch_checked_u32(main_setup + 0x30, 0x974087ee, 0xd503201f,
                    "MyClubMain Extras setup");
  patch_checked_u32(main_setup + 0xf4, 0x2a1603e1, 0x2a1f03e1,
                    "MyClubMain selected page");
  patch_checked_u32(main_setup + 0xfc, 0x110006c1, 0x52800021,
                    "MyClubMain swipe page");
  patch_checked_u32(main_swipe, 0xf81e0ff4, 0xd65f03c0,
                    "MyClubMain page swipe disable");
  patch_checked_u32(main_init + 0xe8,
                    0x973e77f0, // bl MyClubMain::DispTutorial
                    0x2a1f03e0, // mov w0, wzr
                    "MyClubMain tutorial popup disable");
  patch_checked_u32(main_init + 0xf0,
                    0x37000060, // tbnz w0, #0, skip first-access
                    0x14000003, // b skip first-access
                    "MyClubMain first-access popup disable");
  const uintptr_t tutorial_clear_dialog = so_find_addr(
      module, "_ZN4menu18MyClubFlowTutorial17CreateClearDialogEv");
  // DispTutorial is not the only entry: returning from the tutorial-backed
  // exhibition can create another tutorial task via CreateTutorialDialog.
  // Its native no-object branch returns false; use that branch's result so
  // callers do not wait on a completion popup hidden under the custom menu.
  const uintptr_t tutorial_create = so_find_addr(module,
      "_ZN4menu10MyClubMain20CreateTutorialDialogEb");
  patch_checked_u32(tutorial_create, 0xd10103ff, 0x2a1f03e0,
                    "MyClubMain return tutorial task disabled");
  patch_checked_u32(tutorial_create + 4, 0xa9037bf3, 0xd65f03c0,
                    "MyClubMain return tutorial task skip");
  patch_checked_u32(tutorial_clear_dialog,
                    0xf81d0ff6, // str x22, [sp, #-48]!
                    0x2a1f03e0, // mov w0, wzr
                    "MyClubFlowTutorial clear dialog return false");
  patch_checked_u32(tutorial_clear_dialog + 0x4,
                    0xa90153f5, // stp x21, x20, [sp, #16]
                    0xd65f03c0, // ret
                    "MyClubFlowTutorial clear dialog skip");
  patch_checked_u32(header_four_visible + 0x8,
                    0x2a0103f3, // mov w19, w1
                    0x2a1f03f3, // mov w19, wzr
                    "MyClub header four-button visibility");
  main_menu_selected_resume = main_selected_runtime + 0x10;
  hook_arm64(main_selected, (uintptr_t)&pes_main_menu_selected_hook);
  hook_arm64(main_setup + 0x11c,
             (uintptr_t)&pes_main_menu_simplify_hook);
  debugPrintf("UE4 menu: installed direct compact menu setup=%p tail=%p "
              "swipe=%p init=%p selected=%p header=%p tutorialDialog=%p\n",
              (void *)main_setup_runtime,
              (void *)(main_setup_runtime + 0x11c),
              (void *)so_find_addr_rx(module, main_swipe_symbol),
              (void *)so_find_addr_rx(
                  module, "_ZN4menu10MyClubMain10InitMobileEv"),
              (void *)main_selected_runtime,
              (void *)so_find_addr_rx(
                  module,
                  "_ZN4menu12HeaderWindow26setDefautFourButtonVisibleEb"),
              (void *)so_find_addr_rx(
                  module,
                  "_ZN4menu18MyClubFlowTutorial17CreateClearDialogEv"));
  exhibition_text_set_string =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem12NodeRectText6SetStrERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEE");
  exhibition_emblem_set_team =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem18NodeRectEmblemBase11SetCodeTeamERKN6common6TeamIdEbNS_6Symbol23TEAM_NATION_SYMBOL_TYPEEbNS5_17TEAM_SYMBOL_COLORE");
  exhibition_set_pad_key_kind =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem12WindowMobile19SetPadKeyKindMobileENS_17MOBILE_FOOTER_KEYEb");
  exhibition_set_pad_key_string =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem12WindowMobile21SetPadKeyStringMobileENS_17MOBILE_FOOTER_KEYEj");
  exhibition_set_pad_key_active =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem12WindowMobile21SetPadKeyActiveMobileENS_17MOBILE_FOOTER_KEYEb");
  exhibition_team_select_create_child =
      (void *)so_find_addr_rx(module,
          "_ZN4menu20MyClubFlowTeamSelect13CreateAsChildERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEEbPN10menusystem12WindowMobileEjbbb");
  exhibition_task_add_unit =
      (void *)so_find_addr_rx(module,
          "_ZN3sys8TaskUnit7AddUnitEPS0_");
  exhibition_match_select_uniform_create =
      (void *)so_find_addr_rx(module,
          "_ZN4menu24MyClubMatchSelectUniform12CreateObjectERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEERKbb");
  exhibition_match_select_uniform_set_id =
      (void *)so_find_addr_rx(module,
          "_ZN4menu24MyClubMatchSelectUniform18SetSelectUniformIdE8HomeAwayRKN6common4edit9UniformIdE");
  exhibition_match_select_uniform_touch =
      (void *)so_find_addr_rx(module,
          "_ZN4menu24MyClubMatchSelectUniform13PadEventTouchERKN10menusystem14TouchEventInfoE");
  exhibition_uniform_view_footer_touch =
      (void *)so_find_addr_rx(module,
          "_ZN4menu21MyClubUniformViewBase19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE");
  exhibition_window_get_page_no_by_name =
      (void *)so_find_addr_rx(module,
          "_ZNK10menusystem6Window15GetPageNoByNameEPKc");
  exhibition_window_set_scroll_page_top_index =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem12WindowMobile27SetScrollPageTopIndexMobileEjj");
  exhibition_sys_file_create =
      (void *)so_find_addr_rx(module, "_ZN3sys4File6CreateEPKci");
  exhibition_sys_file_sync_read =
      (void *)so_find_addr_rx(module, "_ZN3sys4File8SyncReadEv");
  exhibition_sys_file_exists = (void *)so_find_addr_rx(module, "_ZN3sys4File7IsExistEPKc");
  exhibition_sys_file_read_start = (void *)so_find_addr_rx(module, "_ZN3sys4File9ReadStartEv");
  exhibition_sys_file_busy = (void *)so_find_addr_rx(module, "_ZN3sys4File6IsBusyEv");
  exhibition_sys_file_error = (void *)so_find_addr_rx(module, "_ZN3sys4File7IsErrorEv");
  exhibition_sys_file_error_stop = (void *)so_find_addr_rx(module, "_ZN3sys4File12SetErrorStopEb");
  exhibition_sys_file_post_wait = (void *)so_find_addr_rx(module, "_ZN3sys4File11SetPostWaitEb");
  exhibition_sys_file_get_body =
      (void *)so_find_addr_rx(module, "_ZN3sys4File7GetBodyEv");
  exhibition_sys_file_get_size =
      (void *)so_find_addr_rx(module, "_ZN3sys4File7GetSizeEv");
  exhibition_sys_file_release =
      (void *)so_find_addr_rx(module, "_ZN3sys4File7ReleaseEv");
  main_menu_choice_set_active =
      (void *)so_find_addr_rx(module,
          "_ZN10menusystem4Node9SetActiveEbbj");
  main_menu_graphics_create =
      (void *)so_find_addr_rx(module,
          "_ZN4menu26MyClubMatchGraphicsSetting12CreateObjectERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEERKb");
  main_menu_save_graphics_quality =
      (void *)so_find_addr_rx(module,
          "_ZN3sys8SaveData19SaveGraphicsQualityEj");
  main_menu_get_graphics_quality =
      (void *)so_find_addr_rx(module,
          "_ZN3sys8SaveData18GetGraphicsQualityEv");
  main_menu_save_frame_rate =
      (void *)so_find_addr_rx(module,
          "_ZN3sys8SaveData13SaveFrameRateEN5basic6Status15FRAME_RATE_MODEE");
  main_menu_set_frame_rate_mode =
      (void *)so_find_addr_rx(module,
          "_ZN5basic6Status16SetFrameRateModeENS0_15FRAME_RATE_MODEE");
  main_menu_get_frame_rate_mode =
      (void *)so_find_addr_rx(module,
          "_ZN5basic6Status16GetFrameRateModeEv");
  main_menu_get_ue_bridge =
      (void *)so_find_addr_rx(module, "_Z19GetUEBridgeInstancev");

  const char *graphics_d1_symbol =
      "_ZN4menu26MyClubMatchGraphicsSettingD1Ev";
  const char *graphics_d0_symbol =
      "_ZN4menu26MyClubMatchGraphicsSettingD0Ev";
  const uintptr_t graphics_d1 = so_find_addr(module, graphics_d1_symbol);
  const uintptr_t graphics_d0 = so_find_addr(module, graphics_d0_symbol);
  const uintptr_t graphics_d1_runtime =
      so_find_addr_rx(module, graphics_d1_symbol);
  const uintptr_t graphics_d0_runtime =
      so_find_addr_rx(module, graphics_d0_symbol);
  static const uint32_t expected_graphics_destructor[4] = {
      0xf81d0ff6, 0xa90153f5, 0xa9027bf3, 0x900163a8,
  };
  if (memcmp((void *)graphics_d1, expected_graphics_destructor,
             sizeof(expected_graphics_destructor)) != 0 ||
      memcmp((void *)graphics_d0, expected_graphics_destructor,
             sizeof(expected_graphics_destructor)) != 0)
    fatal_error("Unexpected graphics settings destructor entry");
  pes_main_menu_graphics_d1_resume = graphics_d1_runtime + 0x10;
  pes_main_menu_graphics_d0_resume = graphics_d0_runtime + 0x10;
  pes_main_menu_graphics_destructor_page =
      (uintptr_t)module->load_virtbase + 0x959a000;
  pes_main_menu_graphics_d0_page = pes_main_menu_graphics_destructor_page;
  hook_arm64(graphics_d1, (uintptr_t)&pes_main_menu_graphics_d1_hook);
  hook_arm64(graphics_d0, (uintptr_t)&pes_main_menu_graphics_d0_hook);

  debugPrintf("UE4 menu: graphics settings factory=%p d1=%p d0=%p; "
              "custom save=%p/%p status=%p/%p bridge=%p; High enabled\n",
              main_menu_graphics_create, (void *)graphics_d1_runtime,
              (void *)graphics_d0_runtime, main_menu_save_graphics_quality,
              main_menu_save_frame_rate, main_menu_set_frame_rate_mode,
              main_menu_get_frame_rate_mode, main_menu_get_ue_bridge);
  exhibition_setup_usable_teams =
      (void *)so_find_addr_rx(module,
          "_ZN10onlinemode13UtilityMyClub20SetupUseableTeamListEv");
  exhibition_team_select_set_usable =
      (void *)so_find_addr_rx(module,
          "_ZN4menu20MyClubFlowTeamSelect17SetUsableteamListEb");
  exhibition_set_test_match_cpu_level =
      (void *)so_find_addr_rx(module,
          "_ZN10onlinemode9DebugMode20SetTestMatchCpuLevelE8CpuLevel");
  exhibition_get_test_match_cpu_level =
      (void *)so_find_addr_rx(module,
          "_ZN10onlinemode9DebugMode20GetTestMatchCpuLevelEv");
  exhibition_match_get_match_level =
      (void *)so_find_addr_rx(module, "_ZNK5tmpdb5Match13GetMatchLevelEv");
  exhibition_match_set_match_level =
      (void *)so_find_addr_rx(module, "_ZN5tmpdb5Match13SetMatchLevelE8CpuLevel");
  exhibition_match_get_time_zone =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb5Match11GetTimeZoneEv");
  exhibition_match_get_stadium_init = (void *)so_find_addr_rx(module,
      "_ZNK5tmpdb5Match19GetStadiumInitParamEv");
  exhibition_match_set_stadium_init = (void *)so_find_addr_rx(module,
      "_ZN5tmpdb5Match19SetStadiumInitParamERKN6common9InitParamE");
  exhibition_match_set_time_zone =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb5Match11SetTimeZoneEN6common12TimeZoneTypeE");
  exhibition_match_get_match_time =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb5Match12GetMatchTimeEv");
  exhibition_match_set_match_time =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb5Match12SetMatchTimeEh");
  exhibition_match_is_ex =
      (void *)so_find_addr_rx(module, "_ZNK5tmpdb5Match4IsExEv");
  exhibition_match_set_ex =
      (void *)so_find_addr_rx(module, "_ZN5tmpdb5Match5SetExEb");
  exhibition_match_is_pk =
      (void *)so_find_addr_rx(module, "_ZNK5tmpdb5Match4IsPkEv");
  exhibition_match_set_pk =
      (void *)so_find_addr_rx(module, "_ZN5tmpdb5Match5SetPkEb");
  exhibition_match_set_leg_type = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match10SetLegTypeERKN6common7LegTypeE");
  exhibition_match_set_first_leg_score = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match14Set1stLegScoreE8HomeAwayh");
  exhibition_match_set_away_goal = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match11SetAwayGoalEb");
  exhibition_match_set_ex_away_goal = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match13SetExAwayGoalEb");
  exhibition_match_set_weather = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match10SetWeatherEN6common11WeatherTypeE");
  exhibition_match_set_season = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match9SetSeasonEN6common10SeasonTypeE");
  exhibition_match_set_turf_length = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match13SetTurfLengthEN6common11TURF_LENGTHE");
  exhibition_match_set_pitch_condition = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match17SetPitchConditionEN6common15PITCH_CONDITIONE");
  exhibition_match_set_ball_id = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match9SetBallIdEt");
  exhibition_match_set_injury = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match9SetInjuryERKb");
  exhibition_match_set_max_substitutions = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match19SetMaxSubstitutionsEh");
  exhibition_match_set_max_extra_substitutions = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match24SetMaxExtraSubstitutionsEh");
  exhibition_match_set_condition_setting = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb5Match19SetConditionSettingE8HomeAwayNS0_20ConditionSettingTypeE");
  exhibition_setup_random_condition = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb4util18SetupRandomCondionEN6common6TeamIdENS_5Match20ConditionSettingTypeEbb");
  exhibition_competition_set_var = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb11Competition6SetVarEb");
  exhibition_commonwork_get_competition = (void *)so_find_addr_rx(
      module, "_ZNK5tmpdb10CommonWork14GetCompetitionEt");
  exhibition_match_setting_create_child =
      (void *)so_find_addr_rx(
          module,
          "_ZN4menu18MyClubMatchSetting13CreateAsChildERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEERKb");
  exhibition_is_test_match_original =
      (void *)so_find_addr_rx(
          module, "_ZN10onlinemode13UtilityMyClub11IsTestMatchEv");
  exhibition_status_get_instance =
      (void *)so_find_addr_rx(module,
          "_ZN3sys6Status11GetInstanceEv");
  exhibition_status_set_game_mode =
      (void *)so_find_addr_rx(module,
          "_ZN3sys6Status11SetGameModeEj");
  exhibition_parameter_get_instance =
      (void *)so_find_addr_rx(module,
          "_ZN10onlinemode9Parameter11GetInstanceEb");
  exhibition_parameter_myclub_create_work =
      (void *)so_find_addr_rx(module,
          "_ZN10onlinemode15ParameterMyClub16CreateMyClubWorkEv");

  // The stock Match Settings window exposes its complete offline options only
  // in Test Match. Scope that answer to this child so Exhibition stays in the
  // generic offline game mode used by MatchSetup.
  const uintptr_t is_test_match_plt =
      (uintptr_t)module->load_base + 0x39357f0;
  static const uint32_t expected_is_test_match_plt[4] = {
      0xf002e110, 0xf9472a11, 0x91394210, 0xd61f0220,
  };
  if (memcmp((const void *)is_test_match_plt, expected_is_test_match_plt,
             sizeof(expected_is_test_match_plt)) != 0)
    fatal_error("Unexpected UtilityMyClub::IsTestMatch PLT at %p",
                (void *)is_test_match_plt);
  hook_arm64(is_test_match_plt,
             (uintptr_t)&pes_exhibition_is_test_match);
  debugPrintf("UE4 hook: Exhibition Settings create=%p IsTestMatch=%p "
              "PLT=%p cpu=%p/%p level=%p/%p manager=%p timezone=%p/%p time=%p/%p "
              "extra=%p/%p pk=%p/%p scoped=1\n",
              exhibition_match_setting_create_child,
              exhibition_is_test_match_original,
              (void *)is_test_match_plt,
              exhibition_get_test_match_cpu_level,
              exhibition_set_test_match_cpu_level,
              exhibition_match_get_match_level,
              exhibition_match_set_match_level,
              exhibition_tmpdb_manager_get_instance,
              exhibition_match_get_time_zone,
              exhibition_match_set_time_zone,
              exhibition_match_get_match_time,
              exhibition_match_set_match_time,
              exhibition_match_is_ex,
              exhibition_match_set_ex,
              exhibition_match_is_pk,
              exhibition_match_set_pk);

  // The strategy editor and ProcessMatchSetup each rebuild tmpdb::Match.
  // Commit the custom rules immediately before MatchListener consumes that
  // record, which is the last authoritative hand-off into registry::ModeInfo.
  const char *match_setup_data_symbol =
      "_ZN9game_mode13MatchListener19MatchSetupDataTmpdbEv";
  const uintptr_t match_setup_data =
      so_find_addr(module, match_setup_data_symbol);
  const uintptr_t match_setup_data_runtime =
      so_find_addr_rx(module, match_setup_data_symbol);
  static const uint32_t expected_match_setup_data_entry[4] = {
      0xf81d0ff6, 0xa90153f5, 0xa9027bf3, 0xaa0003f3,
  };
  if (memcmp((void *)match_setup_data, expected_match_setup_data_entry,
             sizeof(expected_match_setup_data_entry)) != 0)
    fatal_error("Unexpected MatchSetupDataTmpdb entry at %p",
                (void *)match_setup_data);
  exhibition_match_setup_data_resume = match_setup_data_runtime + 0x10;
  hook_arm64(match_setup_data,
             (uintptr_t)&pes_exhibition_match_setup_data_hook);

  // The Training search task dereferences ParameterMyClubUserInfo even for a
  // local match. Our offline bootstrap deliberately has no server profile,
  // so intercept only its GetUserName call and provide a valid local cobra
  // string while an Exhibition session is active.
  const char *search_task_init_symbol =
      "_ZN10onlinemode26TaskMatchSearchingTraining7ActInitEv";
  const uintptr_t search_task_init =
      so_find_addr(module, search_task_init_symbol);
  const uintptr_t search_task_init_runtime =
      so_find_addr_rx(module, search_task_init_symbol);
  const uintptr_t search_user_name_site = search_task_init + 0xf0;
  const uintptr_t search_task_ready_site = search_task_init + 0x18c;
  static const uint32_t expected_search_user_name[4] = {
      0xaa1403e0, // mov x0, x20
      0x97361b96, // bl ParameterMyClubUserInfo::GetUserName
      0x39400008, // ldrb w8, [x0]
      0xa940a40a, // ldp x10, x9, [x0, #8]
  };
  if (memcmp((void *)search_user_name_site, expected_search_user_name,
             sizeof(expected_search_user_name)) != 0)
    fatal_error("Unexpected Training search username bytes at %p",
                (void *)search_user_name_site);
  static const uint32_t expected_search_task_ready[4] = {
      0x91401bff, // add sp, sp, #0x6, lsl #12
      0x911e43ff, // add sp, sp, #0x790
      0xa9437bf3, // ldp x19, x30, [sp, #48]
      0xa94253f5, // ldp x21, x20, [sp, #32]
  };
  if (memcmp((void *)search_task_ready_site, expected_search_task_ready,
             sizeof(expected_search_task_ready)) != 0)
    fatal_error("Unexpected Training search task tail at %p",
                (void *)search_task_ready_site);
  exhibition_user_info_get_name =
      (void *)so_find_addr_rx(module,
          "_ZNK10onlinemode23ParameterMyClubUserInfo11GetUserNameEv");
  exhibition_search_user_name_resume = search_task_init_runtime + 0x100;
  exhibition_search_task_ready_resume = search_task_init_runtime + 0x19c;
  hook_arm64(search_user_name_site,
             (uintptr_t)&pes_exhibition_search_user_name_hook);
  hook_arm64(search_task_ready_site,
             (uintptr_t)&pes_exhibition_search_task_ready_hook);
  hook_arm64(search_post_site,
             (uintptr_t)&pes_exhibition_search_post_hook);
  debugPrintf("UE4 hook: Exhibition Matchmaking hub post=%p resume=%p "
              "vtable=%p touch=%p footer=%p child=%p userName=%p\n",
              (void *)(search_update_runtime + 0x4e0),
              (void *)exhibition_search_post_resume, (void *)search_vtable,
              pes_exhibition_search_touch, pes_exhibition_search_footer,
              pes_exhibition_search_child,
              (void *)(search_task_init_runtime + 0xf0));

  const char *string_get_symbol =
      "_ZN8stringdb17StringDataManager9GetStringEj";
  const uintptr_t string_get = so_find_addr(module, string_get_symbol);
  const uintptr_t string_get_runtime =
      so_find_addr_rx(module, string_get_symbol);
  const uintptr_t string_get_site = string_get + 0x10;
  static const uint32_t expected_string_get_site[4] = {
      0xf941ad08, // ldr x8, [x8, #856]
      0x91012015, // add x21, x0, #0x48
      0xaa0003f6, // mov x22, x0
      0xaa1503e0, // mov x0, x21
  };
  if (memcmp((void *)string_get_site, expected_string_get_site,
             sizeof(expected_string_get_site)) != 0)
    fatal_error("Unexpected StringDataManager::GetString bytes at %p",
                (void *)string_get_site);
  exhibition_string_get_resume = string_get_runtime + 0x20;
  hook_arm64(string_get_site,
             (uintptr_t)&pes_exhibition_string_get_hook);
  debugPrintf("UE4 hook: eFootball title -> Exhibition id=0x0460005d "
              "site=%p hook=%p resume=%p\n",
              (void *)(string_get_runtime + 0x10),
              pes_exhibition_string_get_hook,
              (void *)exhibition_string_get_resume);

  const char *resize_symbol =
      "_ZN6TArrayIP18FObjectInitializer17FDefaultAllocatorE10ResizeGrowEi";
  const char *malloc_symbol = "_ZN7FMemory6MallocEyj";
  const uintptr_t resize_backing = so_find_addr(module, resize_symbol);
  const uintptr_t resize_runtime = so_find_addr_rx(module, resize_symbol);

  ue4_fmemory_malloc = (void *)so_find_addr_rx(module, malloc_symbol);
  hook_arm64(resize_backing,
             (uintptr_t)&ue4_object_initializer_resize_hook);
  debugPrintf("UE4 hook: ResizeGrow backing=%p runtime=%p wrapper=%p "
              "FMemory::Malloc=%p\n",
              (void *)resize_backing, (void *)resize_runtime,
              ue4_object_initializer_resize_hook, ue4_fmemory_malloc);

  // Reuse the built-in tutorial-match flow as an offline Exhibition entry.
  // The factory hook changes only the eFootball tile's Divisions destination.
  // TutorialMatch is then made deterministic: it builds the two user-selected
  // validated clubs directly from the game's master database, bypasses stale
  // tutorial flags, and enters the ordinary offline match mode.
  const char *flow_create_symbol =
      "_ZN4menu13FactoryMobile10CreateFlowEPN3sys8TaskUnitERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS5_9AllocatorIcEEEEb";
  const uintptr_t flow_create_backing =
      so_find_addr(module, flow_create_symbol);
  const uintptr_t flow_create_runtime =
      so_find_addr_rx(module, flow_create_symbol);
  static const uint32_t expected_flow_create_entry[4] = {
      0xd101c3ff, // sub sp, sp, #0x70
      0xa9067bf3, // stp x19, x30, [sp, #96]
      0xaa0803f3, // mov x19, x8
      0x12000048, // and w8, w2, #1
  };
  if (memcmp((void *)flow_create_backing, expected_flow_create_entry,
             sizeof(expected_flow_create_entry)) != 0)
    fatal_error("Unexpected FactoryMobile::CreateFlow entry at %p",
                (void *)flow_create_backing);
  exhibition_flow_create_resume = flow_create_runtime + 0x10;
  hook_arm64(flow_create_backing,
             (uintptr_t)&pes_exhibition_flow_create_hook);
  debugPrintf("UE4 hook: Exhibition flow redirect backing=%p runtime=%p "
              "hook=%p resume=%p\n",
              (void *)flow_create_backing, (void *)flow_create_runtime,
              pes_exhibition_flow_create_hook,
              (void *)exhibition_flow_create_resume);

  // Publish a match/mode heartbeat at ScreenTapManager::Update entry, where the
  // original ControlModeInfo* is still x2. The hook preserves all arguments,
  // calls the authoritative IsModeOffence/Defence methods, then replays the
  // displaced prologue.
  const char *screen_tap_update_symbol =
      "_ZN5match16ScreenTapManager6UpdateEPKNS_8registry8RegistryERKNS_15ControlModeInfoERNS1_13ScreenTapInfoEPNS1_12Screen2dInfoEi";
  const uintptr_t screen_tap_backing =
      so_find_addr(module, screen_tap_update_symbol);
  const uintptr_t screen_tap_runtime =
      so_find_addr_rx(module, screen_tap_update_symbol);
  uint32_t *screen_tap_entry = (uint32_t *)screen_tap_backing;
  static const uint32_t expected_screen_tap_entry[4] = {
      0xd10643ff, // sub sp, sp, #0x190
      0x6d0f3bef, // stp d15, d14, [sp, #0xf0]
      0x6d1033ed, // stp d13, d12, [sp, #0x100]
      0x6d112beb, // stp d11, d10, [sp, #0x110]
  };
  if (memcmp(screen_tap_entry, expected_screen_tap_entry,
             sizeof(expected_screen_tap_entry)) != 0)
    fatal_error("Unexpected ScreenTapManager::Update entry at %p",
                (void *)screen_tap_entry);
  mobile_is_mode_offense =
      (void *)so_find_addr_rx(module,
          "_ZNK5match15ControlModeInfo13IsModeOffenceEv");
  mobile_is_mode_defense =
      (void *)so_find_addr_rx(module,
          "_ZNK5match15ControlModeInfo13IsModeDefenceEv");
  mobile_screen_tap_entry_resume = screen_tap_runtime + 0x10;
  hook_arm64((uintptr_t)screen_tap_entry,
             (uintptr_t)&pes_mobile_screen_tap_entry_hook);
  debugPrintf("UE4 hook: ScreenTapManager entry backing=%p runtime=%p "
              "hook=%p resume=%p offense=%p defense=%p\n",
              (void *)screen_tap_backing, (void *)screen_tap_runtime,
              pes_mobile_screen_tap_entry_hook,
              (void *)mobile_screen_tap_entry_resume,
              mobile_is_mode_offense, mobile_is_mode_defense);

  // ButtonSetplay is the authoritative native UI surface for goal kicks,
  // corners, free kicks and throw-ins. Publish its live action vector and
  // consume Joy-Con requests on this UI thread through PadEventTouch.
  const char *button_setplay_need_disp_symbol =
      "_ZN7match2D6Screen13ButtonSetplay8NeedDispEv";
  const char *button_setplay_update_symbol =
      "_ZN7match2D6Screen13ButtonSetplay25UpdatePreControlWindowSubEv";
  const char *button_setplay_touch_sub_symbol =
      "_ZN7match2D6Screen13ButtonSetplay16PadEventTouchSubERKN10menusystem14TouchEventInfoE";
  const uintptr_t button_setplay_need_disp_runtime =
      so_find_addr_rx(module, button_setplay_need_disp_symbol);
  const uintptr_t button_setplay_update_runtime =
      so_find_addr_rx(module, button_setplay_update_symbol);
  const uintptr_t button_setplay_touch_sub_runtime =
      so_find_addr_rx(module, button_setplay_touch_sub_symbol);
  uintptr_t *button_setplay_need_disp_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen13ButtonSetplayE",
      button_setplay_need_disp_runtime, 128);
  uintptr_t *button_setplay_update_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen13ButtonSetplayE",
      button_setplay_update_runtime, 128);
  uintptr_t *button_setplay_touch_sub_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen13ButtonSetplayE",
      button_setplay_touch_sub_runtime, 128);
  if (!button_setplay_need_disp_slot || !button_setplay_update_slot ||
      !button_setplay_touch_sub_slot)
    fatal_error("ButtonSetplay lifecycle vtable slots not found");
  match_button_setplay_need_disp_original =
      (uint32_t (*)(void *))button_setplay_need_disp_runtime;
  match_button_setplay_update_original =
      (void (*)(void *))button_setplay_update_runtime;
  match_button_setplay_touch_sub_original =
      (void (*)(void *, const void *))button_setplay_touch_sub_runtime;
  match_window_set_se =
      (void *)so_find_addr_rx(
          module, "_ZN10menusystem6Window11SetWindowSEEj");
  match_action_button_pad_event_touch =
      (void *)so_find_addr_rx(
          module,
          "_ZN7match2D6Screen16ActionButtonBase13PadEventTouchERKN10menusystem14TouchEventInfoE");
  match_action_button_get_disable_timer =
      (void *)so_find_addr_rx(
          module,
          "_ZN7match2D6Screen16ActionButtonBase21GetDisableButtonTimerENS1_10ButtonTypeE");
  if (!match_action_button_pad_event_touch ||
      !match_action_button_get_disable_timer)
    fatal_error("ButtonSetplay native action dispatcher not found");
  *button_setplay_need_disp_slot =
      (uintptr_t)&pes_match_button_setplay_need_disp;
  *button_setplay_update_slot = (uintptr_t)&pes_match_button_setplay_update;
  *button_setplay_touch_sub_slot =
      (uintptr_t)&pes_match_button_setplay_touch_sub;

  // UpdateAllDisplay is non-virtual in this binary. UpdatePreControlWindow is
  // PauseButton's actual vtable override (slot +0x188), so hook that entry and
  // hide the root only after the stock frame update has completed.
  const char *pause_button_update_symbol =
      "_ZN7match2D6Screen11PauseButton22UpdatePreControlWindowEv";
  const uintptr_t pause_button_update_runtime =
      so_find_addr_rx(module, pause_button_update_symbol);
  uintptr_t *pause_button_update_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen11PauseButtonE",
      pause_button_update_runtime, 128);
  if (!pause_button_update_slot)
    fatal_error("PauseButton UpdatePreControlWindow vtable slot not found");
  match_pause_button_update_original =
      (void *)pause_button_update_runtime;
  *pause_button_update_slot =
      (uintptr_t)&pes_match_pause_button_update;
  match_task_manager_get_instance =
      (void *(*)(void))so_find_addr_rx(
          module, "_ZN3sys11TaskManager11GetInstanceEv");
  match_task_manager_push_msg_event =
      (void (*)(void *, uint32_t, const void *))so_find_addr_rx(
          module, "_ZN3sys11TaskManager12PushMsgEventEjPKc");
  if (!match_task_manager_get_instance ||
      !match_task_manager_push_msg_event)
    fatal_error("PauseButton TaskManager event symbols not found");
  debugPrintf("UE4 input: ButtonSetplay need=%p/%p update=%p/%p "
              "sub=%p/%p touch=%p\n",
              (void *)button_setplay_need_disp_runtime,
              (void *)button_setplay_need_disp_slot,
              (void *)button_setplay_update_runtime,
              (void *)button_setplay_update_slot,
              (void *)button_setplay_touch_sub_runtime,
              (void *)button_setplay_touch_sub_slot,
              match_action_button_pad_event_touch);

  // Observe the two exact set-play state machines through their vtables. The
  // previous implementation replaced MobileSetplayCameraChange's body; these
  // wrappers always execute the original method and only publish a heartbeat.
  const char *goalkick_main_symbol =
      "_ZN5match3pad28ThinkUnitGoalkickPassSupport4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t goalkick_main_runtime =
      so_find_addr_rx(module, goalkick_main_symbol);
  uintptr_t *goalkick_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad28ThinkUnitGoalkickPassSupportE",
      goalkick_main_runtime, 64);
  if (!goalkick_main_slot)
    fatal_error("GoalkickPassSupport Main vtable slot not found");
  match_goalkick_main_original = (void *)goalkick_main_runtime;
  *goalkick_main_slot = (uintptr_t)&pes_match_goalkick_main;

  const char *corner_main_symbol =
      "_ZN5match3pad26ThinkUnitCornerKickTactics4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t corner_main_runtime =
      so_find_addr_rx(module, corner_main_symbol);
  uintptr_t *corner_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad26ThinkUnitCornerKickTacticsE",
      corner_main_runtime, 64);
  if (!corner_main_slot)
    fatal_error("CornerKickTactics Main vtable slot not found");
  match_corner_main_original = (void *)corner_main_runtime;
  *corner_main_slot = (uintptr_t)&pes_match_corner_main;
  const char *freekick_main_symbol =
      "_ZN5match3pad24ThinkUnitFreeKickTactics4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t freekick_main_runtime =
      so_find_addr_rx(module, freekick_main_symbol);
  uintptr_t *freekick_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad24ThinkUnitFreeKickTacticsE",
      freekick_main_runtime, 64);
  if (!freekick_main_slot)
    fatal_error("FreeKickTactics Main vtable slot not found");
  match_freekick_main_original = (void *)freekick_main_runtime;
  *freekick_main_slot = (uintptr_t)&pes_match_freekick_main;

  const char *freekick_is_disp_symbol =
      "_ZNK5match3pad24ThinkUnitFreeKickTactics6IsDispEv";
  const uintptr_t freekick_is_disp_runtime =
      so_find_addr_rx(module, freekick_is_disp_symbol);
  uintptr_t *freekick_is_disp_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad24ThinkUnitFreeKickTacticsE",
      freekick_is_disp_runtime, 64);
  if (freekick_is_disp_slot) {
    match_freekick_is_disp_original =
        (uint32_t (*)(const void *))freekick_is_disp_runtime;
    *freekick_is_disp_slot = (uintptr_t)&pes_match_freekick_is_disp;
  } else {
    debugPrintf("UE4 input: FreeKickTactics IsDisp vtable slot unavailable; "
                "Main heartbeat only\n");
  }

  const char *kicker_select_main_symbol =
      "_ZN5match3pad21ThinkUnitKickerSelect4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t kicker_select_main_runtime =
      so_find_addr_rx(module, kicker_select_main_symbol);
  uintptr_t *kicker_select_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad21ThinkUnitKickerSelectE",
      kicker_select_main_runtime, 64);
  if (!kicker_select_main_slot)
    fatal_error("KickerSelect Main vtable slot not found");
  match_kicker_select_main_original = (void *)kicker_select_main_runtime;
  match_kicker_select_is_disp_enable =
      (void *)so_find_addr_rx(
          module,
          "_ZN5match3pad21ThinkUnitKickerSelect12IsDispEnableERKNS0_18ThinkUnitInputDataE");
  *kicker_select_main_slot = (uintptr_t)&pes_match_kicker_select_main;

  const char *goal_demo_pad_main_symbol =
      "_ZN5match3pad28ThinkUnitInteractiveGoalDemo4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t goal_demo_pad_main_runtime =
      so_find_addr_rx(module, goal_demo_pad_main_symbol);
  uintptr_t *goal_demo_pad_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad28ThinkUnitInteractiveGoalDemoE",
      goal_demo_pad_main_runtime, 64);
  if (!goal_demo_pad_main_slot)
    fatal_error("InteractiveGoalDemo Main vtable slot not found");
  match_goal_demo_pad_main_original = (void *)goal_demo_pad_main_runtime;
  *goal_demo_pad_main_slot = (uintptr_t)&pes_match_goal_demo_pad_main;

  const char *goal_button_update_symbol =
      "_ZN7match2D6Screen21ButtonGoalPerformance25UpdatePreControlWindowSubEv";
  const uintptr_t goal_button_update_runtime =
      so_find_addr_rx(module, goal_button_update_symbol);
  uintptr_t *goal_button_update_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen21ButtonGoalPerformanceE",
      goal_button_update_runtime, 128);
  if (!goal_button_update_slot)
    fatal_error("ButtonGoalPerformance update vtable slot not found");
  match_goal_button_update_original = (void *)goal_button_update_runtime;
  *goal_button_update_slot = (uintptr_t)&pes_match_goal_button_update;
  const char *goal_button_need_disp_symbol =
      "_ZN7match2D6Screen21ButtonGoalPerformance8NeedDispEv";
  const uintptr_t goal_button_need_disp_runtime =
      so_find_addr_rx(module, goal_button_need_disp_symbol);
  uintptr_t *goal_button_need_disp_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen21ButtonGoalPerformanceE",
      goal_button_need_disp_runtime, 128);
  if (!goal_button_need_disp_slot)
    fatal_error("ButtonGoalPerformance NeedDisp vtable slot not found");
  match_goal_button_need_disp_original =
      (uint32_t (*)(void *))goal_button_need_disp_runtime;
  *goal_button_need_disp_slot =
      (uintptr_t)&pes_match_goal_button_need_disp;

  const char *setplay_camera_main_symbol =
      "_ZN5match3pad34ThinkUnitMobileSetplayCameraChange4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t setplay_camera_main_runtime =
      so_find_addr_rx(module, setplay_camera_main_symbol);
  uintptr_t *setplay_camera_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad34ThinkUnitMobileSetplayCameraChangeE",
      setplay_camera_main_runtime, 64);
  if (!setplay_camera_main_slot)
    fatal_error("MobileSetplayCameraChange Main vtable slot not found");
  match_setplay_camera_main_original = (void *)setplay_camera_main_runtime;
  *setplay_camera_main_slot = (uintptr_t)&pes_match_setplay_camera_main;

  // Penalty kicks use a dedicated mobile swipe path rather than the normal
  // offense/defense buttons. Observe the two native active ThinkUnits so the
  // Android bridge can isolate and translate Joy-Con gestures precisely.
  const char *penalty_kicker_main_symbol =
      "_ZN5match3pad26ThinkUnitMobilePenaltyKick4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t penalty_kicker_main_runtime =
      so_find_addr_rx(module, penalty_kicker_main_symbol);
  uintptr_t *penalty_kicker_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad26ThinkUnitMobilePenaltyKickE",
      penalty_kicker_main_runtime, 64);
  const char *penalty_goalkeeper_main_symbol =
      "_ZN5match3pad28ThinkUnitMobilePenaltyKickGK4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t penalty_goalkeeper_main_runtime =
      so_find_addr_rx(module, penalty_goalkeeper_main_symbol);
  uintptr_t *penalty_goalkeeper_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad28ThinkUnitMobilePenaltyKickGKE",
      penalty_goalkeeper_main_runtime, 64);
  const char *penalty_goalkeeper_move_main_symbol =
      "_ZN5match3pad28ThinkUnitMobilePenaltyKickGK32ThinkUnitMobilePenaltyKickGKMove4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t penalty_goalkeeper_move_main_runtime =
      so_find_addr_rx(module, penalty_goalkeeper_move_main_symbol);
  uintptr_t *penalty_goalkeeper_move_main_slot = find_vtable_method_slot(
      module,
      "_ZTVN5match3pad28ThinkUnitMobilePenaltyKickGK32ThinkUnitMobilePenaltyKickGKMoveE",
      penalty_goalkeeper_move_main_runtime, 64);
  if (!penalty_kicker_main_slot || !penalty_goalkeeper_main_slot ||
      !penalty_goalkeeper_move_main_slot)
    fatal_error("Mobile penalty Main vtable slots not found");
  match_penalty_kicker_main_original = (void *)penalty_kicker_main_runtime;
  match_penalty_goalkeeper_main_original =
      (void *)penalty_goalkeeper_main_runtime;
  match_penalty_goalkeeper_move_main_original =
      (void *)penalty_goalkeeper_move_main_runtime;
  *penalty_kicker_main_slot = (uintptr_t)&pes_match_penalty_kicker_main;
  *penalty_goalkeeper_main_slot =
      (uintptr_t)&pes_match_penalty_goalkeeper_main;
  *penalty_goalkeeper_move_main_slot =
      (uintptr_t)&pes_match_penalty_goalkeeper_move_main;

  debugPrintf("UE4 input: setplay goalkick=%p/%p corner=%p/%p free=%p/%p "
              "kicker=%p/%p goal=%p/%p camera=%p/%p\n",
              (void *)goalkick_main_runtime, (void *)goalkick_main_slot,
              (void *)corner_main_runtime, (void *)corner_main_slot,
              (void *)freekick_main_runtime, (void *)freekick_main_slot,
              (void *)kicker_select_main_runtime,
              (void *)kicker_select_main_slot,
              (void *)goal_demo_pad_main_runtime,
              (void *)goal_demo_pad_main_slot,
              (void *)setplay_camera_main_runtime,
              (void *)setplay_camera_main_slot);
  debugPrintf("UE4 input: penalty kicker=%p/%p goalkeeper=%p/%p move=%p/%p\n",
              (void *)penalty_kicker_main_runtime,
              (void *)penalty_kicker_main_slot,
              (void *)penalty_goalkeeper_main_runtime,
              (void *)penalty_goalkeeper_main_slot,
              (void *)penalty_goalkeeper_move_main_runtime,
              (void *)penalty_goalkeeper_move_main_slot);

  // Existing gameplay helpers use the native actual ball transform.
  match_ball_info_get_trans =
      (void *)so_find_addr_rx(module,
          "_ZNK5match8registry8BallInfo8GetTransEv");

  // Normal Stadium corrects only the acquired target during its live Update.
  // The separate V2 trace/interpolation layer remains suspended.
  const char *stadium_active_symbol =
      "_ZN5match6camera6plugin12InplayCamera23ShotBroadcastBallActiveERN4draw15CameraParameterERKNS2_7DATA_TVE";
  const uintptr_t stadium_target_site = so_find_addr(module,stadium_active_symbol)+0x6d0;
  const uint32_t stadium_target_words[4] = {0xbd4137e1,0x9000bf48,0xbd4eb90f,0x1e221000};
  if (memcmp((void *)stadium_target_site,stadium_target_words,sizeof(stadium_target_words)))
    fatal_error("Unexpected Stadium target acquisition boundary");
  stadium_v2_target_resume = so_find_addr_rx(module,stadium_active_symbol)+0x6e0;
  stadium_v2_height_page = (uintptr_t)module->load_virtbase+0x7e46000;
  hook_arm64(stadium_target_site,(uintptr_t)&pes_stadium_v2_target_hook);
  scene_runtime_note("stadium camera","v57 actual-ball acquisition; native pan/zoom retained; V2 suspended");
  if (PESNX_STADIUM_V2_ENABLED) {
  const uintptr_t stadium_trace_plt = (uintptr_t)module->load_base+0x385b650;
  const uint32_t stadium_trace_words[4] = {0x9002e490,0xf946c211,0x91360210,0xd61f0220};
  const uintptr_t stadium_interpolate_plt = (uintptr_t)module->load_base+0x3871590;
  const uint32_t stadium_interpolate_words[4] = {0xb002e430,0xf9469211,0x91348210,0xd61f0220};
  if (memcmp((void *)stadium_trace_plt,stadium_trace_words,sizeof(stadium_trace_words)) ||
      memcmp((void *)stadium_interpolate_plt,stadium_interpolate_words,sizeof(stadium_interpolate_words)))
    fatal_error("Unexpected Stadium V2 native motion boundary");
  stadium_v2_trace_original = (void *)so_find_addr_rx(module,
      "_ZN5match6camera6plugin12InplayCamera20gcViewTraceBroadcastERKNS2_11TRACE_PARAMEPN4math7Vector3ES8_S8_RS7_S8_S9_ffffbRKbRKS7_SB_RKNS_13BallTouchKindE");
  stadium_v2_interpolate_original = (void *)so_find_addr_rx(module,
      "_ZN5match6camera6plugin12InplayCamera17UpdateInterpolateERN4draw15CameraParameterE");
  hook_arm64(stadium_trace_plt,(uintptr_t)&pes_stadium_v2_trace);
  hook_arm64(stadium_interpolate_plt,(uintptr_t)&pes_stadium_v2_interpolate);
  }

  // Wrap only InplayCamera's virtual Update. FootballNX uses live ID 5;
  // Stadium V2 uses live ID 6 plus its explicit picker flag and live HUD gate.
  // Replay/celebration/set-piece plugins remain native. Update runs once, with
  // V2 scope cleared immediately on return; no global future-target bypass.
  const char *inplay_camera_update_symbol =
      "_ZN5match6camera6plugin12InplayCamera6UpdateERN4draw15CameraParameterE";
  const uintptr_t inplay_camera_update_runtime =
      so_find_addr_rx(module, inplay_camera_update_symbol);
  uintptr_t *inplay_camera_update_slot = find_vtable_method_slot(
      module, "_ZTVN5match6camera6plugin12InplayCameraE",
      inplay_camera_update_runtime, 16);
  if (!inplay_camera_update_slot)
    fatal_error("InplayCamera::Update vtable slot not found");
  match_inplay_camera_update_original =
      (void *)inplay_camera_update_runtime;
  *inplay_camera_update_slot = (uintptr_t)&pes_inplay_camera_update;

  // Replay owns input from ModeInit until ModeEnd. Hooking its virtual
  // lifecycle is safer than replacing CheckSkip's entry and remains exact
  // even when ScreenTap still reports a gameplay mode during transitions.
  const char *replay_mode_init_symbol =
      "_ZN5match6Replay8ModeInitEPKN5cobra4game7ContextE";
  const char *replay_mode_main_symbol =
      "_ZN5match6Replay8ModeMainEPKN5cobra4game7ContextE";
  const char *replay_mode_end_symbol =
      "_ZN5match6Replay7ModeEndEPKN5cobra4game7ContextE";
  const uintptr_t replay_mode_init_runtime =
      so_find_addr_rx(module, replay_mode_init_symbol);
  const uintptr_t replay_mode_main_runtime =
      so_find_addr_rx(module, replay_mode_main_symbol);
  const uintptr_t replay_mode_end_runtime =
      so_find_addr_rx(module, replay_mode_end_symbol);
  uintptr_t *replay_mode_init_slot = find_vtable_method_slot(
      module, "_ZTVN5match6ReplayE", replay_mode_init_runtime, 64);
  uintptr_t *replay_mode_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match6ReplayE", replay_mode_main_runtime, 64);
  uintptr_t *replay_mode_end_slot = find_vtable_method_slot(
      module, "_ZTVN5match6ReplayE", replay_mode_end_runtime, 64);
  if (!replay_mode_init_slot || !replay_mode_main_slot ||
      !replay_mode_end_slot)
    fatal_error("Replay lifecycle vtable slots not found");
  match_replay_mode_init_original =
      (uint32_t (*)(void *, const void *))replay_mode_init_runtime;
  match_replay_mode_main_original =
      (uint32_t (*)(void *, const void *))replay_mode_main_runtime;
  match_replay_mode_end_original =
      (uint32_t (*)(void *, const void *))replay_mode_end_runtime;
  *replay_mode_init_slot = (uintptr_t)&pes_match_replay_mode_init;
  *replay_mode_main_slot = (uintptr_t)&pes_match_replay_mode_main;
  *replay_mode_end_slot = (uintptr_t)&pes_match_replay_mode_end;

  // Foul/offside/out-of-play demos use native ThinkUnitSkip objects. Queue a
  // Joy-Con request from Android, then return their exact command (43) from
  // Main on the game's thread; no UI member is called cross-thread.
  const char *think_unit_base_main_symbol =
      "_ZN5match3pad13ThinkUnitBase4MainERKNS0_18ThinkUnitInputDataENS0_13ThinkUnitKindE";
  const uintptr_t think_unit_base_main_runtime =
      so_find_addr_rx(module, think_unit_base_main_symbol);
  uintptr_t *demo_skip_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad17ThinkUnitDemoSkipE",
      think_unit_base_main_runtime, 64);
  uintptr_t *outofplay_skip_main_slot = find_vtable_method_slot(
      module, "_ZTVN5match3pad22ThinkUnitOutofPlaySkipE",
      think_unit_base_main_runtime, 64);
  if (!demo_skip_main_slot || !outofplay_skip_main_slot)
    fatal_error("Native demo-skip Main vtable slots not found");
  match_demo_skip_main_original =
      (uint32_t (*)(void *, const void *, uint32_t))
          think_unit_base_main_runtime;
  match_outofplay_skip_main_original =
      (uint32_t (*)(void *, const void *, uint32_t))
          think_unit_base_main_runtime;
  *demo_skip_main_slot = (uintptr_t)&pes_match_demo_skip_main;
  *outofplay_skip_main_slot = (uintptr_t)&pes_match_outofplay_skip_main;
  debugPrintf("UE4 input: replay lifecycle=%p/%p/%p demo=%p/%p\n",
              (void *)replay_mode_init_slot, (void *)replay_mode_main_slot,
              (void *)replay_mode_end_slot, (void *)demo_skip_main_slot,
              (void *)outofplay_skip_main_slot);

  const char *replay_skip_symbol =
      "_ZN5match6Replay9CheckSkipEPKN5cobra4game7ContextE";
  const uintptr_t replay_skip = so_find_addr(module, replay_skip_symbol);
  const uintptr_t replay_skip_runtime =
      so_find_addr_rx(module, replay_skip_symbol);
  static const uint32_t expected_replay_skip_entry[4] = {
      0xf81c0ff8, 0xa9015bf7, 0xa90253f5, 0xa9037bf3,
  };
  if (memcmp((void *)replay_skip, expected_replay_skip_entry,
             sizeof(expected_replay_skip_entry)) != 0)
    fatal_error("Unexpected match::Replay::CheckSkip entry at %p",
                (void *)replay_skip);
  match_replay_check_skip_resume = replay_skip_runtime + 0x10;
  match_goal_demo_get_goal_side =
      (void *)so_find_addr_rx(module,
          "_ZN5match8GoalDemo11GetGoalSideEPKNS_8registry8RegistryE");
  match_goal_demo_is_cpu_goal =
      (void *)so_find_addr_rx(module,
          "_ZN5match8GoalDemo9IsCpuGoalEPKNS_8registry8RegistryE");
  const uintptr_t own_goal_demo = so_find_addr(
      module, "_ZN5match8GoalDemo13IsOwnGoalDemoEv");
  static const uint32_t expected_own_goal_demo_entry[4] = {
      0xb9400808, 0x529fe609, 0x72bfff89, 0x0b090108,
  };
  if (!own_goal_demo ||
      memcmp((const void *)own_goal_demo, expected_own_goal_demo_entry,
             sizeof(expected_own_goal_demo_entry)) != 0)
    fatal_error("Unexpected GoalDemo::IsOwnGoalDemo entry at %p",
                (void *)own_goal_demo);
  hook_arm64(own_goal_demo,
             (uintptr_t)&pes_match_goal_demo_is_own_goal);
  const char *goal_demo_init_symbol =
      "_ZN5match8GoalDemo23InteractiveGoalDemoInitEv";
  const uintptr_t goal_demo_init =
      so_find_addr(module, goal_demo_init_symbol);
  const uintptr_t goal_demo_init_runtime =
      so_find_addr_rx(module, goal_demo_init_symbol);
  static const uint32_t expected_goal_demo_init_entry[4] = {
      0xa9bf7bf3, 0xf9401809, 0xb940380a, 0x320003e8,
  };
  if (!goal_demo_init ||
      memcmp((const void *)goal_demo_init, expected_goal_demo_init_entry,
             sizeof(expected_goal_demo_init_entry)) != 0)
    fatal_error("Unexpected GoalDemo::InteractiveGoalDemoInit entry at %p",
                (void *)goal_demo_init);
  match_goal_demo_init_resume = goal_demo_init_runtime + 0x10;
  hook_arm64(goal_demo_init, (uintptr_t)&pes_match_goal_demo_init_hook);
  match_global_registry_get_instance =
      (void *)so_find_addr_rx(module,
          "_ZN5match8registry14GlobalRegistry19GetInstanceForRetryEv");
  referee_presentation_install(module);
  pause_stats_team = (void *)so_find_addr_rx(module,
      "_ZNK5match6output14StatsMatchInfo11GetTeamInfoE8HomeAway");
  debugPrintf("ml-v5-diag: enabled; halftime initialization and substitution breadcrumbs\n");
  pause_score_get = (void *)so_find_addr_rx(module,
      "_ZNK5match6output13StatsTeamInfo8GetScoreE8HalfKind");
  pause_stats_data = (void *)so_find_addr_rx(module,
      "_ZNK5match6output13StatsTeamInfo7GetDataENS0_13StatsDataKindE8HalfKind");
  pause_stats_player = (void *)so_find_addr_rx(module,
      "_ZNK5match6output14StatsMatchInfo13GetPlayerInfoE8HomeAway8MemberId");
  pause_player_data = (void *)so_find_addr_rx(module,
      "_ZNK5match6output15StatsPlayerInfo7GetDataENS0_13StatsDataKindE8HalfKind");
  pause_stats_control = (void *)so_find_addr_rx(module,
      "_ZNK5match6output14StatsMatchInfo14GetControlRateE8HomeAway8HalfKind");
  const char *stats_symbols[2] = {
      "_ZN5match8registry10RecordInfo13GetMatchStatsEv",
      "_ZNK5match8registry10RecordInfo13GetMatchStatsEv"};
  const uint32_t stats_getter_expected[4] = {0x528a1988, 0x72a000e8, 0x8b080000, 0xd65f03c0};
  for (uint32_t i = 0; i < 2; ++i) {
    // install_ue4_hooks runs BEFORE so_finalize maps load_virtbase. Read and
    // patch writable backing here; RX addresses are only future call targets.
    uintptr_t site = so_find_addr(module, stats_symbols[i]);
    debugPrintf("UE4 pause stats: install getter=%u backing=%p runtime=%p\n",
                i, (void *)site, (void *)so_find_addr_rx(module, stats_symbols[i]));
    if (!site || memcmp((void *)site, stats_getter_expected, sizeof(stats_getter_expected)))
      fatal_error("Unexpected RecordInfo::GetMatchStats at %p", (void *)site);
    hook_arm64(site, (uintptr_t)&pause_record_get_stats);
  }
  debugPrintf("UE4 pause stats: both getter hooks installed\n");
  match_global_registry_get_order_info =
      (void *)so_find_addr_rx(
          module,
          "_ZNK5match8registry14GlobalRegistry12GetOrderInfoE8HomeAway");
  match_global_registry_get_team_ai_info =
      (void *)so_find_addr_rx(
          module,
          "_ZNK5match8registry14GlobalRegistry13GetTeamAIInfoE8HomeAway");
  install_corner_tactics(module);
  match_team_parameter_get_role =
      (void *)so_find_addr_rx(
          module,
          "_ZNK5match5input13TeamParameter7GetRoleE7OrderNoNS0_13FormationTypeENS0_19TeamTacticsPlanKindE");
  match_order_info_get_member_id =
      (void *)so_find_addr_rx(
          module,
          "_ZNK5match8registry9OrderInfo22GetMemberIdFromOrderNoE7OrderNo");
  match_tmpdb_match_get_player =
      (void *)so_find_addr_rx(
          module, "_ZNK5tmpdb5Match9GetPlayerERK8HomeAwayRKj");
  match_cursor_is_user_control_team =
      (void *)so_find_addr_rx(module,
          "_ZNK5match8registry10CursorInfo34IsUserControlTeamWithoutOnlineUserE8HomeAwayNS0_14SupportSetting16CursorChangeTypeE");
  // Replay/GoalDemo transition hooks are intentionally disabled for now.
  // The stable UE4 path handles these screens safely; the direct trampolines
  // were the only new code executed at the crash boundary.
  (void)replay_skip;

  const char *goal_demo_update_symbol =
      "_ZN5match8GoalDemo20UpdateGoalDemo2DInfoEPKNS_8registry8RegistryEPNS1_12Screen2dInfoEPKN5cobra4game7ContextE";
  const uintptr_t goal_demo_update =
      so_find_addr(module, goal_demo_update_symbol);
  const uintptr_t goal_demo_update_runtime =
      so_find_addr_rx(module, goal_demo_update_symbol);
  static const uint32_t expected_goal_demo_update_entry[4] = {
      0xd10443ff, 0xa90b6ffc, 0xa90c67fa, 0xa90d5ff8,
  };
  if (memcmp((void *)goal_demo_update, expected_goal_demo_update_entry,
             sizeof(expected_goal_demo_update_entry)) != 0)
    fatal_error("Unexpected GoalDemo::UpdateGoalDemo2DInfo entry at %p",
                (void *)goal_demo_update);
  match_goal_demo_update_resume = goal_demo_update_runtime + 0x10;
  (void)goal_demo_update;

  // Foul/offside cutscenes use the fixed-demo flow rather than Replay. Make
  // the native eligibility gate report true and route the next controller
  // press through FixDemoManager::Skip.
  const uintptr_t demo_skip_ok = so_find_addr(
      module, "_ZNK5match8registry8MatchEnv12IsDemoSkipOkEv");
  (void)demo_skip_ok;
  const char *flow_check_skip_symbol =
      "_ZN5match4Flow16CheckSkipFixDemoEbb";
  const uintptr_t flow_check_skip =
      so_find_addr(module, flow_check_skip_symbol);
  const uintptr_t flow_check_skip_runtime =
      so_find_addr_rx(module, flow_check_skip_symbol);
  static const uint32_t expected_flow_check_skip[4] = {
      0xf81e0ff4, 0xa9017bf3, 0x39754008, 0xaa0003f3,
  };
  if (memcmp((void *)flow_check_skip, expected_flow_check_skip,
             sizeof(expected_flow_check_skip)) != 0)
    fatal_error("Unexpected Flow::CheckSkipFixDemo entry at %p",
                (void *)flow_check_skip);
  match_flow_check_skip_fix_demo_resume = flow_check_skip_runtime + 0x10;
  // Do not resolve/call FixDemoManager::Skip directly: it is a member method
  // whose manager instance is owned by Flow. The native Flow path consumes the
  // Cobra skip bit emitted by android_shim.c.
  match_fix_demo_skip = NULL;
  (void)flow_check_skip;

  const char *pause_update_symbol =
      "_ZN4menu10MatchPause23UpdatePostControlWindowEN10menusystem6Window10PAD_STATUSE";
  const uintptr_t pause_update = so_find_addr(module, pause_update_symbol);
  const uintptr_t pause_update_runtime =
      so_find_addr_rx(module, pause_update_symbol);
  static const uint32_t expected_pause_update_entry[4] = {
      0xd10143ff, 0xa9025bf7, 0xa90353f5, 0xa9047bf3,
  };
  if (memcmp((void *)pause_update, expected_pause_update_entry,
             sizeof(expected_pause_update_entry)) != 0)
    fatal_error("Unexpected MatchPause update entry at %p",
                (void *)pause_update);
  match_pause_update_resume = pause_update_runtime + 0x10;
  match_pause_pad_event_back =
      (void *)so_find_addr_rx(module, "_ZN4menu10MatchPause12PadEventBackEv");
  match_pause_choice_touch = (void *)so_find_addr_rx(module,
      "_ZN4menu22MatchTouchIconMenuBase13PadEventTouchERKN10menusystem14TouchEventInfoE");
  // Keep the native full-screen Pause frontend, but omit the three mobile
  // icons that do not belong to the Switch flow: Controls List, General
  // Settings and Sound. MatchTouchMenuInitParam then lays out the remaining
  // Game Plan, Camera and Top Menu icons normally.
  const uintptr_t pause_get_init = so_find_addr(
      module, "_ZN4menu10MatchPause12GetInitParamEv");
  patch_checked_u32(pause_get_init + 0x580, 0x96edfb7d, 0xd503201f,
                    "MatchPause operation-guide icon");
  patch_checked_u32(pause_get_init + 0x60c, 0x96edfb5a, 0xd503201f,
                    "MatchPause general-settings icon");
  patch_checked_u32(pause_get_init + 0x6bc, 0x96edfb2e, 0xd503201f,
                    "MatchPause sound icon");
  matchplan_squad_load =
      (void *)so_find_addr_rx(module,
          "_ZN9matchPlan16SquadEditUtility30LoadSquadDataFromMatchPlanDataEv");
  matchplan_squad_save =
      (void *)so_find_addr_rx(module,
          "_ZN9matchPlan16SquadEditUtility28SaveSquadDataToMatchPlanDataEv");
  matchplan_common_get_member_id = (void *)so_find_addr_rx(
      module, "_ZNK9matchPlan14CommonDataInfo11GetMemberIdE7OrderNo");
  matchplan_common_get_player_num = (void *)so_find_addr_rx(
      module, "_ZNK9matchPlan14CommonDataInfo12GetPlayerNumEv");
  matchplan_common_set_member_id = (void *)so_find_addr_rx(
      module, "_ZN9matchPlan14CommonDataInfo11SetMemberIdE7OrderNo8MemberId");
  matchplan_common_set_match_order = (void *)so_find_addr_rx(
      module, "_ZN9matchPlan14CommonDataInfo19SetMatchPlayerOrderEv");
  match_squad_data_copy_assign =
      (void *)so_find_addr_rx(module, "_ZN5tmpdb9SquadDataaSERKS0_");
  match_squad_data_get_tmpdb_player =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData14GetTmpdbPlayerERKNS_8PlayerIdE");
  live_squad_player_get_player = (void *)so_find_addr_rx(module,
      "_ZNK5tmpdb11SquadPlayer14GetTmpdbPlayerENS0_14PARAMETER_TYPEE");
  match_tmpdb_player_get_name =
      (void *)so_find_addr_rx(module, "_ZNK5tmpdb6Player7GetNameEv");
  match_tmpdb_player_get_data =
      (void *)so_find_addr_rx(
          module, "_ZNK5tmpdb10PlayerBase7GetDataEjRj");
  match_tmpdb_get_analyze_parameter =
      (void *)so_find_addr_rx(
          module,
          "_ZN5tmpdb4util19GetAnalyzeParameterERKNS_6PlayerENS0_17ANALYZE_PARA_KINDE");
  match_player_id_without_data_flag =
      (void *)so_try_find_addr_rx(
          module, "_ZN5tmpdb19DuplicationDataFlag26GetPlayerIdWithoutDataFlagEj");
  match_squad_data_get_order_no =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData15GetSquadOrderNoERKNS_8PlayerIdE");
  match_squad_data_get_member_id =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData16GetSquadMemberIdERKNS_8PlayerIdE");
  live_squad_can_reserve = (void *)so_find_addr_rx(module,
      "_ZN5tmpdb9SquadData11CanReservedE8MemberIdS1_");
  live_squad_reserve = (void *)so_find_addr_rx(module,
      "_ZN5tmpdb9SquadData23SetMemberChangeReservedE8MemberIdS1_");
  live_squad_reserved_member = (void *)so_find_addr_rx(module,
      "_ZNK5tmpdb9SquadData19GetReservedMemberIdE8MemberId");
  live_squad_reservation_info = (void *)so_find_addr_rx(module,
      "_ZNK5tmpdb9SquadData21GetChangeReservedInfoEh");
  live_squad_cancel_reservation = (void *)so_find_addr_rx(module,
      "_ZN5tmpdb9SquadData22SetChangeReserveCancelEj");
  live_gameplan_footer = (void *)so_find_addr_rx(module,
      "_ZN4menu15MyClubSquadEdit19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE");
  match_squad_data_is_starting =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData21IsExistStartingMemberERKNS_8PlayerIdE");
  match_swap_member_info_construct =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb14SwapMemberInfoC1E7OrderNo8MemberIdRKNS_8PlayerIdE");
  match_replace_squad_player =
      (void *)so_find_addr_rx(module,
          "_ZN4menu22MyClubSquadEditUtility18ReplaceSquadPlayerERN5tmpdb9SquadDataERKNS1_14SwapMemberInfoES6_");
  match_squad_data_get_tactics =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData14GetTacticsKindEv");
  match_squad_data_set_tactics =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadData14SetTacticsKindENS_5Coach11TacticsKindE");
  match_squad_data_set_formation =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadData12SetFormationENS_5Coach11TacticsKindERKNS_9FormationE");
  match_formation_copy_assign = (void *)so_find_addr_rx(
      module, "_ZN5tmpdb9FormationaSERKS0_");
  match_squad_data_get_formation =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData12GetFormationENS_5Coach11TacticsKindE");
  match_formation_get_position =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9Formation11GetPositionEhh");
  match_formation_get_role =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9Formation7GetRoleEhh");
  match_squad_data_get_player_role_position =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData21GetPlayerRolePositionE8MemberIdRKNS_8PlayerIdERKNS_5Coach11TacticsKindE");
  match_squad_data_set_player_role_position =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadData21SetPlayerRolePositionE8Position8MemberIdRKNS_5Coach11TacticsKindE");
  match_formation_set_position =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9Formation11SetPositionEhRKN4math8Vector2CEh");
  match_formation_set_role =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9Formation7SetRoleEh8Positionh");
  match_squad_data_get_team_power =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData12GetTeamPowerEv");
  match_squad_data_calc_chemistry =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb4util13CalcChemistryERKNS_9SquadDataERKNS_5Coach11TacticsKindE");
  match_squad_data_copy_construct =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadDataC2ERKS0_");
  match_squad_data_destruct =
      (void *)so_find_addr_rx(module, "_ZN5tmpdb9SquadDataD2Ev");
  match_squad_data_get_settings =
      (void *)so_find_addr_rx(module,
          "_ZNK5tmpdb9SquadData20GetMatchPlanSettingsEv");
  match_squad_data_set_settings =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadData20SetMatchPlanSettingsERKNS_17MatchPlanSettingsE");
  match_squad_data_set_captain =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadData10SetCaptainE8MemberId");
  match_squad_data_set_piece_taker =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadData16SetSetPieceTakerENS_17MatchPlanSettings13SetPieceTakerE8MemberId");
  match_squad_data_set_attacker =
      (void *)so_find_addr_rx(module,
          "_ZN5tmpdb9SquadData19SetDFOverlapSetPlayEj8MemberId");
  hook_arm64(pause_update, (uintptr_t)&pes_match_pause_update_hook);

  const char *squad_edit_update_symbol =
      "_ZN4menu15MyClubSquadEdit23UpdatePostControlWindowEN10menusystem6Window10PAD_STATUSE";
  const uintptr_t squad_edit_update =
      so_find_addr(module, squad_edit_update_symbol);
  const uintptr_t squad_edit_update_runtime =
      so_find_addr_rx(module, squad_edit_update_symbol);
  static const uint32_t expected_squad_edit_update[4] = {
      0xd10283ff, 0xa9046ffc, 0xa90567fa, 0xa9065ff8,
  };
  if (memcmp((void *)squad_edit_update, expected_squad_edit_update,
             sizeof(expected_squad_edit_update)) != 0) {
    debugPrintf("UE4 hook: MyClubSquadEdit update signature mismatch at %p; "
                "native update retained\n",
                (void *)squad_edit_update);
  } else {
    pes_match_squad_edit_update_resume = squad_edit_update_runtime + 0x10;
    hook_arm64(squad_edit_update,
               (uintptr_t)&pes_match_squad_edit_update_hook);
  }

  pause_settings_volume = (void *)so_find_addr_rx(module,
      "_ZN5sound3sys9Interface19SetGameOptionVolumeENS1_13E_OPTVOL_TYPEEf");
  pause_tmpdb_support_set_cursor_target = (void *)so_find_addr_rx(module,
      "_ZN5tmpdb15SupportSettings21SetCursorChangeTargetENS0_18SupportSettingTypeE");
  pause_registry_game_speed_set = (void *)so_find_addr_rx(module,
      "_ZN5match8registry17GameSpeedSettings12SetGameSpeedEh");
  pause_registry_game_speed_get_fps = (void *)so_find_addr_rx(module,
      "_ZNK5match8registry17GameSpeedSettings10GetGameFPSEv");
  pause_basic_status_get_pes_module_thread_fps =
      (void *)so_find_addr_rx(module,
          "_ZN5basic6Status21GetPesModuleThreadFPSEv");
  pause_registry_system_set_no_replay = (void *)so_find_addr_rx(module,
      "_ZN5match8registry14SystemSettings11SetNoReplayEb");
  pause_match_listener_set_camera_from_tmpdb = (void *)so_find_addr_rx(module,
      "_ZN9game_mode13MatchListener22SetCameraInfoFromTmpdbEb");
  const char *set_tmpdb_camera_symbol =
      "_ZN9game_mode51SetTmpdbCameraSettingsToMatchRegistryCameraSettingsEPN5match8registry14CameraSettingsERKN5tmpdb14CameraSettingsERNS4_12ResidentWorkE";
  pause_set_tmpdb_camera_original =
      (void *)so_find_addr_rx(module, set_tmpdb_camera_symbol);
  const uintptr_t set_tmpdb_camera_plt =
      (uintptr_t)module->load_base + 0x38bced0;
  const uint32_t set_tmpdb_camera_plt_words[] = {
      0x9002e310, 0xf944e211, 0x91270210, 0xd61f0220};
  if (memcmp((const void *)set_tmpdb_camera_plt,
             set_tmpdb_camera_plt_words,
             sizeof(set_tmpdb_camera_plt_words)))
    fatal_error("Unexpected camera-settings conversion PLT at %p",
                (void *)set_tmpdb_camera_plt);
  hook_arm64(set_tmpdb_camera_plt,
             (uintptr_t)&pause_set_tmpdb_camera_settings);
  const uintptr_t radar_need_disp_runtime = so_find_addr_rx(module,
      "_ZN7match2D6Screen5Radar8NeedDispEv");
  uintptr_t *radar_need_disp_slot = find_vtable_method_slot(module,
      "_ZTVN7match2D6Screen5RadarE", radar_need_disp_runtime, 26);
  if (radar_need_disp_slot) {
    *radar_need_disp_slot = (uintptr_t)&pause_radar_need_disp;
  } else {
    debugPrintf("UE4 hook: Radar::NeedDisp vtable slot not found; "
                "radar toggle remains enabled\n");
  }
  const uintptr_t radar_update_runtime = so_find_addr_rx(module,
      "_ZN7match2D6Screen5Radar6UpdateEv");
  uintptr_t *radar_update_slot = find_vtable_method_slot(module,
      "_ZTVN7match2D6Screen5RadarE", radar_update_runtime, 26);
  if (radar_update_slot) {
    pause_radar_update_original = (void *)radar_update_runtime;
    *radar_update_slot = (uintptr_t)&pause_radar_update;
  } else {
    debugPrintf("UE4 hook: Radar::Update vtable slot not found; "
                "live radar toggle remains unavailable\n");
  }
  const uintptr_t scoreboard_need_disp_runtime = so_find_addr_rx(
      module, "_ZN7match2D6Screen4Time8NeedDispEv");
  uintptr_t *scoreboard_need_disp_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen4TimeE", scoreboard_need_disp_runtime,
      64);
  if (!scoreboard_need_disp_slot)
    fatal_error("Time::NeedDisp vtable slot not found");
  match_scoreboard_need_disp_original =
      (uint32_t (*)(void *))scoreboard_need_disp_runtime;
  *scoreboard_need_disp_slot =
      (uintptr_t)&pes_match_scoreboard_need_disp;
  const uintptr_t no_replay_plt =
      (uintptr_t)module->load_base + 0x380e790;
  const uint32_t no_replay_plt_words[] = {
      0xf002e5b0, 0xf9431211, 0x91188210, 0xd61f0220};
  pause_registry_system_is_no_replay_original = (void *)so_find_addr_rx(
      module, "_ZNK5match8registry14SystemSettings10IsNoReplayEv");
  if (memcmp((const void *)no_replay_plt, no_replay_plt_words,
             sizeof(no_replay_plt_words)))
    fatal_error("Unexpected SystemSettings::IsNoReplay PLT at %p",
                (void *)no_replay_plt);
  hook_arm64(no_replay_plt,
             (uintptr_t)&pause_registry_system_is_no_replay);
  const uintptr_t stamina_disp_runtime = so_find_addr_rx(module,
      "_ZN7match2D6Screen17ModelStaminaGauge7GetDispEj");
  // Presentation-only gate. Do not install the old visibility/draw-order
  // experiments or touch player stamina calculation/consumption.
  uintptr_t *stamina_disp_slot = find_vtable_method_slot(module,
      "_ZTVN7match2D6Screen17ModelStaminaGaugeE", stamina_disp_runtime, 25);
  if (!stamina_disp_slot)
    fatal_error("Unexpected ModelStaminaGauge::GetDisp vtable layout");
  *stamina_disp_slot = (uintptr_t)&pause_stamina_disp;
  const uintptr_t pause_camera_update_runtime = so_find_addr_rx(
      module,
      "_ZN4menu28MatchPauseTouchCameraSetting23UpdatePostControlWindowEN10menusystem6Window10PAD_STATUSE");
  uintptr_t *pause_camera_update_slot = find_vtable_method_slot(
      module, "_ZTVN4menu28MatchPauseTouchCameraSettingE",
      pause_camera_update_runtime, 128);
  if (!pause_camera_update_slot) {
    debugPrintf("UE4 hook: camera-setting update vtable slot not found; "
                "camera page remains native\n");
    match_pause_camera_update_original = NULL;
  } else {
    match_pause_camera_update_original = (void *)pause_camera_update_runtime;
    *pause_camera_update_slot = (uintptr_t)&pes_match_pause_camera_update;
  }
  match_pause_camera_update_registry =
      (void *)so_find_addr_rx(module,
          "_ZN4menu28MatchPauseTouchCameraSetting14UpdateRegistryEb");
  match_pause_camera_footer =
      (void *)so_find_addr_rx(module,
          "_ZN4menu28MatchPauseTouchCameraSetting19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE");

  const char *pause_d1_symbol = "_ZN4menu10MatchPauseD1Ev";
  const char *pause_d0_symbol = "_ZN4menu10MatchPauseD0Ev";
  const uintptr_t pause_d1 = so_find_addr(module, pause_d1_symbol);
  const uintptr_t pause_d0 = so_find_addr(module, pause_d0_symbol);
  const uintptr_t pause_d1_runtime = so_find_addr_rx(module, pause_d1_symbol);
  const uintptr_t pause_d0_runtime = so_find_addr_rx(module, pause_d0_symbol);
  static const uint32_t expected_pause_destructor[4] = {
      0xa9bf7bf3, 0xd000c828, 0xf9426d08, 0xaa0003f3,
  };
  if (memcmp((void *)pause_d1, expected_pause_destructor,
             sizeof(expected_pause_destructor)) != 0 ||
      memcmp((void *)pause_d0, expected_pause_destructor,
             sizeof(expected_pause_destructor)) != 0)
    fatal_error("Unexpected MatchPause destructor entry");
  match_pause_d1_resume = pause_d1_runtime + 0x10;
  match_pause_d0_resume = pause_d0_runtime + 0x10;
  // Displaced ADRP/LDR resolves the MatchPause vtable pointer stored here.
  pes_match_pause_destructor_slot =
      (uintptr_t)module->load_virtbase + 0x95ca4d8;
  hook_arm64(pause_d1, (uintptr_t)&pes_match_pause_d1_hook);
  hook_arm64(pause_d0, (uintptr_t)&pes_match_pause_d0_hook);

  const char *result_full_symbol =
      "_ZN4menu19MatchResultMainMenuC1EPKcb";
  const char *result_half_symbol =
      "_ZN4menu27MatchResultMainMenuHalfTimeC1EPKcb";
  const uintptr_t result_full = so_find_addr(module, result_full_symbol);
  const uintptr_t result_half = so_find_addr(module, result_half_symbol);
  const uintptr_t result_full_runtime =
      so_find_addr_rx(module, result_full_symbol);
  const uintptr_t result_half_runtime =
      so_find_addr_rx(module, result_half_symbol);
  static const uint32_t expected_result_full_entry[4] = {
      0xf81d0ff6, 0xa90153f5, 0xa9027bf3, 0x2a0203f4,
  };
  static const uint32_t expected_result_half_entry[4] = {
      0xa9be53f5, 0xa9017bf3, 0x2a0203f3, 0xaa0103f4,
  };
  if (memcmp((void *)result_full, expected_result_full_entry,
             sizeof(expected_result_full_entry)) != 0 ||
      memcmp((void *)result_half, expected_result_half_entry,
             sizeof(expected_result_half_entry)) != 0)
    fatal_error("Unexpected match result constructor entry");
  match_result_full_resume = result_full_runtime + 0x10;
  match_result_half_resume = result_half_runtime + 0x10;
  match_listener_instance =
      (void **)so_find_addr_rx(module,
          "_ZN9game_mode13MatchListener11s_pInstanceE");
  match_result_exec_event_decide =
      (void *)so_find_addr_rx(module,
          "_ZN4menu19MatchResultMainMenu15ExecEventDecideERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEE");
  match_result_footer_touch =
      (void *)so_find_addr_rx(module,
          "_ZN4menu22MatchTouchIconMenuBase19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE");
  match_stats_footer_touch = (void *)so_find_addr_rx(module,
      "_ZN4menu20MatchResultTeamStats19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE");
  match_half_exec_event_decide = (void *)so_find_addr_rx(module,
      "_ZN4menu27MatchResultMainMenuHalfTime15ExecEventDecideERKN5cobra3stl12basic_stringIcNSt6__ndk111char_traitsIcEENS2_9AllocatorIcEEEE");
  match_result_control_wait = (void *)so_find_addr_rx(module,
      "_ZN10menusystem12WindowMobile20SetControlWaitMobileEb");
  hook_arm64(result_full, (uintptr_t)&pes_match_result_full_hook);
  hook_arm64(result_half, (uintptr_t)&pes_match_result_half_hook);

#ifdef DEBUG_LOG
  // Optional, read-only hardware probe for native Cup presentation. These
  // exact PLT fingerprints belong to the supported mobile v5.3.0 library;
  // an unknown revision simply runs without the probe. The direct symbols
  // remain unpatched so each wrapper can forward to the original function.
  if (!fixdemo_trophy_canary_validated) {
  const uintptr_t cup_ending_plt =
      (uintptr_t)module->load_base + 0x381e6e0;
  const uintptr_t cup_create_plt =
      (uintptr_t)module->load_base + 0x383dba0;
  static const uint32_t cup_ending_plt_expected[4] = {
      0xf002e570, 0xf942e611, 0x91172210, 0xd61f0220,
  };
  static const uint32_t cup_create_plt_expected[4] = {
      0x9002e510, 0xf9401611, 0x9100a210, 0xd61f0220,
  };
  cup_3d_probe_ending_original = (void *)so_find_addr_rx(
      module,
      "_ZN9game_mode13MatchListener15MatchEndingDemoEPKN5cobra4game7ContextE");
  cup_3d_probe_create_original = (void *)so_find_addr_rx(
      module, "_ZN12FixDemoMatch6CreateEj8HomeAway");
  if (cup_3d_probe_ending_original && cup_3d_probe_create_original &&
      !memcmp((const void *)cup_ending_plt, cup_ending_plt_expected,
              sizeof(cup_ending_plt_expected)) &&
      !memcmp((const void *)cup_create_plt, cup_create_plt_expected,
              sizeof(cup_create_plt_expected))) {
    hook_arm64(cup_ending_plt, (uintptr_t)&pes_cup_3d_probe_ending);
    hook_arm64(cup_create_plt, (uintptr_t)&pes_cup_3d_probe_create);
    debugPrintf("cup-3d-probe: native ending hooks ready (read-only)\n");
  } else {
    debugPrintf("cup-3d-probe: unsupported native ending signature; "
                "hooks skipped\n");
  }
  const uintptr_t cup_result_create_plt =
      (uintptr_t)module->load_base + 0x39040c0;
  static const uint32_t cup_result_create_plt_expected[4] = {
      0x9002e1f0, 0xf9415e11, 0x910ae210, 0xd61f0220,
  };
  cup_3d_probe_result_create_original = (void *)so_find_addr_rx(
      module, "_ZN13FixDemoResult6CreateEj8HomeAway");
  if (cup_3d_probe_result_create_original &&
      !memcmp((const void *)cup_result_create_plt,
              cup_result_create_plt_expected,
              sizeof(cup_result_create_plt_expected))) {
    hook_arm64(cup_result_create_plt,
               (uintptr_t)&pes_cup_3d_probe_result_create);
    debugPrintf("cup-3d-probe: native result hook ready (read-only)\n");
  } else {
    debugPrintf("cup-3d-probe: unsupported native result signature; "
                "hook skipped\n");
  }
  }
#endif

  const uintptr_t result_update_runtime = so_find_addr_rx(
      module, "_ZN4menu19MatchResultMainMenu22UpdatePreControlWindowEv");
  const uintptr_t result_vtable =
      so_find_addr(module, "_ZTVN4menu19MatchResultMainMenuE");
  uintptr_t *result_update_slot = NULL;
  for (uint32_t index = 2; index < 128; index++) {
    uintptr_t *slot =
        (uintptr_t *)(result_vtable + index * sizeof(uintptr_t));
    if (*slot == result_update_runtime) {
      result_update_slot = slot;
      break;
    }
  }
  if (!result_update_slot)
    fatal_error("MatchResultMainMenu update vtable slot not found");
  match_result_update_original = (void *)result_update_runtime;
  *result_update_slot = (uintptr_t)&pes_match_result_update;

  const char *team_stats_update_symbol =
      "_ZN4menu20MatchResultTeamStats22UpdatePreControlWindowEv";
  const uintptr_t team_stats_update =
      so_find_addr(module, team_stats_update_symbol);
  const uintptr_t stats_init_runtime = so_find_addr_rx(module,
      "_ZN4menu20MatchResultTeamStats10InitMobileEv");
  const uintptr_t stats_vtable = so_find_addr(module,
      "_ZTVN4menu20MatchResultTeamStatsE");
  uintptr_t *stats_init_slot = NULL;
  for (uint32_t i = 2; i < 128; ++i) {
    uintptr_t *slot = (uintptr_t *)(stats_vtable + i * sizeof(uintptr_t));
    if (*slot == stats_init_runtime) { stats_init_slot = slot; break; }
  }
  if (!stats_init_slot) fatal_error("MatchResultTeamStats InitMobile slot not found");
  match_stats_init_original = (void *)stats_init_runtime;
  *stats_init_slot = (uintptr_t)&pes_match_stats_init;
  const uintptr_t team_stats_update_runtime =
      so_find_addr_rx(module, team_stats_update_symbol);
  static const uint32_t expected_team_stats_update[4] = {
      0xf81e0ff4, 0xa9017bf3, 0xaa0003f3, 0x96efd8f7,
  };
  if (memcmp((void *)team_stats_update, expected_team_stats_update,
             sizeof(expected_team_stats_update)) != 0)
    fatal_error("Unexpected MatchResultTeamStats update entry at %p",
                (void *)team_stats_update);
  pes_match_team_stats_update_resume = team_stats_update_runtime + 0x10;
  pes_match_team_stats_debug_aging_get_state = so_find_addr_rx(
      module, "_ZN3sys15DebugAgingState13GetAgingStateEv");
  hook_arm64(team_stats_update,
             (uintptr_t)&pes_match_team_stats_update_hook);

  const char *result_half_update_symbol =
      "_ZN4menu27MatchResultMainMenuHalfTime22UpdatePreControlWindowEv";
  const uintptr_t result_half_update =
      so_find_addr(module, result_half_update_symbol);
  const uintptr_t result_half_update_runtime =
      so_find_addr_rx(module, result_half_update_symbol);
  static const uint32_t expected_result_half_update[4] = {
      0xd10103ff, 0xf90013f4, 0xa9037bf3, 0xaa0003f3,
  };
  if (memcmp((void *)result_half_update, expected_result_half_update,
             sizeof(expected_result_half_update)) != 0)
    fatal_error("Unexpected half-time result update entry at %p",
                (void *)result_half_update);
  match_result_half_update_resume = result_half_update_runtime + 0x10;
  hook_arm64(result_half_update,
             (uintptr_t)&pes_match_result_half_update_hook);

  // The full result screen is intentionally tile-free. Half-time retains
  // only the native Game Plan tile; B is handled by the result controller
  // route and returns to the Top Menu.
  const uintptr_t full_result_init = so_find_addr(
      module, "_ZN4menu19MatchResultMainMenu12GetInitParamEv");
  static const uintptr_t full_result_icon_offsets[] = {
      0xe0, 0x134, 0x18c, 0x1e4, 0x238, 0x28c,
  };
  static const uint32_t full_result_icon_bl[] = {
      0x96ede1da, 0x96ede1c5, 0x96ede1af,
      0x96ede199, 0x96ede184, 0x96ede16f,
  };
  for (uint32_t i = 0; i < sizeof(full_result_icon_offsets) /
                              sizeof(full_result_icon_offsets[0]); i++)
    patch_checked_u32(full_result_init + full_result_icon_offsets[i],
                      full_result_icon_bl[i], 0xd503201f,
                      "full result tile removal");

  const uintptr_t half_result_init = so_find_addr(
      module, "_ZN4menu27MatchResultMainMenuHalfTime12GetInitParamEv");
  static const uintptr_t half_result_icon_offsets[] = {
      0x1e8, 0x23c, 0x294, 0x2e8, 0x33c,
  };
  static const uint32_t half_result_icon_bl[] = {
      0x96eddd8f, 0x96eddd7a, 0x96eddd64,
      0x96eddd4f, 0x96eddd3a,
  };
  for (uint32_t i = 0; i < sizeof(half_result_icon_offsets) /
                              sizeof(half_result_icon_offsets[0]); i++)
    patch_checked_u32(half_result_init + half_result_icon_offsets[i],
                      half_result_icon_bl[i], 0xd503201f,
                      "half result tile removal");

  const char *tutorial_guide_update_symbol =
      "_ZN4menu18MatchTutorialGuide22UpdatePreControlWindowEv";
  const uintptr_t tutorial_guide_update =
      so_find_addr(module, tutorial_guide_update_symbol);
  const uintptr_t tutorial_guide_update_runtime =
      so_find_addr_rx(module, tutorial_guide_update_symbol);
  static const uint32_t expected_tutorial_guide_update[4] = {
      0xd10183ff, 0xa90453f5, 0xa9057bf3, 0xb9424808,
  };
  if (memcmp((void *)tutorial_guide_update,
             expected_tutorial_guide_update,
             sizeof(expected_tutorial_guide_update)) != 0)
    fatal_error("Unexpected MatchTutorialGuide update entry at %p",
                (void *)tutorial_guide_update);
  match_tutorial_guide_update_resume = tutorial_guide_update_runtime + 0x10;
  hook_arm64(tutorial_guide_update,
             (uintptr_t)&pes_match_tutorial_guide_update_hook);

  // First-use set-play/penalty help is owned by a separate in-match window.
  // Its native footer becomes active only on the final tutorial scene; use
  // that exact state for both the A helper lifetime and the Play dispatch.
  const char *inmatch_tutorial_update_symbol =
      "_ZN7match2D6Screen23TutorialInMatchTutorial22UpdatePreControlWindowEv";
  const char *inmatch_tutorial_footer_symbol =
      "_ZN7match2D6Screen23TutorialInMatchTutorial19PadEventFooterTouchEN10menusystem17MOBILE_FOOTER_KEYE";
  const uintptr_t inmatch_tutorial_update_runtime =
      so_find_addr_rx(module, inmatch_tutorial_update_symbol);
  const uintptr_t inmatch_tutorial_footer_runtime =
      so_find_addr_rx(module, inmatch_tutorial_footer_symbol);
  uintptr_t *inmatch_tutorial_update_slot = find_vtable_method_slot(
      module, "_ZTVN7match2D6Screen23TutorialInMatchTutorialE",
      inmatch_tutorial_update_runtime, 128);
  if (!inmatch_tutorial_update_slot)
    fatal_error("TutorialInMatchTutorial update vtable slot not found");
  match_inmatch_tutorial_update_original =
      (void *)inmatch_tutorial_update_runtime;
  match_inmatch_tutorial_footer_touch =
      (void *)inmatch_tutorial_footer_runtime;
  match_inmatch_tutorial_is_explaining =
      (void *)so_find_addr_rx(
          module,
          "_ZN7match2D6Screen23TutorialInMatchTutorial12IsExplainingEv");
  match_window_get_pad_key_active =
      (void *)so_find_addr_rx(
          module,
          "_ZN10menusystem6Window15GetPadKeyActiveENS_12WindowPadKey7PAD_KEYE");
  if (!match_inmatch_tutorial_footer_touch ||
      !match_inmatch_tutorial_is_explaining ||
      !match_window_get_pad_key_active)
    fatal_error("TutorialInMatchTutorial native footer route not found");
  *inmatch_tutorial_update_slot =
      (uintptr_t)&pes_match_inmatch_tutorial_update;
  debugPrintf("UE4 input: replay=%p pause=%p destructor=%p/%p "
              "result=%p/%p halfUpdate=%p\n",
              (void *)replay_skip_runtime, (void *)pause_update_runtime,
              (void *)pause_d1_runtime, (void *)pause_d0_runtime,
              (void *)result_full_runtime, (void *)result_half_runtime,
              (void *)result_half_update_runtime);

  // VirtualPad::NeedDisp also gates ScreenTap updates in this mobile build.
  // Returning false hid the graphics but stopped the offense/defense heartbeat
  // and therefore disabled every synthetic controller touch. Keep it enabled;
  // visual-only hiding must be implemented later through alpha/render state.
  const char *virtual_pad_need_disp_symbol =
      "_ZN7match2D6Screen10VirtualPad8NeedDispEv";
  const uintptr_t virtual_pad_need_disp =
      so_find_addr(module, virtual_pad_need_disp_symbol);
  static const uint32_t expected_virtual_pad_need_disp[2] = {
      0x320003e0, // orr w0, wzr, #1
      0xd65f03c0, // ret
  };
  if (memcmp((void *)virtual_pad_need_disp,
             expected_virtual_pad_need_disp,
             sizeof(expected_virtual_pad_need_disp)) != 0)
    fatal_error("Unexpected VirtualPad::NeedDisp bytes at %p",
                (void *)virtual_pad_need_disp);
  debugPrintf("UE4 input: stock virtual pad retained at %p for ScreenTap "
              "controller routing\n",
              (void *)virtual_pad_need_disp);

  // Do not force SetVisible(false): that also disables the ButtonObject state
  // needed by the synthetic controller touches. Wrap UpdateInfo instead and
  // tint its two movement and four action clips to 2% alpha after the stock
  // routine has made them visible.
  const char *virtual_pad_update_symbol =
      "_ZN7match2D6Screen10VirtualPad10UpdateInfoEv";
  const uintptr_t virtual_pad_update =
      so_find_addr(module, virtual_pad_update_symbol);
  const uintptr_t virtual_pad_update_runtime =
      so_find_addr_rx(module, virtual_pad_update_symbol);
  static const uint32_t expected_virtual_pad_update[4] = {
      0xd10383ff, // sub sp, sp, #0xe0
      0xfd0033ea, // str d10, [sp, #96]
      0x6d0723e9, // stp d9, d8, [sp, #112]
      0xa9086ffc, // stp x28, x27, [sp, #128]
  };
  if (memcmp((const void *)virtual_pad_update, expected_virtual_pad_update,
             sizeof(expected_virtual_pad_update)) != 0)
    fatal_error("Unexpected VirtualPad::UpdateInfo bytes at %p",
                (void *)virtual_pad_update);
  virtual_pad_set_color =
      (void *)so_find_addr_rx(module,
                             "_ZN5flash9MovieClip8SetColorEffff");
  pes_virtual_pad_update_resume = virtual_pad_update_runtime + 0x10;
  hook_arm64(virtual_pad_update, (uintptr_t)&pes_virtual_pad_update_info);
  debugPrintf("UE4 input: virtual pad clips retained and tinted to 2%% alpha "
              "at %p; ScreenTap state remains interactive\n",
              (void *)virtual_pad_update);

  // PES consumes Android/UE gamepad events before they reach gameplay. Inject
  // Switch input into cobra::game::Pad after its clear/touch phase instead, so
  // the game's own edge/repeat logic and context-sensitive actions remain
  // authoritative while the mobile touch overlay stays enabled.
  const char *pad_update_symbol = "_ZN5cobra4game3Pad6UpdateEv";
  const uintptr_t pad_update_backing =
      so_find_addr(module, pad_update_symbol);
  const uintptr_t pad_update_runtime =
      so_find_addr_rx(module, pad_update_symbol);
  uint32_t *pad_hook = (uint32_t *)(pad_update_backing + 0xd4);
  static const uint32_t expected_pad_words[4] = {
      0x2941a66b, // ldp w11, w9, [x19, #12]
      0xaa1f03e8, // mov x8, xzr
      0x9100826a, // add x10, x19, #0x20
      0x0a2b012c, // bic w12, w9, w11
  };
  if (memcmp(pad_hook, expected_pad_words, sizeof(expected_pad_words)) != 0)
    fatal_error("Unexpected cobra::Pad::Update hook bytes at %p",
                (void *)pad_hook);
  cobra_pad_update_resume = pad_update_runtime + 0xe4;
  hook_arm64((uintptr_t)pad_hook, (uintptr_t)&cobra_pad_update_hook);
  debugPrintf("UE4 hook: cobra Pad::Update backing=%p runtime=%p hook=%p "
              "resume=%p\n",
              (void *)pad_update_backing, (void *)pad_update_runtime,
              cobra_pad_update_hook, (void *)cobra_pad_update_resume);

  // Reconnect the mobile cursor to the real-pad route. These two functions are
  // fully replaced, so no displaced instructions need to be replayed.
  const char *cursor_set_pad_symbol =
      "_ZN5match8registry10CursorData8SetPadNoEj";
  const uintptr_t cursor_set_pad_backing =
      so_find_addr(module, cursor_set_pad_symbol);
  const uintptr_t cursor_set_pad_runtime =
      so_find_addr_rx(module, cursor_set_pad_symbol);
  static const uint32_t expected_cursor_words[4] = {
      0x7100003f, // cmp w1, #0
      0x5a9f03e8, // csetm w8, ne
      0xb9001008, // str w8, [x0, #16]
      0xd65f03c0, // ret
  };
  if (memcmp((void *)cursor_set_pad_backing, expected_cursor_words,
             sizeof(expected_cursor_words)) != 0)
    fatal_error("Unexpected CursorData::SetPadNo hook bytes at %p",
                (void *)cursor_set_pad_backing);
  hook_arm64(cursor_set_pad_backing, (uintptr_t)&pes_cursor_set_pad_no);
  debugPrintf("UE4 hook: CursorData::SetPadNo backing=%p runtime=%p "
              "replacement=%p\n",
              (void *)cursor_set_pad_backing, (void *)cursor_set_pad_runtime,
              pes_cursor_set_pad_no);

  const char *real_pad_enable_symbol =
      "_ZN5match8registry8PadInput18SetRealPadIsEnableEjb";
  const uintptr_t real_pad_enable_backing =
      so_find_addr(module, real_pad_enable_symbol);
  const uintptr_t real_pad_enable_runtime =
      so_find_addr_rx(module, real_pad_enable_symbol);
  static const uint32_t expected_enable_words[4] = {
      0x71001c3f, // cmp w1, #7
      0x540000c8, // b.hi return
      0x528d940a, // mov w10, #0x6ca0
      0x12000048, // and w8, w2, #1
  };
  if (memcmp((void *)real_pad_enable_backing, expected_enable_words,
             sizeof(expected_enable_words)) != 0)
    fatal_error("Unexpected PadInput::SetRealPadIsEnable hook bytes at %p",
                (void *)real_pad_enable_backing);
  hook_arm64(real_pad_enable_backing,
             (uintptr_t)&pes_set_real_pad_is_enable);
  debugPrintf("UE4 hook: PadInput::SetRealPadIsEnable backing=%p runtime=%p "
              "replacement=%p\n",
              (void *)real_pad_enable_backing,
              (void *)real_pad_enable_runtime, pes_set_real_pad_is_enable);

  // Let CRI's switcher select AAudio through its normal initialization path.
  // Its success-only warning deadlocks inside this Android-free runtime, so
  // skip that notification while leaving loader failures and SLES fallback
  // untouched.
  // NOTE: the actual criNcv_EnableAAudio_ANDROID(1) call is deferred to
  // ue4_hooks_post_finalize() because the SO code memory is not yet
  // executable at this point (load_base is RW heap; svcMapProcessCodeMemory
  // runs later in so_finalize).  Calling through a heap pointer would crash
  // on real Switch hardware even though Ryujinx tolerates it.
  const uintptr_t aaudio_loader_open = so_find_addr(
      module, "_ZN26criNcvAndroidAAudio_Loader4openEv");
  patch_checked_u32(aaudio_loader_open + 0x42c, 0x96ea80ceu, 0xd503201fu,
                    "AAudio loader success notification");
  aaudio_shim_set_game_state_diagnostics(
      (const uint8_t *)so_try_find_addr_rx(
          module, "_ZN5sound3sys9Interface10m_InitFlagE"),
      (const void *const *)so_try_find_addr_rx(
          module, "_ZN5sound3sys9Interface7m_pFileE"),
      (const uint8_t *)so_try_find_addr_rx(
          module, "_ZN5sound3sys4Load10m_InitFlagE"),
      (const uint8_t *)so_try_find_addr_rx(
          module, "_ZN5sound3sys4load7Manager10m_InitFlagE"),
      (const uint8_t *)so_try_find_addr_rx(
          module, "_ZN5sound3sys12MusicManager15m_IsInitializedE"),
      (const uint64_t *)so_try_find_addr_rx(
          module, "_ZN5sound3sys12MusicManager6m_hCueE"));
  custom_playlist_native_install(module);
  sound_file_binder_get_instance =
      (void *)so_try_find_addr_rx(
          module, "_ZN3sys10FileBinder11GetInstanceEv");
  sound_file_binder_attach_sound_cpk =
      (void *)so_try_find_addr_rx(
          module, "_ZN3sys10FileBinder14AttachSoundCpkEv");
  sound_file_binder_is_ready =
      (void *)so_try_find_addr_rx(module,
                             "_ZN3sys10FileBinder7IsReadyEv");

  int commentary_hooks_ok = 1;
  const uintptr_t commentary_acb_root =
      (uintptr_t)module->load_base + 0x820f8b7;
  static const char expected_commentary_acb_root[] = "cpk_snd/xxx";
  static const char english_commentary_acb_root[] = "cpk_snd/eng";
  if (memcmp((const void *)commentary_acb_root,
             expected_commentary_acb_root,
             sizeof(expected_commentary_acb_root)) != 0) {
    debugPrintf("WARNING: unexpected commentary ACB root at %p, "
                "skipping commentary hooks\n",
                (void *)commentary_acb_root);
    commentary_hooks_ok = 0;
  } else {
    memcpy((void *)commentary_acb_root, english_commentary_acb_root,
           sizeof(english_commentary_acb_root));
  }

  const uintptr_t sound_language_plt =
      (uintptr_t)module->load_base + 0x38083d0;
  const uintptr_t sound_language_name_plt =
      (uintptr_t)module->load_base + 0x390fd50;
  const uintptr_t sound_language_string3_plt =
      (uintptr_t)module->load_base + 0x37e7050;
  const uintptr_t use_commentary_plt =
      (uintptr_t)module->load_base + 0x38f63e0;
  static const uint32_t expected_sound_language_plt[4] = {
      0xd002e5d0, 0xf9422211, 0x91110210, 0xd61f0220,
  };
  static const uint32_t expected_sound_language_name_plt[4] = {
      0xf002e1b0, 0xf9408211, 0x91040210, 0xd61f0220,
  };
  static const uint32_t expected_sound_language_string3_plt[4] = {
      0xd002e650, 0xf9454211, 0x912a0210, 0xd61f0220,
  };
  static const uint32_t expected_use_commentary_plt[4] = {
      0xf002e210, 0xf9422611, 0x91112210, 0xd61f0220,
  };
  if (!commentary_hooks_ok ||
      memcmp((const void *)sound_language_plt,
             expected_sound_language_plt,
             sizeof(expected_sound_language_plt)) != 0 ||
      memcmp((const void *)sound_language_name_plt,
             expected_sound_language_name_plt,
             sizeof(expected_sound_language_name_plt)) != 0 ||
      memcmp((const void *)sound_language_string3_plt,
             expected_sound_language_string3_plt,
             sizeof(expected_sound_language_string3_plt)) != 0 ||
      memcmp((const void *)use_commentary_plt,
             expected_use_commentary_plt,
             sizeof(expected_use_commentary_plt)) != 0) {
    debugPrintf("WARNING: commentary language PLT mismatch, "
                "skipping commentary hooks\n");
    commentary_hooks_ok = 0;
  } else {
    hook_arm64(sound_language_plt,
               (uintptr_t)&pes_sound_language_english);
    hook_arm64(sound_language_name_plt,
               (uintptr_t)&pes_sound_language_name_english);
    hook_arm64(sound_language_string3_plt,
               (uintptr_t)&pes_sound_language_string3_english);
    hook_arm64(use_commentary_plt,
               (uintptr_t)&pes_use_commentary_enabled);
    debugPrintf("UE4 hook: commentary root=cpk_snd/eng language=eng enabled=1 "
                "at %p/%p/%p/%p/%p\n",
                (void *)commentary_acb_root, (void *)sound_language_plt,
                (void *)sound_language_name_plt,
                (void *)sound_language_string3_plt,
                (void *)use_commentary_plt);
  }
  /* These four PLT entries are audited against the supported v5.3.0 ELF.
   * Calling the unmodified symbol bodies avoids recursion through the PLT. */
  const uintptr_t team_name_label_plt = (uintptr_t)module->load_base + 0x3935a10;
  const uintptr_t mount_data_plt = (uintptr_t)module->load_base + 0x3890f90;
  const uintptr_t unmount_data_plt = (uintptr_t)module->load_base + 0x38b9900;
  const uintptr_t hca_decode_header_plt = (uintptr_t)module->load_base + 0x382fd10;
  static const uint32_t expected_team_name_label_plt[4] = {
      0xf002e110, 0xf947b211, 0x913d8210, 0xd61f0220,
  };
  static const uint32_t expected_mount_data_plt[4] = {
      0xd002e3b0, 0xf9451211, 0x91288210, 0xd61f0220,
  };
  static const uint32_t expected_unmount_data_plt[4] = {
      0xb002e310, 0xf9476e11, 0x913b6210, 0xd61f0220,
  };
  static const uint32_t expected_hca_decode_header_plt[4] = {
      0xf002e530, 0xf9407211, 0x91038210, 0xd61f0220,
  };
  if (commentary_hooks_ok &&
      !memcmp((void *)team_name_label_plt, expected_team_name_label_plt, 16) &&
      !memcmp((void *)mount_data_plt, expected_mount_data_plt, 16) &&
      !memcmp((void *)unmount_data_plt, expected_unmount_data_plt, 16) &&
      !memcmp((void *)hca_decode_header_plt, expected_hca_decode_header_plt, 16)) {
    sound_team_name_label_original = (void *)so_find_addr_rx(module,
        "_ZNK5sound3app11ai_selector30DataLabelDBCreatorUnitTeamName19CreateTeamNameLabelEPcRKjRK8HomeAwayS5_bbRKNS1_12TeamNameTypeES5_");
    sound_mount_data_original = (void *)so_find_addr_rx(module,
        "_ZN2KS8CInfBase9MountDataEPvjS1_PKcttPs");
    sound_unmount_data_original = (void *)so_find_addr_rx(module,
        "_ZN2KS8CInfBase11UnmountDataEs");
    sound_hca_decode_header_original = (void *)so_find_addr_rx(module,
        "HCADecoder_DecodeHeader");
    sound_hca_set_decryption_table = (void *)so_find_addr_rx(module,
        "HCADecoder_SetDecryptionTable");
    const ExhibitionTeamCatalogEntry *indonesia = exhibition_team_catalog_find(5750u);
    team_commentary_indonesia_slot = indonesia &&
        indonesia->physical_team_id == 1164u &&
        exhibition_team_catalog_logical(1164u) == 5750u;
#if PES_PLAYER_MIGRATION_CANARY
    player_commentary_enabled = player_commentary_catalog_active(
        (const char *)exhibition_player_migration_build_id);
#endif
    hook_arm64(team_name_label_plt, (uintptr_t)&pes_sound_team_name_label);
    hook_arm64(mount_data_plt, (uintptr_t)&pes_sound_mount_data);
    hook_arm64(unmount_data_plt, (uintptr_t)&pes_sound_unmount_data);
    hook_arm64(hca_decode_header_plt, (uintptr_t)&pes_sound_decode_hca_header);
    debugPrintf("sound: Indonesia commentary identity=%u optional delta=%s\n",
        team_commentary_indonesia_slot, "Commentary/indonesia.nxcp");
    debugPrintf("sound: player commentary catalog=%u optional delta=%s\n",
        player_commentary_enabled, "Commentary/players-v53.nxcp");
    player_commentary_roster_install(module);
  } else {
    debugPrintf("WARNING: team commentary PLT mismatch; hooks skipped\n");
  }
  debugPrintf("loose-cpk: mode=%s\n",
              loose_enabled == 2 ? "fast-validated full loose package (24 CPKs)" :
              loose_enabled == 1 ? "fast-validated loose canary (dt200/dt241)" :
                                   "original OBB");
  /* Manager blends reviewed PCM into the existing output buffer and has no
   * dependency on the optional native HCA commentary decoder hooks. */
  manager_league_audio_native_install(module,fixdemo_trophy_verified_elf_sha256);
  /* Both adapters must pass every ABI check before the first patch. A
   * rejected canary retains the ordinary native result and prop factories. */
  if (fixdemo_trophy_canary_validated) {
    const int props_ready = fixdemo_trophy_props_prepare(module);
    const int ending_ready = props_ready && fixdemo_trophy_result_prepare(module);
    if (props_ready && ending_ready) {
      if (sound_hca_decode_header_original && sound_hca_set_decryption_table)
        fixdemo_trophy_audio_install(module);
      else fixdemo_trophy_note("music-codec-hook-unavailable ceremony-retained");
      if (weather_scene_installed && fixdemo_trophy_sparks_prepare(module))
        fixdemo_trophy_note("sparks-optional authored-podium-field ABI-bound");
      else fixdemo_trophy_note("sparks-unavailable optional-ABI-or-world-tick");
      fixdemo_trophy_props_commit();
      fixdemo_trophy_result_commit();
      fixdemo_trophy_status("enabled: final-only trophy production runtime");
    } else {
      fixdemo_trophy_canary_validated = 0;
      fixdemo_trophy_status(props_ready ?
          "disabled: ending ABI preflight; no trophy patches installed" :
          "disabled: prop ABI preflight; no trophy patches installed");
    }
  }
  sound_cri_bind_cpk_original =
      (void *)so_find_addr_rx(module, "criFsBinder_BindCpk");
#ifndef DEBUG_LOG
  const uintptr_t loose_bind_plt = (uintptr_t)module->load_base + 0x3860390;
  static const uint32_t expected_loose_bind_plt[4] = {
      0xd002e470, 0xf9421211, 0x91108210, 0xd61f0220,
  };
  if (memcmp((const void *)loose_bind_plt, expected_loose_bind_plt,
             sizeof(expected_loose_bind_plt)))
    fatal_error("Unexpected loose CPK binder PLT entry");
  hook_arm64(loose_bind_plt, (uintptr_t)&pes_runtime_cri_bind_cpk);
#endif
#ifdef DEBUG_LOG
  sound_cinf_play_original =
      (void *)so_find_addr_rx(module,
                              "_ZN2KS8CInfBase4PlayERK13_ks_play_infoPy");
  sound_music_set_event_original =
      (void *)so_find_addr_rx(
          module, "_ZN5sound3sys12MusicManager10SetEventIdEi");
  sound_file_is_exist_original =
      (void *)so_find_addr_rx(module, "_ZN3sys4File7IsExistEPKc");
  sound_set_game_option_volume_original =
      (void *)so_find_addr_rx(
          module,
          "_ZN5sound3sys9Interface19SetGameOptionVolumeENS1_13E_OPTVOL_TYPEEf");
  sound_set_category_volume_original =
      mini_presentation_category_hook_owned(module)
          ? mini_presentation_category_filter
          : (void *)so_find_addr_rx(
              module, "_ZN2KS8CInfBase17SetCategoryVolumeEPKcf");
  sound_get_category_volume =
      (void *)so_find_addr_rx(module,
                              "criAtomExCategory_GetVolumeByName");
  sound_get_category_total_volume =
      (void *)so_find_addr_rx(module,
                              "criAtomExCategory_GetTotalVolumeByName");
  const uintptr_t cinf_play_plt = (uintptr_t)module->load_base + 0x382c5c0;
  const uintptr_t music_set_event_plt =
      (uintptr_t)module->load_base + 0x38dac90;
  const uintptr_t file_is_exist_plt =
      (uintptr_t)module->load_base + 0x390dc40;
  const uintptr_t set_game_option_volume_plt =
      (uintptr_t)module->load_base + 0x38c6dd0;
  const uintptr_t set_category_volume_plt =
      (uintptr_t)module->load_base + 0x37e3c10;
  const uintptr_t cri_bind_cpk_plt =
      (uintptr_t)module->load_base + 0x3860390;
  static const uint32_t expected_cinf_play_plt[4] = {
      0x9002e550, 0xf9429e11, 0x9114e210, 0xd61f0220,
  };
  static const uint32_t expected_music_set_event_plt[4] = {
      0xb002e290, 0xf9445211, 0x91228210, 0xd61f0220,
  };
  static const uint32_t expected_file_is_exist_plt[4] = {
      0x9002e1d0, 0xf9403e11, 0x9101e210, 0xd61f0220,
  };
  static const uint32_t expected_set_game_option_volume_plt[4] = {
      0xf002e2d0, 0xf944a211, 0x91250210, 0xd61f0220,
  };
  static const uint32_t expected_set_category_volume_plt[4] = {
      0xb002e670, 0xf9403211, 0x91018210, 0xd61f0220,
  };
  static const uint32_t expected_cri_bind_cpk_plt[4] = {
      0xd002e470, 0xf9421211, 0x91108210, 0xd61f0220,
  };
  if (memcmp((const void *)cinf_play_plt, expected_cinf_play_plt,
              sizeof(expected_cinf_play_plt)) != 0 ||
      memcmp((const void *)music_set_event_plt,
             expected_music_set_event_plt,
             sizeof(expected_music_set_event_plt)) != 0 ||
      memcmp((const void *)file_is_exist_plt, expected_file_is_exist_plt,
             sizeof(expected_file_is_exist_plt)) != 0 ||
      memcmp((const void *)set_game_option_volume_plt,
             expected_set_game_option_volume_plt,
             sizeof(expected_set_game_option_volume_plt)) != 0 ||
      (!mini_presentation_category_hook_owned(module) &&
       memcmp((const void *)set_category_volume_plt,
              expected_set_category_volume_plt,
              sizeof(expected_set_category_volume_plt)) != 0) ||
      memcmp((const void *)cri_bind_cpk_plt,
             expected_cri_bind_cpk_plt,
             sizeof(expected_cri_bind_cpk_plt)) != 0)
    fatal_error("Unexpected sound diagnostic PLT entries");
  hook_arm64(cinf_play_plt, (uintptr_t)&pes_sound_cinf_play_diagnostic);
  hook_arm64(music_set_event_plt,
             (uintptr_t)&pes_sound_music_set_event_diagnostic);
  hook_arm64(file_is_exist_plt,
             (uintptr_t)&pes_sound_file_is_exist_diagnostic);
  hook_arm64(set_game_option_volume_plt,
             (uintptr_t)&pes_sound_set_game_option_volume_diagnostic);
  hook_arm64(set_category_volume_plt,
             (uintptr_t)&pes_sound_set_category_volume_diagnostic);
  hook_arm64(cri_bind_cpk_plt,
             (uintptr_t)&pes_sound_cri_bind_cpk_diagnostic);
  debugPrintf("UE4 hook: sound diagnostics Play=%p SetEventId=%p "
              "MountData=%p IsExist=%p OptionVolume=%p CategoryVolume=%p "
              "BindCpk=%p\n",
              (void *)cinf_play_plt, (void *)music_set_event_plt,
              (void *)mount_data_plt, (void *)file_is_exist_plt,
              (void *)set_game_option_volume_plt,
              (void *)set_category_volume_plt, (void *)cri_bind_cpk_plt);
#endif
  debugPrintf("UE4 hook: CRI AAudio loader=%p success-notify=nop "
              "(enable deferred to post-finalize)\n",
              (void *)aaudio_loader_open);
}

void ue4_hooks_post_finalize(so_module *module) {
  // Now that so_finalize has mapped the SO into executable code memory,
  // it is safe to call functions inside the SO through load_virtbase (RX)
  // addresses.  Calling through load_base (RW heap) would fault on real
  // Switch hardware because the heap is marked No-eXecute.
  const uintptr_t aaudio_enable_rx =
      so_find_addr_rx(module, "criNcv_EnableAAudio_ANDROID");
  debugPrintf("UE4 post-finalize: criNcv_EnableAAudio_ANDROID at %p\n",
              (void *)aaudio_enable_rx);
  ((void (*)(uint32_t))aaudio_enable_rx)(1);
  debugPrintf("UE4 post-finalize: AAudio enabled\n");
}
