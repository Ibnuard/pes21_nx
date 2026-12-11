"""Synthetic Flat Matchday previews from the production C renderer.

No game runtime, native fixtures or save access. Uses public artwork, atlas
badges and synthetic lineup/rating data. Not a Switch/emulator capture.
"""
from pathlib import Path
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import tempfile

from PIL import Image
import preview_cup as shared

ROOT = shared.ROOT

DRIVER = r'''
static FrontdoorView view;
static int max_quads,max_draws;
static void capture(const char *name) {
  static GLfloat vertices[4096*24+8];
  for(int i=4096*24;i<4096*24+8;i++)vertices[i]=12345.f;
  MasterLeagueRender ui;int quads=0;const FrontdoorView before=view;
  frontdoor_emit(&ui,&view,vertices,&quads);
  assert(!memcmp(&before,&view,sizeof(view)));
  assert(quads<4096 && ui.draw_count<380);
  for(int i=4096*24;i<4096*24+8;i++)assert(vertices[i]==12345.f);
  for(int i=0;i<quads*24;i+=4) {
    assert(isfinite(vertices[i]) && isfinite(vertices[i+1]));
    assert(fabsf(vertices[i])<=1.002f && fabsf(vertices[i+1])<=1.002f);
  }
  if(quads>max_quads)max_quads=quads;
  if((int)ui.draw_count>max_draws)max_draws=(int)ui.draw_count;
  char filename[160];snprintf(filename,sizeof(filename),"%s.json",name);
  frame=fopen(filename,"w");assert(frame);fprintf(frame,"[");draw_count=0;
  memset(uniforms,0,sizeof(uniforms));bound_texture=0;
  active_quads=quads;active_vertices=vertices;
  master_league_draw(&ui);fprintf(frame,"]");fclose(frame);
  printf("%s: %d quads, %u draws\n",name,quads,ui.draw_count);
}
static void base(FrontdoorPage page) {
  memset(&view,0,sizeof(view));view.page=page;view.side_count=2;
  view.exhibition=1;view.portrait_mix=1.f;view.action_count=5;
  view.menu_weights[0]=1.f;
}
static void menu(uint32_t focus) {
  base(FD_MENU);view.focus=focus;
  memset(view.menu_weights,0,sizeof(view.menu_weights));view.menu_weights[focus]=1.f;
  view.portrait_previous=view.portrait_current=nx_menu_portrait(focus);
}
static void menu_motion(void) {
  FrontdoorMenuMotion motion={0};
  menu(0);fd_menu_motion_step(&motion,1,0,0);
  memcpy(view.menu_weights,motion.weights,sizeof(view.menu_weights));capture("motion-00");
  const uint32_t focus_order[]={1,2,3,4,0};
  uint32_t index=1;
  for(uint32_t step=0;step<NX_MAIN_MENU_COUNT;step++) {
    uint64_t start=(step+1)*1000000000ULL;view.focus=focus_order[step];
    fd_menu_motion_step(&motion,1,view.focus,start);
    for(uint32_t frame=1;frame<=8;frame++) {
      fd_menu_motion_step(&motion,1,view.focus,start+frame*32500000ULL);
      float sum=0;for(uint32_t i=0;i<NX_MAIN_MENU_COUNT;i++) {
        assert(motion.weights[i]>=0.f && motion.weights[i]<=1.f);sum+=motion.weights[i];
      }
      assert(fabsf(sum-1.f)<.00001f);
      memcpy(view.menu_weights,motion.weights,sizeof(view.menu_weights));
      view.menu_idle_phase=motion.idle_phase;
      char name[48];snprintf(name,sizeof(name),"motion-%02u",index++);capture(name);
    }
  }
  /* A quick second tap and reversal retain the current pose exactly. */
  fd_menu_motion_step(&motion,1,1,5000000000ULL);
  fd_menu_motion_step(&motion,1,1,5060000000ULL);
  float before[NX_MAIN_MENU_COUNT];memcpy(before,motion.weights,sizeof(before));
  memcpy(view.menu_weights,before,sizeof(before));view.focus=1;capture("retarget-before");
  fd_menu_motion_step(&motion,1,3,5060000000ULL);
  assert(!memcmp(before,motion.weights,sizeof(before)));
  memcpy(view.menu_weights,motion.weights,sizeof(before));view.focus=3;capture("retarget-after");
  fd_menu_motion_step(&motion,1,0,5100000000ULL);
  fd_menu_motion_step(&motion,1,0,5360000000ULL);
  assert(motion.weights[0]==1.f);
  for(uint32_t i=1;i<NX_MAIN_MENU_COUNT;i++)assert(motion.weights[i]==0.f);
  fd_menu_motion_step(&motion,0,0,5400000000ULL);
  assert(!motion.initialized);
  fd_menu_motion_step(&motion,1,2,5410000000ULL);
  assert(motion.weights[2]==1.f);
  /* Same time, same pose regardless of update frequency. */
  FrontdoorMenuMotion sparse=motion,dense=motion;
  fd_menu_motion_step(&sparse,1,1,5500000000ULL);
  fd_menu_motion_step(&dense,1,1,5500000000ULL);
  fd_menu_motion_step(&sparse,1,1,5630000000ULL);
  for(uint64_t time=5510000000ULL;time<=5630000000ULL;time+=10000000ULL)
    fd_menu_motion_step(&dense,1,1,time);
  for(uint32_t i=0;i<NX_MAIN_MENU_COUNT;i++)assert(fabsf(sparse.weights[i]-dense.weights[i])<.00001f);
  /* One full cutout drift with the panel, rail and logo still. */
  menu(0);memset(&motion,0,sizeof(motion));fd_menu_motion_step(&motion,1,0,0);
  for(uint32_t frame=0;frame<60u;frame++) {
    fd_menu_motion_step(&motion,1,0,frame*100000000ULL);
    view.menu_idle_phase=motion.idle_phase;
    char name[48];snprintf(name,sizeof(name),"idle-%02u",frame);capture(name);
  }
  fd_menu_motion_step(&motion,1,0,6000000000ULL);
  assert(motion.idle_phase==0.f);
  view.menu_idle_phase=motion.idle_phase;capture("idle-cycle-end");
}
static void selector(int teams) {
  base(FD_SELECTOR);
  static const char *const names[]={"CHELSEA FC","ARSENAL FC"};
  static const char *const nearby[]={"ASTON VILLA FC","AFC BOURNEMOUTH","LIVERPOOL FC","MANCHESTER UNITED"};
  static const char *const regions[]={"ENGLISH 2ND DIV","SPANISH LEAGUE","LIGUE 1","SERIE A"};
  static const uint32_t neighbours[]={FD_BADGE_VILLA,FD_BADGE_BOURNEMOUTH,FD_BADGE_LIVERPOOL,FD_BADGE_UNITED};
  for(uint32_t side=0;side<2;side++) {
    FrontdoorSide *s=&view.sides[side];s->active=side==0;
    s->phase=teams ? PES_2P_TEAM_SELECTOR_PHASE_TEAM : PES_2P_TEAM_SELECTOR_PHASE_LEAGUE;
    fd_copy(s->name,sizeof(s->name),teams ? names[side] : "ENGLISH LEAGUE");
    fd_copy(s->owner,sizeof(s->owner),side ? "COM / AWAY" : "P1 / HOME");
    fd_copy(s->title,sizeof(s->title),teams ? "ENGLISH LEAGUE" : "SELECT LEAGUE");
    s->badge=teams ? (side ? FD_BADGE_ARSENAL : FD_BADGE_CHELSEA) : FD_BADGE_ENGLISH;
    s->ratings[0]=92;s->ratings[1]=94;s->ratings[2]=91;s->grade=9;s->stats_valid=teams;
    s->neighbour_count=4;
    for(uint32_t i=0;i<4;i++) {
      s->neighbours[i].relative=i<2 ? (int)i-2 : (int)i-1;
      s->neighbours[i].badge=teams ? neighbours[i] : FD_BADGE_ENGLISH;
      fd_copy(s->neighbours[i].label,sizeof(s->neighbours[i].label),teams ? nearby[i] : regions[i]);
    }
  }
}
static void hub(void) {
  base(FD_HUB);view.focus=2;
  fd_copy(view.subtitle,sizeof(view.subtitle),"HOME STADIUM / NIGHT / FINE");
  static const char *const home[]={"Home Goalkeeper","Home Left Back","Home Centre Back","Home Centre Back","Home Right Back","Home Midfielder","Home Midfielder","Home Left Wing","Home Playmaker","Home Right Wing","Home Striker"};
  static const char *const away[]={"Away Goalkeeper","Away Left Back","Away Centre Back","Away Centre Back","Away Right Back","Away Midfielder","Away Midfielder","Away Left Wing","Away Playmaker","Away Right Wing","Away Striker"};
  for(uint32_t side=0;side<2;side++) {
    FrontdoorSide *s=&view.sides[side];s->lineup_count=11;
    s->badge=side ? FD_BADGE_ARSENAL : FD_BADGE_CHELSEA;
    fd_copy(s->name,sizeof(s->name),side ? "ARSENAL FC" : "CHELSEA FC");
    fd_copy(s->owner,sizeof(s->owner),side ? "AWAY" : "HOME");
    for(uint32_t i=0;i<11;i++)fd_copy(s->lineup[i],sizeof(s->lineup[i]),side ? away[i] : home[i]);
    s->kit_count=3;s->kit_index=side;s->kit_number=side+1;
  }
}
int main(void) {
  initialize_gl();
  gl.frontdoor_flat_tex=70;gl.team_rating_star_tex=71;gl.frontdoor_panels_tex=76;gl.mini_story_portraits_tex=77;
  for(uint32_t i=0;i<4;i++)gl.main_menu_portrait_tex[i]=72+i;
  gl.main_menu_portrait_tex[4]=78;
  gl.frontdoor_menu_scene_tex[0]=81;gl.frontdoor_menu_scene_tex[1]=82;
  gl.frontdoor_menu_scene_tex[2]=83;gl.frontdoor_menu_scene_tex[3]=84;
  gl.frontdoor_menu_scene_tex[4]=79;
  for(uint32_t row=0;row<NX_MAIN_MENU_COUNT;row++) {
    assert(nx_menu_visual(nx_menu_native(row))==row);
    const float y=NX_MENU_TOP+row*NX_MENU_ROW_PITCH;
    assert(nx_menu_hit_row(NX_MENU_LEFT+.1f,y+.03f)==row);
    assert(nx_menu_hit_row(NX_MENU_LEFT+.1f,y+NX_MENU_ROW_HEIGHT+.003f)==UINT32_MAX);
    assert(nx_menu_hit_row(.54f,y+.03f)==UINT32_MAX);
  }
  FILE *font=fopen("font.pgm","wb");assert(font);
  fprintf(font,"P5\n%d %d\n255\n",EFOOTBALL_FONT_ATLAS_W,EFOOTBALL_FONT_ATLAS_H);
  fwrite(efootball_font_atlas_alpha,1,sizeof(efootball_font_atlas_alpha),font);fclose(font);
  base(FD_TITLE);capture("01-title");
  menu(0);capture("02-main-menu");
  menu(1);capture("03-main-menu-modes");
  menu(2);capture("04-main-menu-mini-soccer");
  menu(3);capture("04-main-menu-settings");
  menu(4);capture("05-main-menu-credits");
  menu_motion();
  base(FD_MATCH);view.row_count=2;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"EXHIBITION");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"2 PLAYER");
  capture("06-exhibition");view.focus=1;capture("07-two-player");
  view.page=FD_MINI_MODES;view.row_count=3;view.focus=0;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"EXHIBITION");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"COMPETITION");
  fd_copy(view.rows[2].label,sizeof(view.rows[2].label),"BECOME FOOTBALLER");
  capture("06a-mini-soccer");
  view.mini_players_open=1;view.mini_player_count=1;
  capture("06b-mini-players-one");
  view.mini_player_count=2;capture("06c-mini-players-two");
  screen_width=1920;screen_height=1080;capture("06d-mini-players-1080p");
  screen_width=1280;screen_height=720;
  fd_copy(view.status,sizeof(view.status),"MINI SOCCER PACKAGE OR NATIVE SETUP UNAVAILABLE");
  capture("06e-mini-players-unavailable");
  view.status[0]=0;view.mini_players_pending=1;capture("06f-mini-players-handoff");
  view.mini_players_open=view.mini_players_pending=0;
  capture("06g-mini-modes-exhibition");view.focus=1;capture("06h-mini-modes-competition");
  view.focus=2;capture("06i-mini-modes-footballer");
  base(FD_MINI_COMPETITION);view.mini_matchday=4;
  fd_copy(view.sides[0].name,sizeof(view.sides[0].name),"MANCHESTER UNITED");
  fd_copy(view.sides[1].name,sizeof(view.sides[1].name),"CHELSEA");
  view.sides[0].badge=FD_BADGE_UNITED;view.sides[1].badge=FD_BADGE_CHELSEA;
  const char *const clubs[]={"MANCHESTER UNITED","CHELSEA","ARSENAL","LIVERPOOL","ASTON VILLA","BOURNEMOUTH","WOLVERHAMPTON","MANCHESTER CITY","FC BARCELONA","REAL MADRID"};
  const uint32_t club_badges[]={FD_BADGE_UNITED,FD_BADGE_CHELSEA,FD_BADGE_ARSENAL,FD_BADGE_LIVERPOOL,FD_BADGE_VILLA,FD_BADGE_BOURNEMOUTH,FD_BADGE_WOLVES,FD_BADGE_CITY,FD_BADGE_BARCELONA,FD_BADGE_MADRID};
  for(uint32_t i=0;i<10u;i++) {
    fd_copy(view.mini_table[i].label,sizeof(view.mini_table[i].label),clubs[i]);
    snprintf(view.mini_table[i].value,sizeof(view.mini_table[i].value),"%u",9u-i/2u);
    view.mini_table[i].badge=club_badges[i];
    view.mini_table[i].relative=i==0;
  }
  capture("06j-mini-competition");view.mini_complete=1;view.mini_matchday=9;
  capture("06k-mini-competition-complete");
  base(FD_MINI_STORY);view.story_mix=1.f;
  view.story=(MiniStoryView){.page=MINI_STORY_CREATE,
    .player={.name="ARI PRATAMA",.role=MINI_STORY_MIDFIELDER,.face=0,.hair=3,
      .height=177,.weight=71,.shirt=27},.focus=1};
  capture("07a-story-create");
  view.story_portrait_texture=86;
  view.story.focus=0;view.story.ready=1;view.story.player.name[0]=0;
  view.story.player.hair=0;view.story.player.height=175;view.story.player.weight=70;
  capture("07h-story-name-with-model");
  fd_copy(view.story.player.name,sizeof(view.story.player.name),"ARI PRATAMA");
  view.story.focus=2;capture("07i-story-hair-with-model");
  view.story_portrait_texture=0;view.story.ready=0;
  view.story.page=MINI_STORY_HUB;view.story.focus=0;
  view.story.club=FD_TEAM_UNITED;view.story.opponent=FD_TEAM_CHELSEA;
  view.story.day=1;view.story.overall=64;view.story.season_goal=25;
  view.story.season_action=MINI_STORY_PASSES;view.story.quest_action=MINI_STORY_PASSES;
  view.story.quest_goal=5;view.story.xp=125;view.story.cash=1740;view.story.difficulty=2;
  capture("07b-story-hub");
  view.story.page=MINI_STORY_TOURNAMENT;view.story.seed_ovr=64;
  view.story.bracket[0]=(CupFixture){.home=FD_TEAM_UNITED,.away=FD_TEAM_CHELSEA};
  view.story.bracket[1]=(CupFixture){.home=FD_TEAM_ARSENAL,.away=FD_TEAM_VILLA,
    .home_goals=1,.away_goals=1,.complete=1,.winner=FD_TEAM_VILLA,.reserved=CUP_DECIDED_PENALTIES};
  view.story.bracket[2]=(CupFixture){.home=FD_TEAM_LIVERPOOL,.away=FD_TEAM_CITY,
    .home_goals=1,.away_goals=2,.complete=1,.winner=FD_TEAM_CITY};
  view.story.bracket[3]=(CupFixture){.home=FD_TEAM_BARCELONA,.away=FD_TEAM_MADRID,
    .home_goals=3,.away_goals=1,.complete=1,.winner=FD_TEAM_BARCELONA};
  view.story.bracket[4].away=FD_TEAM_VILLA;
  view.story.bracket[5]=(CupFixture){.home=FD_TEAM_CITY,.away=FD_TEAM_BARCELONA};
  capture("07n-story-tournament");
  view.story.page=MINI_STORY_UPGRADE;view.story.focus=3;
  for(unsigned rating=0;rating<MINI_STORY_RATING_COUNT;++rating) {
    view.story.ratings[rating]=58u+rating*2u;view.story.costs[rating]=140u+rating*12u;
  }
  capture("07o-story-upgrade");
  view.story.page=MINI_STORY_QUESTS;view.story.focus=2;view.story.xp=58;
  view.story.level_quests[0]=(MiniStoryLevelQuest){.action=MINI_STORY_GOALS,.target=2,.progress=2,.reward=14};
  view.story.level_quests[1]=(MiniStoryLevelQuest){.action=MINI_STORY_SHOTS,.target=4,.progress=2,.reward=11};
  view.story.level_quests[2]=(MiniStoryLevelQuest){.action=MINI_STORY_TACKLES,.target=3,.reward=10};
  capture("07c-story-quests");view.story.xp=125;view.story.focus=0;
  view.story.page=MINI_STORY_RECEIPT;view.story.result=(MiniStoryResult){.xp=55,.home_goals=2,.away_goals=1,.quest_won=1};
  assert(fd_story_experience(&view.story,0.f)==125u);
  assert(fd_story_experience(&view.story,.5f)==153u);
  assert(fd_story_experience(&view.story,1.f)==180u);
  view.story.ready=1;view.story.xp=180;
  assert(fd_story_experience(&view.story,0.f)==125u);
  assert(fd_story_experience(&view.story,1.f)==180u);
  view.story.ready=0;view.story.xp=125;
  capture("07d-story-result");
  view.story.training_result=1;view.story.result.xp=10;view.story.result.training_attribute=2;
  capture("07e-story-training");
  view.story.page=MINI_STORY_HUB;view.story.promoted=1;view.story.xp=315;
  capture("07f-story-promotion");
  view.story.promoted=0;view.story.xp=0;capture("07g-story-zero-exp");
  base(FD_MINI_STORY);view.story.page=MINI_STORY_LANDING;
  capture("07j-story-landing");
  view.story.page=MINI_STORY_SLOTS;view.story.loading_slot=1;
  view.story.slots[0]=(MiniStorySlotView){.name="ARI PRATAMA",.available=1,.occupied=1,.club=173u,.day=3u,.xp=125u};
  view.story.slots[2]=(MiniStorySlotView){.name="MAYA PUTRI",.available=1,.occupied=1,.club=185u,.day=6u,.xp=315u};
  capture("07k-story-slots");
  view.story.loading_slot=0;view.story.replace_confirm=1;
  capture("07l-story-replace");
  selector(1);view.side_count=1;view.mini_soccer=1;
  fd_copy(view.sides[0].owner,sizeof(view.sides[0].owner),"YOUR CLUB");
  capture("06l-mini-one-club");
  base(FD_MODES);view.row_count=3;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"CUP");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"LEAGUE");
  fd_copy(view.rows[2].label,sizeof(view.rows[2].label),"MASTER LEAGUE");capture("08-modes");
  base(FD_LEAGUE_LANDING);view.row_count=2;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"NEW");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"CONTINUE");
  capture("08a-league-landing");view.page=FD_CUP_LANDING;capture("08b-cup-landing");
  selector(0);capture("09-select-league");
  selector(1);capture("10-select-team-home");
  view.sides[0].ready=1;view.sides[0].ready_mix=1;view.sides[0].active=0;view.sides[1].active=1;
  capture("11-select-team-away");
  view.sides[1].ready=1;view.sides[1].ready_mix=1;capture("12-teams-ready");
  selector(1);view.exhibition=0;view.sides[1].active=1;
  fd_copy(view.sides[1].owner,sizeof(view.sides[1].owner),"P2 / AWAY");capture("13-two-player-select");
  view.sides[0].neighbour_count=0;view.sides[1].neighbour_count=1;
  fd_copy(view.sides[0].name,sizeof(view.sides[0].name),"BORUSSIA MONCHENGLADBACH VERY LONG TEAM NAME");
  view.sides[1].stats_valid=0;capture("14-selector-edge-and-long-name");
  selector(1);view.side_count=1;capture("15-single-slot-picker");
  hub();capture("16-match-hub");
  view.exhibition_preview=1;
  view.sides[0].badge=FD_BADGE_BARCELONA;
  view.sides[1].badge=FD_BADGE_MADRID;
  fd_copy(view.sides[0].name,sizeof(view.sides[0].name),"FC BARCELONA");
  fd_copy(view.sides[1].name,sizeof(view.sides[1].name),"REAL MADRID CF");
  static const char *const exhibition_starters[2][11]={
    {"Joan Garcia","Pau Cubarsi","Gerard Martin","Eric Garcia","Xavi Espart","Rodri",
     "Fermin Lopez","Pedri","Lamine Yamal","Anthony Gordon","Raphinha"},
    {"Thibaut Courtois","Raul Asencio","Antonio Rudiger","T. Alexander-Arnold","Alvaro Carreras",
     "Federico Valverde","Jude Bellingham","Thiago Pitarch","Brahim Diaz","Arda Guler","Kylian Mbappe"}
  };
  for (unsigned side=0;side<2u;++side)
    for (unsigned i=0;i<11u;++i)
      fd_copy(view.sides[side].lineup[i],sizeof(view.sides[side].lineup[i]),exhibition_starters[side][i]);
  capture("16a-exhibition-hub-loading");
  view.hub_model[0]=87;view.hub_model[1]=88;
  view.hub_model_row[0]=8;view.hub_model_row[1]=8;
  capture("16b-exhibition-hub-models");
  hub();
  for(uint32_t count=4;count<=5;count++)for(uint32_t focus=0;focus<count;focus++) {
    view.action_count=count;view.focus=focus;
    char name[96];snprintf(name,sizeof(name),"17-hub-%u-buttons-focus-%u",count,focus);capture(name);
  }
  hub();view.page=FD_KITS;view.focus=0;capture("18-kits-home");
  view.focus=1;capture("19-kits-away");
  view.kit_editing=1;capture("19-kits-away-editing");
  view.focus=0;capture("18-kits-home-editing");
  base(FD_STADIUM);view.row_count=view.total_rows=6;
  static const char *const labels[]={"STADIUM","MATCH TIME","WEATHER","SEASON","GRASS LENGTH","PITCH CONDITION"};
  static const char *const values[]={"KONAMI STADIUM","RANDOM","RANDOM","RANDOM","NORMAL","DRY"};
  fd_copy(view.status,sizeof(view.status),"GRASS / PITCH AFFECT BALL SURFACE; WINTER CHANGES SEASON");
  for(uint32_t i=0;i<6;i++) {
    fd_copy(view.rows[i].label,sizeof(view.rows[i].label),labels[i]);
    fd_copy(view.rows[i].value,sizeof(view.rows[i].value),values[i]);
  }
  capture("20-stadium");view.focus=5;capture("21-stadium-last-row");
  base(FD_SETTINGS);view.row_count=6;view.total_rows=9;
  static const char *const settings[]={"MATCH LEVEL","MATCH TIME","EXTRA TIME","PENALTIES","SUBSTITUTIONS","INJURIES"};
  static const char *const options[]={"REGULAR","10 MIN","OFF","ON","5","ON"};
  for(uint32_t i=0;i<6;i++) {
    fd_copy(view.rows[i].label,sizeof(view.rows[i].label),settings[i]);
    fd_copy(view.rows[i].value,sizeof(view.rows[i].value),options[i]);
  }
  capture("22-general-settings");view.first_row=3;view.focus=8;capture("23-general-settings-scroll");
  base(FD_PAUSE_SETTINGS);view.row_count=6;view.total_rows=10;
  fd_copy(view.title,sizeof(view.title),"GENERAL SETTINGS");
  static const char *const pause_labels[]={"RADAR","GAME SPEED","NEXT TARGET INDICATOR",
      "SHOW NAME PLATE","SHOW REPLAY","CHANT SFX","COMMENTARY VOLUME",
      "MATCH SFX VOLUME","MENU SFX VOLUME","MUSIC VOLUME"};
  static const char *const pause_values[]={"ON","0","ON","ON","ON","ON","80%","90%","70%","60%"};
  for(uint32_t row=0;row<6;row++) {
    fd_copy(view.rows[row].label,sizeof(view.rows[row].label),pause_labels[row]);
    fd_copy(view.rows[row].value,sizeof(view.rows[row].value),pause_values[row]);
  }
  capture("28-pause-match-settings");
  view.first_row=4;view.focus=9;
  for(uint32_t row=0;row<6;row++) {
    fd_copy(view.rows[row].label,sizeof(view.rows[row].label),pause_labels[row+4]);
    fd_copy(view.rows[row].value,sizeof(view.rows[row].value),pause_values[row+4]);
  }
  capture("28a-pause-audio-settings");
  view.first_row=0;view.focus=4;view.total_rows=9;
  for(uint32_t row=0;row<6;row++) {
    fd_copy(view.rows[row].label,sizeof(view.rows[row].label),pause_labels[row<5 ? row : 6]);
    fd_copy(view.rows[row].value,sizeof(view.rows[row].value),pause_values[row<5 ? row : 6]);
    view.rows[row].locked=row<5;
  }
  capture("28b-story-pause-settings-locked");
  for(uint32_t row=0;row<6;row++)view.rows[row].locked=0;
  view.row_count=view.total_rows=4;view.first_row=0;view.focus=0;
  fd_copy(view.title,sizeof(view.title),"CAMERA SETTINGS");
  static const char *const camera[]={"CAMERA TYPE","HEIGHT","ZOOM","ANGLE"};
  for(uint32_t i=0;i<4;i++) {fd_copy(view.rows[i].label,sizeof(view.rows[i].label),camera[i]);fd_copy(view.rows[i].value,sizeof(view.rows[i].value),i ? "5" : "DYNAMIC WIDE");}
  capture("29-pause-camera-settings");
  base(FD_VIDEO);view.row_count=VIDEO_VISIBLE_ROWS;view.total_rows=VIDEO_ROW_COUNT;
  view.focus=VIDEO_RESOLUTION;fd_copy(view.title,sizeof(view.title),"SETTINGS");
  static const char *const video_labels[]={"GRAPHICS","FRAME RATE","CUSTOM PLAYLIST","RESOLUTION","SHARPNESS","ANTI-ALIASING"};
  static const char *const video_values[]={"HIGH","60 FPS","ON","STANDARD","PRESET","FXAA"};
  for(uint32_t row=0;row<VIDEO_VISIBLE_ROWS;row++) {
    fd_copy(view.rows[row].label,sizeof(view.rows[row].label),video_labels[row]);
    fd_copy(view.rows[row].value,sizeof(view.rows[row].value),video_values[row]);
  }
  fd_copy(view.status,sizeof(view.status),"1280 X 720 AFTER RESTART");capture("30-video-settings");
  screen_width=960;screen_height=540;
  fd_copy(view.rows[VIDEO_RESOLUTION].value,sizeof(view.rows[VIDEO_RESOLUTION].value),"LOW");
  fd_copy(view.status,sizeof(view.status),"960 X 540 AFTER RESTART");capture("30a-video-540p");
  screen_width=1920;screen_height=1080;
  fd_copy(view.rows[VIDEO_RESOLUTION].value,sizeof(view.rows[VIDEO_RESOLUTION].value),"HIGH");
  fd_copy(view.status,sizeof(view.status),"1920 X 1080 AFTER RESTART");capture("30b-video-1080p");
  screen_width=1280;screen_height=720;
  base(FD_INFO);view.row_count=3;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"Port & Mod By Ibnuard");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"Support: androswitch.vercel.app");
  fd_copy(view.rows[2].label,sizeof(view.rows[2].label),"Version: production candidate");capture("31-credits");
  base(FD_INFO);view.row_count=5;fd_copy(view.title,sizeof(view.title),"CUSTOM PLAYLIST");
  static const char *const playlist_info[]={"Put your MP3 files in:","sdmc:/switch/pes21_nx/playlist/","Tracks play in filename order, in menus only.","Switch OFF then ON to reload the folder.","No playable tracks? Native music stays on."};
  for(uint32_t i=0;i<5;i++)fd_copy(view.rows[i].label,sizeof(view.rows[i].label),playlist_info[i]);
  capture("31a-playlist-info");
  base(FD_LOADING);capture("32-loading");
  hub();view.page=FD_VS;capture("33-prematch-loading");
  hub();view.page=FD_PAUSE;view.focus=0;
  for(uint32_t s=0;s<2;s++) {
    fd_copy(view.score[s],sizeof(view.score[s]),s ? "0" : "1");
    for(uint32_t r=0;r<8;r++)fd_copy(view.stats[s][r],sizeof(view.stats[s][r]),r ? "3" : s ? "45%" : "55%");
  }
  capture("34-pause");view.confirm=1;view.confirm_focus=1;capture("35-return-confirm-cancel");
  view.confirm_focus=0;capture("36-return-confirm");
  /* The four native result surfaces use the same production presentation.
   * Exercise one/two/three actions, every focus and each return destination. */
  view.page=FD_RESULT;view.confirm=0;view.focus=0;view.action_count=1;
  fd_copy(view.sides[1].name,sizeof(view.sides[1].name),"WOLVERHAMPTON WANDERERS");
  view.sides[1].badge=FD_BADGE_WOLVES;
  fd_copy(view.score[1],sizeof(view.score[1]),"1");
  fd_copy(view.title,sizeof(view.title),"HALF TIME");
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"NEXT");
  capture("37-half-time-overview");
  view.action_count=3;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"GAME PLAN");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"NEXT");
  fd_copy(view.rows[2].label,sizeof(view.rows[2].label),"BACK TO MASTER LEAGUE");
  fd_copy(view.status,sizeof(view.status),view.rows[2].label);
  for(uint32_t i=0;i<3u;i++) {
    view.focus=i;char name[64];snprintf(name,sizeof(name),"38-half-time-menu-focus-%u",i);capture(name);
  }
  fd_copy(view.title,sizeof(view.title),"FULL TIME");
  fd_copy(view.score[0],sizeof(view.score[0]),"3");
  view.action_count=1;view.focus=0;view.status[0]=0;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"NEXT");capture("39-full-time-overview");
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"BACK TO MASTER LEAGUE");
  fd_copy(view.status,sizeof(view.status),view.rows[0].label);capture("40-full-time-master-league");
  const char *const returns[]={"BACK TO CUP","BACK TO LEAGUE","TOP TO MENU"};
  for(uint32_t i=0;i<3u;i++) {
    fd_copy(view.rows[0].label,sizeof(view.rows[0].label),returns[i]);
    fd_copy(view.status,sizeof(view.status),returns[i]);
    char name[64];snprintf(name,sizeof(name),"41-full-time-return-%u",i);capture(name);
  }
  view.action_count=3;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"GAME PLAN");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"GO TO OVERTIME");
  fd_copy(view.rows[2].label,sizeof(view.rows[2].label),"BACK TO CUP");
  fd_copy(view.status,sizeof(view.status),view.rows[2].label);
  for(uint32_t i=0;i<3u;i++) {
    view.focus=i;char name[64];snprintf(name,sizeof(name),"42-overtime-focus-%u",i);capture(name);
  }
  view.action_count=2;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"GO TO PENALTIES");
  fd_copy(view.rows[1].label,sizeof(view.rows[1].label),"BACK TO CUP");
  for(uint32_t i=0;i<2u;i++) {
    view.focus=i;char name[64];snprintf(name,sizeof(name),"43-penalties-focus-%u",i);capture(name);
  }
  view.action_count=1;view.focus=0;view.status[0]=0;
  fd_copy(view.rows[0].label,sizeof(view.rows[0].label),"NEXT");
  for(uint32_t side=0;side<2u;side++) {
    fd_copy(view.score[side],sizeof(view.score[side]),"--");
    for(uint32_t row=0;row<8u;row++)fd_copy(view.stats[side][row],sizeof(view.stats[side][row]),"--");
  }
  capture("44-results-missing-stats");
  screen_width=1920;screen_height=1080;capture("45-results-1080p");
  screen_width=1280;screen_height=720;
  menu(1);view.menu_weights[0]=.5f;view.menu_weights[1]=.5f;capture("24-portrait-crossfade");
  selector(1);view.sides[0].ready=1;view.sides[0].ready_mix=.5f;capture("25-ready-transition");
  screen_width=1920;screen_height=1080;hub();capture("26-hub-1080p");
  selector(1);capture("27-selector-1080p");
  printf("Maximum: %d / 4096 quads; %d / 384 draw records\n",max_quads,max_draws);
  return 0;
}
'''


