/* Synthetic native boundaries for the real office entry and save lifecycle. */
#include <stdlib.h>
#define debugPrintf(...) ((void)0)
#define PREMATCH_FORMATION_PRESET_COUNT 18u
enum { PES_VIRTUAL_CURSOR_NONE=0, MAIN_MENU_2P_TRANSITION_NONE=0, MANAGER_PLAN_MEMBER_MARKER=0x4d,
       MANAGER_PLAN_MEMBER_VERSION=1, MANAGER_LEAGUE_CURRENT_PLAN_SLOT=3 };
typedef struct {
  uint32_t key[40][4], count, order[40], member[40], tactics;
  TmpdbFormationValue formation[2];
  TmpdbMatchPlanSettingsValue settings;
} TestOfficeSquad;
static TestOfficeSquad squads[2];
static PrematchGameplanSide exhibition_gameplan_sides[2];
static uint32_t exhibition_gameplan_custom_action[2],exhibition_gameplan_raw_buttons[2];
static int32_t exhibition_gameplan_raw_axis_x[2],exhibition_gameplan_raw_axis_y[2];
static uint64_t exhibition_gameplan_portrait_retry_tick[2];
static void *live_gameplan_window;
static uint32_t exhibition_gameplan_custom_active,exhibition_plan_ready;
static uint32_t exhibition_hub_squad_state,main_menu_2p_prematch_hub_input_pending;
static uint64_t exhibition_hub_preview_selection[2];
static uint32_t main_menu_2p_prematch_hub_active,main_menu_2p_prematch_lineup_count[2];
static uint32_t main_menu_2p_transition_active,main_menu_2p_transition_kind,main_menu_controller_active;
static uint32_t local_rematch_booting;
static uint32_t main_menu_2p_prematch_hub_input_armed[2],main_menu_2p_prematch_hub_page_focus;
static uint32_t local_rematch_handoff_cover,virtual_cursor_context;
static uint32_t live_gameplan_open_requested,live_substitution_locked[2][40];
static uint32_t match_gameplan_pause_route,match_pause_seen_tick,match_gameplan_seen_tick;
static uint32_t live_gameplan_returning_to_pause,match_result_top_menu_confirm;
static uint64_t pause_editor_transition_tick;
static uint32_t main_menu_2p_selector_postbootstrap_host;
static uint32_t exhibition_home_team_id,exhibition_away_team_id,exhibition_cpu_level_value;
static uint32_t master_league_plan_restore_pending,manager_league_plan_restore_pending;
static uint32_t crypt_key=0x12345678,nonce,loads,closes,restore_saves;
static uint32_t refuse_load;
static unsigned char plan_data[64],parameter[24],user_data[8],match_data[32];
static uint64_t armGetSystemTick(void){return 1;}
static void result_exit_confirm_clear(uint32_t *v){*v=0;}
static void live_gameplan_cancel_portraits(void){}
static void prematch_gameplan_clear_portrait_pending(uint32_t side){assert(side<2);}
static int manager_dummy_plan_editor(void){return 0;}
static int native_office_plan_editor(void){return ml_frontend_plan_editor();}
static int pes_controller_2p_prematch_hub_active(void){return main_menu_2p_prematch_hub_active;}
static int pes_controller_custom_prematch_gameplan_active(void){return exhibition_gameplan_custom_active;}
static void manager_dummy_plan_error(void){assert(0);}
static int pes_controller_exhibition_single_controller_mode(void){return 1;}
static int pes_controller_story_gameplan_locked(void){return 0;}
static void scene_runtime_note(const char *a,const char *b){assert(a && b);}
static void exhibition_gameplan_reset(void);
static int prematch_gameplan_save_preset(uint32_t side,uint32_t slot);
static int manager_league_native_plan_snapshot_members(uint32_t side,GameplanPreset *p);
static void main_menu_2p_team_selector_close(void){
  assert(main_menu_2p_selector_postbootstrap_host && ml_frontend_plan_editor());
  exhibition_gameplan_reset();main_menu_2p_selector_postbootstrap_host=0;main_menu_2p_prematch_hub_active=0;
  assert(ml_frontend_restore());closes++;
}
static void live_gameplan_lock_substitutions(uint32_t side,int pending){(void)side;(void)pending;assert(0);}
static void (*live_gameplan_footer)(void *,uint32_t);
static int exhibition_save_matchplan_sides(uint32_t mask){assert(mask && !(mask&~3u));return 1;}
static int exhibition_publish_prepared_matchplan(void){assert(0);return 0;}
static void main_menu_2p_prematch_hub_cache_lineups(void){
  assert(exhibition_plan_ready);main_menu_2p_prematch_lineup_count[0]=main_menu_2p_prematch_lineup_count[1]=11;
}
static int local_rematch_apply_plans(void){assert(0);return 0;}
static void prematch_gameplan_refresh_preset_slots(uint32_t side){
  GameplanPreset p;for(uint32_t i=0;i<3;i++)
    exhibition_gameplan_sides[side].preset_exists[i]=ml_frontend_preset_read(exhibition_home_team_id,i,&p);
}
static uint32_t crypt(void){return crypt_key;}
static uint32_t (*exhibition_common_get_crypt_key)(void)=crypt;
static uint32_t find_player(const TestOfficeSquad *s,const void *key){
  for(uint32_t i=0;i<s->count;i++)if(!memcmp(key,s->key[i],16))return i;
  return UINT32_MAX;
}
static uint32_t member(const void *s,const void *key){
  const TestOfficeSquad *sq=s;uint32_t i=find_player(sq,key);return i<sq->count?sq->member[i]:0xff;
}
static uint32_t order(const void *s,const void *key){
  const TestOfficeSquad *sq=s;uint32_t i=find_player(sq,key);return i<sq->count?sq->order[i]:0xff;
}
static uint32_t (*match_squad_data_get_order_no)(const void *,const void *)=order;
static uint32_t (*match_squad_data_get_member_id)(const void *,const void *)=member;
static TmpdbFormationValue get_formation(const void *s,uint32_t t){return ((const TestOfficeSquad *)s)->formation[t];}
static TmpdbMatchPlanSettingsValue get_settings(const void *s){
  const TestOfficeSquad *sq=s;TmpdbMatchPlanSettingsValue result=sq->settings;
  /* The roster importer seeds a full forty-entry appointment map. Its tail
   * remains full-roster indices even though only eighteen MemberIds play. */
  memset(result.bytes,0xff,18);
  for(uint32_t i=0;i<sq->count;i++)if(sq->order[i]<18)result.bytes[sq->order[i]]=sq->member[i];
  return result;
}
static TmpdbFormationValue (*match_squad_data_get_formation)(const void *,uint32_t)=get_formation;
static TmpdbMatchPlanSettingsValue (*match_squad_data_get_settings)(const void *)=get_settings;
static void prematch_gameplan_store_formation(void *s,uint32_t t,const TmpdbFormationValue *f){
  ((TestOfficeSquad *)s)->formation[t]=*f;
}
static void (*match_squad_data_set_formation)(void *,uint32_t,const TmpdbFormationValue *)=prematch_gameplan_store_formation;
static void *copy_formation(void *a,const void *b){return memcpy(a,b,sizeof(TmpdbFormationValue));}
static void *(*match_formation_copy_assign)(void *,const void *)=copy_formation;
static void set_settings(void *s,const TmpdbMatchPlanSettingsValue *v){
  TestOfficeSquad *sq=s;sq->settings=*v;
  for(uint32_t i=0;i<sq->count;i++){
    sq->order[i]=0xff;
    for(uint32_t slot=0;slot<18;slot++)if(v->bytes[slot]==sq->member[i])sq->order[i]=slot;
  }
}
static void set_tactics(void *s,uint32_t t){((TestOfficeSquad *)s)->tactics=t;}
static void (*match_squad_data_set_settings)(void *,const TmpdbMatchPlanSettingsValue *)=set_settings;
static void (*match_squad_data_set_tactics)(void *,uint32_t)=set_tactics;
static uint32_t (*match_formation_get_role)(const void *,uint32_t,int);
static void (*match_squad_data_set_player_role_position)(void *,uint32_t,uint32_t,const uint32_t *);
static int match_swap_member_info_construct=1,match_replace_squad_player=1;
static void copy_squad(void *a,const void *b){memcpy(a,b,sizeof(TestOfficeSquad));}
static void *assign_squad(void *a,const void *b){return memcpy(a,b,sizeof(TestOfficeSquad));}
static void destroy_squad(void *s){(void)s;}
static void (*match_squad_data_copy_construct)(void *,const void *)=copy_squad;
static void *(*match_squad_data_copy_assign)(void *,const void *)=assign_squad;
static void (*match_squad_data_destruct)(void *)=destroy_squad;
#define EXHIBITION_PRE_STRATEGY_SQUAD_SNAPSHOT_BYTES sizeof(TestOfficeSquad)
static void prematch_gameplan_refresh_side(uint32_t side){
  TestOfficeSquad *sq=&squads[side];PrematchGameplanSide *s=&exhibition_gameplan_sides[side];
  s->squad_data=sq;s->player_count=sq->count;s->field_count=11;s->bench_count=sq->count-11;s->tactics=sq->tactics;
  s->settings=get_settings(sq);
  for(uint32_t i=0;i<sq->count;i++){
    PrematchGameplanPlayer *p=&s->players[i];memcpy(p->player_id,sq->key[i],16);
    p->order_no=sq->order[i];p->member_id=sq->member[i];p->starting=p->order_no<11;
  }
}
static void prematch_gameplan_save_and_refresh(uint32_t side){
  prematch_gameplan_refresh_side(side);restore_saves++;
  assert(prematch_gameplan_save_preset(side,ML_CURRENT_PLAN_SLOT));
}
static int prematch_gameplan_replace_player(uint32_t side,void *s,const void *a,const void *b){
  TestOfficeSquad *sq=s;assert(sq==&squads[side]);
  uint32_t ai=find_player(sq,a),bi=find_player(sq,b);assert(ai<sq->count && bi<sq->count);
  uint32_t v=sq->order[ai];sq->order[ai]=sq->order[bi];sq->order[bi]=v;
  if(sq->member[ai]==0xff || sq->member[bi]==0xff){v=sq->member[ai];sq->member[ai]=sq->member[bi];sq->member[bi]=v;}
  return 1;
}
static int exhibition_rebase_prepared_matchplan(void){assert(0);return 0;}
static int manager_league_native_plan_shape_valid(const GameplanPreset *p){(void)p;assert(0);return 0;}
static int manager_dummy_preset_read(uint32_t t,uint32_t slot,GameplanPreset *p){(void)t;(void)slot;(void)p;assert(0);return 0;}
static int manager_dummy_preset_write(uint32_t t,uint32_t slot,const GameplanPreset *p){(void)t;(void)slot;(void)p;assert(0);return 0;}
static int manager_dummy_store_current_plan(const GameplanPreset *p){(void)p;assert(0);return 0;}
static int manager_league_native_plan_restore(uint32_t side,const GameplanPreset *p){(void)side;(void)p;assert(0);return 0;}
static int manager_league_native_plan_seed(void){return 1;}
static int exhibition_refresh_selected_tmpdb(void){return 1;}
static void *get_plan(void){return plan_data;}
static void *(*exhibition_matchplan_get_instance)(void)=get_plan;
static void *(*exhibition_matchplan_create_instance)(void)=get_plan;
static int exhibition_gameplan_init_fixture(void *p){assert(p==plan_data && !exhibition_plan_ready);return 1;}
static void setup_plan(void *p){assert(p==plan_data);}
static void (*exhibition_matchplan_setup_tmpdb)(void *)=setup_plan;
static void native_lab_assign_matchplan_pads(void *p){assert(p==plan_data);}
static void exhibition_apply_cpu_level(uint32_t v,void *p){(void)v;assert(!p);}
static void exhibition_apply_match_settings(void *p){assert(!p);}
static void exhibition_apply_selected_uniforms(void *p){assert(!p);}
static void *exhibition_get_tmpdb_match(void){return match_data;}
static void *get_parameter(void){void *p=user_data;memcpy(parameter+8,&p,sizeof(p));return parameter;}
static void *(*exhibition_online_parameter_get_instance)(void)=get_parameter;
static uint32_t get_user(void *p){assert(p==user_data);return 42;}
static uint32_t (*exhibition_parameter_common_get_user_id)(void *)=get_user;
static void set_user(void *p,uint32_t side,uint32_t user){assert(p==match_data && !side && user==42);}
static void (*exhibition_tmpdb_match_set_user_id)(void *,uint32_t,uint32_t)=set_user;
static uint32_t get_owner(void){return 0;}
static uint32_t (*exhibition_get_match_my_side)(void)=get_owner;
static int load_squads(void){
  loads++;if(refuse_load)return 0;
  crypt_key+=0x1234;nonce++;
  for(uint32_t side=0;side<2;side++){
    TestOfficeSquad *sq=&squads[side];uint32_t ids[40],count;uint8_t shirts[40];
    assert(ml_frontend_roster(side?exhibition_away_team_id:exhibition_home_team_id,ids,shirts,&count));
    memset(sq,0,sizeof(*sq));sq->count=count;memset(sq->settings.bytes,0xff,50);
    for(uint32_t i=0;i<count;i++){
      sq->key[i][0]=ids[i];sq->key[i][1]=ids[i]^crypt_key;sq->key[i][2]=nonce;sq->key[i][3]=i;
      sq->order[i]=sq->member[i]=i<18?i:0xff;
      sq->settings.bytes[i]=(uint8_t)i;
    }
  }
  return 1;
}
static int (*matchplan_squad_load)(void)=load_squads;
static void exhibition_refresh_squad_player_stats(void){}
static int cyol_seed_formation(void){return 1;}
