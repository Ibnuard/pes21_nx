"""Restore the real preset transaction after late Match writes or native refusal.

Native containers/imports are modeled; this exercises production replacement,
publication and rollback code, not a Switch hardware session.
"""
from pathlib import Path
import shutil
import subprocess

import pytest

from test_gameplan_editor import function, struct

ROOT = Path(__file__).resolve().parents[1]


@pytest.fixture(scope="module")
def restore_probe(tmp_path_factory):
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("host C compiler required")
    hooks = (ROOT / "source/ue4_hooks.c").read_text()
    cases = (ROOT / "tests/prematch_lineup_cases.inc").read_text()
    stubs = (ROOT / "tests/prematch_lineup_stubs.inc").read_text()
    types = "\n".join(struct(hooks, name) for name in (
        "TmpdbFormationValue", "TmpdbMatchPlanSettingsValue",
        "PrematchGameplanPlayer", "PrematchGameplanSide"))
    # Include formations/settings in the same deep-copy transaction as keys.
    stubs = stubs.replace("uint32_t count, key[40][4]", "TmpdbFormationValue formation[2];\n"
        "TmpdbMatchPlanSettingsValue settings; uint32_t tactics;\nuint32_t count, key[40][4]")
    stubs = stubs.replace("#define EXHIBITION_PRE_STRATEGY_SQUAD_SNAPSHOT_BYTES 2048u",
                         "#define EXHIBITION_PRE_STRATEGY_SQUAD_SNAPSHOT_BYTES 4096u")
    source = ('#include <stdint.h>\n#include "gameplan_preset.h"\n'
              '#include "gameplan_native_settings.h"\n'
              '#define PREMATCH_GAMEPLAN_MAX_PLAYERS 40u\n' + types + '\n' + stubs)
    source += "\n".join(function(hooks, name) for name in (
        "exhibition_matchplan_common_side", "exhibition_prematch_commit_refused",
        "exhibition_sync_prematch_lineup", "exhibition_save_matchplan_sides",
        "master_league_office_lineup_valid", "prematch_gameplan_replace_player"))
    source += '\n#include "exhibition_match_identity.h"\n#include "custom_leagues.h"\n' + function(cases, "init")
    source += '\n' + function(cases, "assert_consistent")
    source += r'''
static PrematchGameplanSide exhibition_gameplan_sides[2];
static unsigned imports, import_refused, rekey_refused, refreshed;
static unsigned replace_calls, fail_replace;
static unsigned char source_teams[2][0x590];
static uint32_t exhibition_home_team_id=108, exhibition_away_team_id=100;
static uint32_t exhibition_native_team_id(uint32_t id){return id<<14;}
static int cyol_match_players(void *match, uint32_t side, int capture) {
 assert(match==match_bytes && side<2 && !capture);
 return 1;
}
static int exhibition_seed_selected_tmpdb(void){
 imports++;if(import_refused)return 0;
 for(uint32_t side=0;side<2;side++){
  memcpy(teams[side],source_teams[side],sizeof(teams[side]));
  for(uint32_t i=0;i<TEST_COUNT;i++){
   memcpy((void*)get_player(match_bytes,&side,&i),original[side][i],0x380);
   uint64_t id;memcpy(&id,original[side][i]+44,8);
   memcpy(teams[side]+0x110+i*8,&id,8);
  }
 }
 return 1;
}
static void setup_plan(void *p){
 assert(p==plan);
 for(uint32_t side=0;side<2;side++)for(uint32_t i=0;i<TEST_COUNT;i++){
  void *record=(void*)get_player(match_bytes,&side,&i);
  unsigned char *info=plan+0x500+side*0x340+i*16;
  memcpy(info,original_info[side][i],8);memcpy(info+8,&record,8);
 }
}
static void (*exhibition_matchplan_setup_tmpdb)(void*)=setup_plan;
static void native_lab_assign_matchplan_pads(void *p){assert(p==plan);}
'''
    source += function(hooks, "exhibition_rebase_prepared_matchplan")
    source += r'''
static uint32_t prematch_gameplan_team_id(uint32_t side){return side?100:108;}
static void prematch_gameplan_refresh_side(uint32_t side){
 refreshed++;PrematchGameplanSide *state=&exhibition_gameplan_sides[side];
 state->squad_data=&squads[side];state->player_count=TEST_COUNT;
 state->settings=squads[side].settings;
 for(uint32_t i=0;i<TEST_COUNT;i++){
  PrematchGameplanPlayer *p=&state->players[i];
  memcpy(p->player_id,squads[side].key[i],16);
  p->member_id=get_member(&squads[side],p->player_id);
  p->order_no=get_order(&squads[side],p->player_id);
 }
}
static void prematch_gameplan_store_formation(void *s,uint32_t t,const TmpdbFormationValue *f){
 ((TestSquad*)s)->formation[t]=*f;
}
static void set_formation(void *s,uint32_t t,const TmpdbFormationValue *f){prematch_gameplan_store_formation(s,t,f);}
static void (*match_squad_data_set_formation)(void*,uint32_t,const TmpdbFormationValue*)=set_formation;
static void *copy_formation(void *a,const void *b){return memcpy(a,b,144);}
static void *(*match_formation_copy_assign)(void*,const void*)=copy_formation;
static void settings_set(void *s,const TmpdbMatchPlanSettingsValue *v){
 TestSquad *sq=s;sq->settings=*v;
 for(uint32_t i=0;i<18;i++)sq->order[i]=v->bytes[i];
}
static void tactics_set(void *s,uint32_t t){((TestSquad*)s)->tactics=t;}
static void (*match_squad_data_set_settings)(void*,const TmpdbMatchPlanSettingsValue*)=settings_set;
static void (*match_squad_data_set_tactics)(void*,uint32_t)=tactics_set;
static uint32_t (*match_formation_get_role)(const void*,uint32_t,int);
static void (*match_squad_data_set_player_role_position)(void*,uint32_t,uint32_t,const uint32_t*);
static void prematch_gameplan_save_and_refresh(uint32_t side){
 if(!office_editor)assert(exhibition_save_matchplan_sides(1u<<side));
 prematch_gameplan_refresh_side(side);
}
static void refusing_replace(void *s,const void *a,const void *b){
 replace_calls++;if(replace_calls!=fail_replace)replace(s,a,b);
}
'''
    plan = (ROOT / "source/manager_league_native_plan.inc").read_text()
    native_restore = (ROOT / "source/manager_league_native_restore.inc").read_text()
    source += '\nenum {MANAGER_PLAN_MEMBER_MARKER=0x4d,MANAGER_PLAN_MEMBER_VERSION=1};\n'
    source += function(plan, "manager_league_native_plan_members_valid")
    source += function(native_restore, "manager_league_native_plan_rekey_settings").replace(
        "manager_league_native_plan_rekey_settings", "actual_rekey_settings")
    source += r'''
static int manager_league_native_plan_rekey_settings(uint32_t side,const GameplanPreset *p,TmpdbMatchPlanSettingsValue *s){
 return !rekey_refused && actual_rekey_settings(side,p,s);
}
'''
    source += function(hooks, "prematch_gameplan_restore")
    source += r'''
int main(int argc,char **argv){
 assert(argc==2);init();
 for(uint32_t side=0;side<2;side++){
  uint32_t team=exhibition_native_team_id(side?100:108)|(0x3ffdu+side);memcpy(teams[side],&team,4);
  memset(squads[side].formation,55+side,sizeof(squads[side].formation));
  memset(&squads[side].settings,0xff,sizeof(squads[side].settings));
  for(uint32_t i=0;i<18;i++)squads[side].settings.bytes[i]=i;
  squads[side].tactics=1;prematch_gameplan_refresh_side(side);
 }
 memcpy(source_teams,teams,sizeof(teams));
 GameplanPreset saved={0};saved.team_id=108;saved.player_count=TEST_COUNT;
 for(uint32_t i=0;i<TEST_COUNT;i++){
  memcpy(saved.players[i].player_id,squads[0].key[i],16);saved.players[i].order_no=i;
 }
 saved.players[7].order_no=12;saved.players[12].order_no=7;
 saved.players[9].order_no=21;saved.players[21].order_no=9;
 memset(saved.formation,91,sizeof(saved.formation));memset(saved.settings,0xff,sizeof(saved.settings));
 for(uint32_t i=0;i<18;i++)saved.settings[i]=i;
 saved.settings[7]=12;saved.settings[12]=7;
 for(uint32_t i=40;i<50;i++)saved.settings[i]=(i*3)%18;
 saved.settings[50]=1;saved.settings[51]=0;
 TestSquad before[2];memcpy(before,squads,sizeof(before));
 match_replace_squad_player=refusing_replace;
 const int home=!strcmp(argv[1],"late-home"),away=!strcmp(argv[1],"late-away");
 if(home||away){
  unsigned s=away?1:0;memset(teams[s],0,sizeof(teams[s]));
  memset(match_bytes+0x1248+s*0x8c00,0,0x8c00);
 }
 if(!strcmp(argv[1],"office")){office_editor=1;exhibition_plan_ready=0;}
 if(!strcmp(argv[1],"replace-refused"))fail_replace=2;
 if(!strcmp(argv[1],"settings-refused"))rekey_refused=1;
 if(!strcmp(argv[1],"import-refused"))import_refused=1;
 if(!strcmp(argv[1],"missing-player"))saved.players[0].player_id[1]^=0x40;
 const int ok=prematch_gameplan_restore(0,&saved);
 const int failure=fail_replace||rekey_refused||import_refused||!strcmp(argv[1],"missing-player");
 assert(ok==!failure);assert(!memcmp(&before[1],&squads[1],sizeof(TestSquad)));
 if(failure){
  assert(!memcmp(&before[0],&squads[0],sizeof(TestSquad)));
  if(fail_replace)assert(replace_calls==2);
  if(import_refused||!strcmp(argv[1],"missing-player"))assert(!replace_calls);
 }else{
  assert(get_order(&squads[0],squads[0].key[12])==7);
  assert(get_order(&squads[0],squads[0].key[21])==9);
  assert(get_order(&squads[0],squads[0].key[9])==0xff);
  assert(!memcmp(squads[0].formation,saved.formation,sizeof(saved.formation)));
  assert(!memcmp(&squads[0].settings,saved.settings,sizeof(saved.settings)));
  assert(squads[0].tactics==0);
 }
 assert(copies==destroys);
 if(office_editor)assert(!imports&&!publishes);
 else if(ok){assert_consistent(0);assert_consistent(1);}
}
'''
    work = tmp_path_factory.mktemp("gameplan-restore-v124")
    path = work / "restore.c"
    path.write_text(source)
    exe = work / "restore.exe"
    compiled = subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-variable",
        "-I", str(ROOT / "source"), str(path), str(ROOT / "source/gameplan_preset.c"),
        "-o", str(exe)], capture_output=True, text=True)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    return exe


@pytest.mark.parametrize("mode", ["fresh", "late-home", "late-away", "office",
    "replace-refused", "settings-refused", "import-refused", "missing-player"])
def test_restore_retains_all_or_none_and_repairs_match(restore_probe, mode):
    result = subprocess.run([str(restore_probe), mode], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
