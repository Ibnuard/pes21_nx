static void start_career(void){
  ml_frontend_open();press(A);
  for(uint32_t i=0;i<7;i++)press(DOWN);
  press(A);ml_frontend_name_result("Reopen Test");press(DOWN);press(A);press(A);
  press(DOWN);press(A);press(DOWN);press(A);assert(view().page==ML_PAGE_HUB);
  office_go(1,0);assert(view().page==ML_PAGE_SQUAD);press(DOWN);
}
static void queue_office_entry(void){
  assert(view().page==ML_PAGE_SQUAD && view().selected==1);
  press(A);assert(ml_frontend_plan_editor());
  assert(ml_frontend_take_action()==ML_ACTION_MATCH);
  assert(ml_frontend_match_teams(&exhibition_home_team_id,&exhibition_away_team_id));
  master_league_plan_restore_pending=ml_frontend_career()->current_plan.player_count!=0;
  /* A reused scene must not carry a modal, waiting state, raw input or live owner. */
  memset(exhibition_gameplan_sides,0xa5,sizeof(exhibition_gameplan_sides));
  memset(exhibition_gameplan_custom_action,0xa5,sizeof(exhibition_gameplan_custom_action));
  memset(exhibition_gameplan_raw_buttons,0xa5,sizeof(exhibition_gameplan_raw_buttons));
  live_gameplan_window=(void *)1;live_gameplan_open_requested=1;
  match_gameplan_pause_route=match_pause_seen_tick=match_gameplan_seen_tick=1;
  live_gameplan_returning_to_pause=1;
  memset(live_substitution_locked,0xff,sizeof(live_substitution_locked));
  /* main_menu_start_exhibition_match uses this boundary before native bootstrap. */
  exhibition_gameplan_begin_prematch();exhibition_plan_ready=0;
  exhibition_hub_squad_state=0;main_menu_2p_prematch_hub_input_armed[0]=1;
  main_menu_2p_prematch_hub_active=1;
}
static void inspect_four_menus(void){
  PrematchGameplanSide *s=&exhibition_gameplan_sides[0];
  const uint32_t pages[4]={PES_PREMATCH_GAMEPLAN_PAGE_SUBSTITUTE,
    PES_PREMATCH_GAMEPLAN_PAGE_FORMATION,PES_PREMATCH_GAMEPLAN_PAGE_PRESET,
    PES_PREMATCH_GAMEPLAN_PAGE_POSITIONS};
  assert(s->page==PES_PREMATCH_GAMEPLAN_PAGE_ROOT && s->root_focus==0);
  assert(!s->waiting && !s->position_dragging && !s->formation_picker_open && !s->position_picker_open);
  assert(s->selected_area==PREMATCH_GAMEPLAN_NO_SELECTION);
  assert(!live_gameplan_window && !live_gameplan_open_requested && !match_gameplan_pause_route);
  assert(!match_pause_seen_tick && !match_gameplan_seen_tick && !live_gameplan_returning_to_pause);
  for(uint32_t side=0;side<2;side++){
    assert(!exhibition_gameplan_custom_action[side] && !exhibition_gameplan_raw_buttons[side]);
    for(uint32_t i=0;i<40;i++)assert(!live_substitution_locked[side][i]);
  }
  for(uint32_t i=0;i<4;i++){
    s->root_focus=i;prematch_gameplan_process_root(0,PES_PAUSE_INPUT_DECIDE);
    assert(s->page==pages[i]);s->page=PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
  }
}
static void check_restored_plan(const GameplanPreset *canonical){
  const TestOfficeSquad *sq=&squads[0];
  assert(!memcmp(canonical->formation,sq->formation,sizeof(canonical->formation)));
  assert(canonical->tactics==sq->tactics);
  const uint32_t old_captain=canonical->settings[49];
  uint32_t captain_id=0;
  for(uint32_t i=0;i<canonical->player_count;i++)
    if(canonical->players[i].reserved[0]==old_captain)
      memcpy(&captain_id,canonical->players[i].player_id,4);
  assert(captain_id);
  uint32_t actual_captain=0;
  for(uint32_t i=0;i<sq->count;i++)
    if(sq->member[i]==sq->settings.bytes[49])actual_captain=sq->key[i][1]^crypt_key;
  assert(actual_captain==captain_id);
  for(uint32_t i=0;i<canonical->player_count;i++){
    uint32_t id;memcpy(&id,canonical->players[i].player_id,4);
    uint32_t found=UINT32_MAX;
    for(uint32_t j=0;j<sq->count;j++)if((sq->key[j][1]^crypt_key)==id)found=j;
    assert(found<sq->count);
    assert(sq->order[found]==(canonical->players[i].order_no<18?canonical->players[i].order_no:0xff));
  }
}
int main(int argc,char **argv){
  assert(argc==2);start_career();
  const MasterLeague *career=ml_frontend_career();
  uint32_t day=career->day,round=career->league.active_matchday;
  int64_t cash=ml_find_club(career,career->settings.club)->cash;
  GameplanPreset expected={0};
  uint32_t failed_closes=0;
  for(uint32_t opening=0;opening<3;opening++){
    queue_office_entry();
    if(!strcmp(argv[1],"load-failure") && opening==1){
      refuse_load=1;exhibition_prematch_hub_admit();
      assert(!exhibition_gameplan_custom_active && !exhibition_plan_ready && exhibition_hub_squad_state==2);
      office_dispatch();failed_closes++;
      assert(!ml_frontend_plan_editor() && view().page==ML_PAGE_SQUAD);
      assert(!memcmp(&expected,&career->current_plan,sizeof(expected)));
      refuse_load=0;queue_office_entry();
    }
    uint32_t before=loads;office_dispatch();
    assert(loads==before && !exhibition_gameplan_custom_active);
    exhibition_prematch_hub_admit();assert(exhibition_hub_squad_state==1);
    assert(loads==before+1 && !exhibition_gameplan_custom_active);
    office_dispatch();assert(loads==before+1);
    assert(exhibition_gameplan_custom_active && exhibition_hub_squad_state==1);
    assert(!master_league_plan_restore_pending);
    assert(!main_menu_2p_prematch_hub_input_armed[0]);
    inspect_four_menus();
    if(opening){check_restored_plan(&expected);expected=career->current_plan;}
    if(!opening){
      /* Register the last reserve in the seventh bench slot, then save both
       * formations, a captain, tactic choice and the named preset. */
      assert(prematch_gameplan_replace_player(0,&squads[0],squads[0].key[17],squads[0].key[23]));
      assert(prematch_gameplan_replace_player(0,&squads[0],squads[0].key[3],squads[0].key[8]));
      ((unsigned char *)&squads[0].formation[0])[100]=51;
      ((unsigned char *)&squads[0].formation[1])[100]=92;
      squads[0].settings.bytes[49]=3;squads[0].tactics=1;
      prematch_gameplan_refresh_side(0);
      assert(prematch_gameplan_save_preset(0,1));
    }
    if(!strcmp(argv[1],"save-failure") && opening==1){
      exhibition_gameplan_sides[0].player_count=0;
      prematch_gameplan_process_root(0,PES_PAUSE_INPUT_BACK);
      assert(exhibition_gameplan_custom_active && ml_frontend_plan_editor());
      assert(exhibition_gameplan_sides[0].page==PES_PREMATCH_GAMEPLAN_PAGE_PRESET);
      assert(strstr(exhibition_gameplan_sides[0].preset_status,"SAVE FAILED"));
      assert(!memcmp(&expected,&career->current_plan,sizeof(expected)));
      prematch_gameplan_refresh_side(0);
      exhibition_gameplan_sides[0].page=PES_PREMATCH_GAMEPLAN_PAGE_ROOT;
    }
    prematch_gameplan_process_root(0,PES_PAUSE_INPUT_BACK);
    assert(!exhibition_gameplan_custom_active && !ml_frontend_plan_editor());
    assert(view().page==ML_PAGE_SQUAD && view().selected==1 && closes==opening+1+failed_closes);
    assert(career->day==day && career->league.active_matchday==round);
    assert(ml_find_club(career,career->settings.club)->cash==cash);
    assert(career->current_plan.player_count==24 && career->presets[1].player_count==24);
    expected=career->current_plan;
  }
  assert(loads==3+(!strcmp(argv[1],"load-failure")));
  assert(restore_saves==2);
  puts("office: three fresh entries, all root menus, canonical save/rekey/restore, return and failure retention OK");
  return 0;
}
