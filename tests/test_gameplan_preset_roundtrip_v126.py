"""New named presets traverse storage, canonical IDs and the native transaction.

The native appointment table keeps full-roster indices beyond the eighteen
registered players. The original restore fixture used FF for that tail, hiding
the rejection of every new preset from squads with more than eighteen players.
"""
from pathlib import Path
import shutil
import subprocess

import pytest

from test_gameplan_editor import function
from test_gameplan_restore_boundary_v124 import restore_probe

ROOT = Path(__file__).resolve().parents[1]


@pytest.fixture(scope="module")
def new_preset_probe(restore_probe, tmp_path_factory):
    compiler = shutil.which("gcc") or shutil.which("clang")
    assert compiler
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    plan = (ROOT / "source/manager_league_native_plan.inc").read_text(encoding="utf-8")
    source = restore_probe.with_name("restore.c").read_text()
    source = source.replace(function(source, "main"), "")
    source = source.replace("#define CRYPT_KEY 0xa59c43e7u",
        "static uint32_t native_crypt=0xa59c43e7u;\n#define CRYPT_KEY native_crypt")
    source = source.replace("state->settings=squads[side].settings;", """
 for(uint32_t i=0;i<18;i++)squads[side].settings.bytes[i]=(uint8_t)squads[side].order[i];
 state->settings=squads[side].settings;state->tactics=squads[side].tactics;
""")
    source += r'''
static TmpdbFormationValue formation_get(void *s,uint32_t t){return ((TestSquad*)s)->formation[t];}
static TmpdbFormationValue (*match_squad_data_get_formation)(void*,uint32_t)=formation_get;
static TmpdbMatchPlanSettingsValue settings_get(void *s){return ((TestSquad*)s)->settings;}
static TmpdbMatchPlanSettingsValue (*match_squad_data_get_settings)(void*)=settings_get;
static int ml_frontend_match_active(void){return 0;}
#define ML_CURRENT_PLAN_SLOT 3u
#define MANAGER_LEAGUE_CURRENT_PLAN_SLOT 3u
static int manager_dummy_preset_read(uint32_t t,uint32_t s,GameplanPreset *p){(void)t;(void)s;(void)p;return 0;}
static int manager_dummy_preset_write(uint32_t t,uint32_t s,const GameplanPreset *p){(void)t;(void)s;(void)p;return 0;}
static int manager_dummy_store_current_plan(const GameplanPreset *p){(void)p;return 0;}
static int manager_league_native_plan_shape_valid(const GameplanPreset *p){(void)p;return 1;}
static int ml_frontend_preset_read(uint32_t t,uint32_t s,GameplanPreset *p){(void)t;(void)s;(void)p;return 0;}
static int ml_frontend_preset_write(uint32_t t,uint32_t s,const GameplanPreset *p){(void)t;(void)s;(void)p;return 0;}
static int ml_frontend_store_current_plan(const GameplanPreset *p){(void)p;return 0;}
'''
    source += function(plan, "manager_league_native_plan_snapshot_members")
    source += "\n".join(function(hooks, name) for name in (
        "prematch_gameplan_identity_scope", "prematch_gameplan_read_preset",
        "prematch_gameplan_snapshot", "prematch_gameplan_save_preset"))
    source += r'''
static void bootstrap(int different_members){
 init();
 for(uint32_t side=0;side<2;side++){
  TestSquad *s=&squads[side];
  uint32_t team=exhibition_native_team_id(side?100:108)|(0x3ffdu+side);
  memcpy(teams[side],&team,4);
  memset(s->formation,75+side,sizeof(s->formation));
  memset(&s->settings,0xff,sizeof(s->settings));
  /* Exact wrapper bootstrap semantics: appointment_order[valid]=valid,
   * including players who have no registered Squad MemberId. */
  for(uint32_t i=0;i<TEST_COUNT;i++)s->settings.bytes[i]=(uint8_t)i;
  for(uint32_t i=40;i<50;i++)s->settings.bytes[i]=(uint8_t)((i+2)%11);
  s->settings.bytes[50]=1;s->settings.bytes[51]=0;s->tactics=1;
  if(different_members && !side){
   uint32_t old[18];memcpy(old,s->member_uid,sizeof(old));
   for(uint32_t i=0;i<18;i++){s->member_uid[i]=old[(i+5)%18];s->order[i]=(i+13)%18;}
  }
  prematch_gameplan_refresh_side(side);
 }
 memcpy(source_teams,teams,sizeof(teams));
}
int main(int argc,char **argv){
 assert(argc==2);bootstrap(0);
 GameplanPreset initial={0},stored={0},loaded={0};
 assert(prematch_gameplan_snapshot(0,&initial));
 for(uint32_t i=18;i<TEST_COUNT;i++)assert(initial.settings[i]==i);
 assert(prematch_gameplan_save_preset(0,0));
 uint32_t canonical=0;
 assert(gameplan_preset_read_scoped(108,0,&stored,prematch_gameplan_identity_scope(),&canonical));
 assert(canonical && stored.player_count==TEST_COUNT);
 for(uint32_t i=0;i<TEST_COUNT;i++){
  uint32_t native;memcpy(&native,stored.players[i].player_id,4);assert(native==ids[i]);
  for(uint32_t b=4;b<16;b++)assert(!stored.players[i].player_id[b]);
 }
 if(!strcmp(argv[1],"new-session")){
  native_crypt^=0xdeadbeefu;bootstrap(1);
 }else if(!strcmp(argv[1],"after-edits")){
  assert(prematch_gameplan_replace_player(0,&squads[0],squads[0].key[3],squads[0].key[21]));
  assert(prematch_gameplan_replace_player(0,&squads[0],squads[0].key[11],squads[0].key[17]));
  prematch_gameplan_refresh_side(0);
 }else if(!strcmp(argv[1],"office")){
  office_editor=1;exhibition_plan_ready=0;
 }
 TestSquad untouched=squads[1];
 /* Preserve the current native reserve map, not a saved map belonging to
  * an earlier roster ordering. The registered eighteen still bind by ID. */
 squads[0].settings.bytes[18]=25;squads[0].settings.bytes[25]=18;
 prematch_gameplan_refresh_side(0);
 uint8_t tail[22];memcpy(tail,squads[0].settings.bytes+18,22);
 assert(prematch_gameplan_read_preset(0,0,&loaded));
 assert(prematch_gameplan_restore(0,&loaded));
 for(uint32_t i=0;i<18;i++)assert(get_order(&squads[0],squads[0].key[i])==i);
 for(uint32_t i=40;i<50;i++){
  const uint32_t original_member=initial.settings[i];
  assert(squads[0].settings.bytes[i]==get_member(&squads[0],squads[0].key[original_member]));
 }
 assert(!memcmp(tail,squads[0].settings.bytes+18,sizeof(tail)));
 assert(!memcmp(initial.formation,squads[0].formation,sizeof(initial.formation)));
 assert(squads[0].tactics==initial.tactics);
 assert(!memcmp(&untouched,&squads[1],sizeof(untouched)));
 assert(copies==destroys);
 if(!office_editor){assert_consistent(0);assert_consistent(1);}
 return 0;
}
'''
    work = tmp_path_factory.mktemp("new-preset-v126")
    path, exe = work / "new-preset.c", work / "new-preset.exe"
    path.write_text(source)
    result = subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-variable", "-Wno-unused-function", "-I", str(ROOT / "source"),
        str(path), str(ROOT / "source/gameplan_preset.c"), "-o", str(exe)],
        capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
    return exe


@pytest.mark.parametrize("mode", ["immediate", "new-session", "after-edits", "office"])
def test_new_saved_full_roster_preset_loads(new_preset_probe, tmp_path, mode):
    result = subprocess.run([str(new_preset_probe), mode], cwd=tmp_path,
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