def build_driver(source):
    # The common preview contains the exact ML draw helpers and GL recorder.
    base = shared.build_driver(source).split('static void capture(', 1)[0]
    base = '#include "stadium_catalog.h"\n#include "match_environment.h"\n#include "match_preferences.h"\n' + base
    base = base.replace('#include <assert.h>', '#include <assert.h>\n#undef assert\n#define assert(c) do { if(!(c)) { fprintf(stderr,"assertion: %s:%d: %s\\n",__FILE__,__LINE__,#c); _Exit(97); } } while(0)')
    catalog = json.loads((ROOT / 'data/exhibition_team_catalog.json').read_text())
    teams = catalog['teams']
    names = {'CHELSEA': 'CHELSEA', 'ARSENAL': 'ARSENAL', 'VILLA': 'ASTON VILLA',
             'BOURNEMOUTH': 'BOURNEMOUTH', 'LIVERPOOL': 'LIVERPOOL', 'UNITED': 'MANCHESTER UNITED',
             'WOLVES': 'WOLVERHAMPTON', 'CITY': 'MANCHESTER CITY',
             'BARCELONA': 'FC BARCELONA', 'MADRID': 'REAL MADRID CF'}
    clubs = {key: next(t for t in teams if term in t['display_name']) for key, term in names.items()}
    defines = '\n'.join(f"#define FD_BADGE_{key} {club['badge_slot']}u\n#define FD_TEAM_{key} {club['team_id']}u"
                        for key, club in clubs.items())
    english = next(c for c in catalog['categories'] if c['label'] == 'ENGLISH LEAGUE')
    defines += f"\n#define FD_BADGE_ENGLISH {english['badge_slot']}u\n"
    name_cases = '\n'.join(f'    case FD_TEAM_{key}: return "{name}";' for key, name in names.items())
    badge_cases = '\n'.join(f'    case FD_TEAM_{key}: return FD_BADGE_{key};' for key in clubs)
    defines += '''
static const char *story_preview_team_name(uint32_t team) {
  switch (team) {
''' + name_cases + '''
    default: return "";
  }
}
static uint32_t story_preview_team_badge(uint32_t team) {
  switch (team) {
''' + badge_cases + '''
    default: return 0u;
  }
}
#define exhibition_team_catalog_name story_preview_team_name
#define exhibition_team_catalog_badge story_preview_team_badge
'''
    return base + '\n' + defines + (ROOT / 'source/frontdoor_overlay.inc').read_text() + '\n' + DRIVER


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', nargs='?', type=Path, default=ROOT / 'local-debug/frontdoor-v3-preview')
    parser.add_argument('--geometry-only', action='store_true')
    parser.add_argument('--animate', action='store_true', help='Render the production menu tween to an animated GIF')
    parser.add_argument('--story-preview', type=Path, help='Optional local image from the stock Story player renderer')
    parser.add_argument('--exhibition-models', type=Path, nargs=2, metavar=('HOME', 'AWAY'),
                        help='Optional local Exhibition model renders for layout review')
    args = parser.parse_args()
    output = args.output.resolve();output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='pes-frontdoor-preview-') as temporary:
        temp = Path(temporary)
        source = (ROOT / 'source/overlay.c').read_text()
        (temp / 'preview.c').write_text(build_driver(source))
        (temp / 'ue4_hooks.h').write_text((ROOT / 'source/ue4_hooks.h').read_text().replace('#include "so_util.h"', 'typedef struct so_module so_module;'))
        command = [shutil.which('cc') or shutil.which('gcc'), '-std=c11', '-O1', '-DPES_MINI_SOCCER_EXPERIMENT=1',
                   '-I', str(temp), '-I', str(ROOT / 'source'), str(temp / 'preview.c'), '-lm', '-o', str(temp / 'preview.exe')]
        compile_result = subprocess.run(command, capture_output=True, text=True)
        if compile_result.returncode:
            print(compile_result.stderr);raise SystemExit(compile_result.returncode)
        run = subprocess.run([str(temp / 'preview.exe')], cwd=temp, check=True, capture_output=True, text=True, timeout=60)
        print(run.stdout)
        frames = sorted(p for p in temp.glob('*.json') if p.stem[:2].isdigit())
        motion_frames = sorted(temp.glob('motion-*.json'))
        idle_frames = sorted(p for p in temp.glob('idle-*.json') if p.stem != 'idle-cycle-end')
        if not args.geometry_only:
            assets = shared.textures(temp)
            assets[70] = Image.open(ROOT / 'data/frontdoor_flat_v3.bin').convert('RGBA')
            assets[76] = Image.open(ROOT / 'data/frontdoor_panels_v2.bin').convert('RGBA')
            assets[77] = Image.open(ROOT / 'data/mini_story_portraits.bin').convert('RGBA')
            assets[78] = Image.open(ROOT / 'data/main_menu_portrait_mini_soccer.bin').convert('RGBA')
            assets[79] = Image.open(ROOT / 'data/frontdoor_menu_court.bin').convert('RGBA')
            assets[80] = Image.open(ROOT / 'data/frontdoor_menu_icons.bin').convert('RGBA')
            if args.story_preview:
                assets[86] = Image.open(args.story_preview).convert('RGBA')
            else:
                frames = [frame for frame in frames if frame.stem not in
                          ('07h-story-name-with-model', '07i-story-hair-with-model')]
            if args.exhibition_models:
                for texture, image in enumerate(args.exhibition_models, 87):
                    assets[texture] = Image.open(image).convert('RGBA')
            else:
                frames = [frame for frame in frames if frame.stem != '16b-exhibition-hub-models']
            for texture, mode in enumerate(('match', 'credits', 'modes', 'settings'), 81):
                assets[texture] = Image.open(ROOT / 'data' / f'frontdoor_menu_{mode}.bin').convert('RGBA')
            # Luminance mask matches the runtime texture, not an edited image.
            header = (ROOT / 'source/team_rating_star.h').read_text()
            coverage = bytes(int(v, 16) for v in re.findall(r'0x([0-9a-fA-F]{2})', header))
            assets[71] = Image.frombytes('L', (128, 128), coverage).convert('RGB')
            for i, name in enumerate(['exhibition', '2player', 'settings', 'credits']):
                assets[72+i] = Image.open(ROOT / 'data' / f'main_menu_portrait_{name}.bin').convert('RGBA')
            for path in frames:
                shared.rasterize(json.loads(path.read_text()), assets).save(output / path.with_suffix('.png').name)
            shared.write_gallery(output, frames)
            html = (output / 'index.html').read_text(encoding='utf-8')
            html = html.replace('Cup · News carousel direction', 'Flat Matchday · Full flow v3')
            html = html.replace('Cup UI review', 'Main flow UI review').replace('FootballNX / Design review 06', 'FootballNX / Flat Matchday v3')
            links = [('01-title', 'Title'), ('02-main-menu', 'Main Menu'), ('06-exhibition', 'Match'),
                     ('08-modes', 'Modes'), ('08a-league-landing', 'League'), ('08b-cup-landing', 'Cup'),
                     ('06a-mini-soccer', 'Mini Soccer'), ('06b-mini-players-one', 'Number of Player'),
                     ('07j-story-landing', 'Become Footballer'), ('07k-story-slots', 'Story Slots'),
                     (('07h-story-name-with-model' if args.story_preview else '07a-story-create'), 'Create Player'),
                     ('07b-story-hub', 'Story Hub'),
                     ('07c-story-quests', 'Quests'), ('07e-story-training', 'Training'), ('07f-story-promotion', 'Promotion'),
                     ('09-select-league', 'Select League'), ('10-select-team-home', 'Select Team'),
                     ('12-teams-ready', 'Ready'), ('16-match-hub', 'Match Hub'),
                     (('16b-exhibition-hub-models' if args.exhibition_models else '16a-exhibition-hub-loading'), 'Exhibition Hub'),
                     ('18-kits-home', 'Kits'), ('20-stadium', 'Stadium'),
                     ('37-half-time-overview', 'Half Time'), ('40-full-time-master-league', 'Full Time')]
            stems = [p.stem for p in frames]
            nav = '<nav aria-label="Flow utama">' + ''.join(f'<button data-frame="{stems.index(stem)}">{title}</button>' for stem, title in links) + '</nav>'
            html = re.sub(r'<nav aria-label="Flow utama">.*?</nav>', nav, html)
            html = html.replace('</main>', '<p class="meta">Ratings dan starting XI adalah data sintetis. Kit native tidak dimuat, sehingga preview menampilkan fallback yang jujur. Transisi dan input tidak diemulasikan oleh galeri.</p></main>')
            if args.animate:
                clips = [shared.rasterize(json.loads(p.read_text()), assets) for p in motion_frames]
                durations = [700 if i == 0 or i % 8 == 0 else 33 for i in range(len(clips))]
                clips[0].save(output / 'menu-focus-motion.gif', save_all=True, append_images=clips[1:],
                              duration=durations, loop=0, disposal=2, optimize=False)
                del clips
                clips = [shared.rasterize(json.loads(p.read_text()), assets) for p in idle_frames]
                clips[0].save(output / 'menu-cutout-idle.gif', save_all=True, append_images=clips[1:],
                              duration=100, loop=0, disposal=2, optimize=False)
                html = html.replace('</main>', '<h2>Menu focus motion</h2><p class="meta">Transisi 260 ms dari renderer game dengan input sintetis.</p><img src="menu-focus-motion.gif" alt="Cutout berganti dan panel putih berubah bentuk saat fokus berpindah"></main>')
                html = html.replace('</main>', '<h2>Cutout saat fokus diam</h2><img src="menu-cutout-idle.gif" alt="Cutout bergerak tipis saat fokus tetap sama"></main>')
            (output / 'index.html').write_text(html, encoding='utf-8')
        for path in frames:shutil.copy2(path, output / path.name)
        motion_output = output / 'motion';motion_output.mkdir(exist_ok=True)
        for path in [*motion_frames, *temp.glob('retarget-*.json'), *temp.glob('idle-*.json')]:
            shutil.copy2(path, motion_output / path.name)
        sources = ['source/overlay.c', 'source/frontdoor_overlay.inc', 'source/frontdoor_main_menu.inc',
                   'source/mini_soccer_story_ui.inc',
                   'source/master_league_overlay.inc', 'data/frontdoor_flat_v3.bin', 'data/frontdoor_panels_v2.bin',
                   'data/mini_story_portraits.bin', 'data/frontdoor_menu_court.bin',
                   'data/main_menu_portrait_mini_soccer.bin', 'data/frontdoor_menu_icons.bin',
                   'data/frontdoor_menu_match.bin', 'data/frontdoor_menu_credits.bin',
                   'data/frontdoor_menu_modes.bin', 'data/frontdoor_menu_settings.bin']
        (output / 'provenance.json').write_text(json.dumps({
            'description': 'Production C presentation renderer; synthetic state; no game runtime, native lineup or saves',
            'source_sha256': {p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest() for p in sources},
            'frames': [p.with_suffix('.png').name for p in frames],
            'validation': run.stdout.splitlines()[-1]}, indent=2) + '\n')
    print(output)


if __name__ == '__main__':main()
