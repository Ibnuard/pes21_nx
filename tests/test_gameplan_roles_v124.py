"""Exercise production assignment reads/writes and roster identity remapping.

The optional native test executes the user-owned ARM64 setter/getter and its
original menu enum lookup; no proprietary instructions are stored here.
"""
from pathlib import Path
import hashlib
import os
import shutil
import struct
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


def function(source, name):
    import re
    match = re.search(r"\b" + name + r"\([^;{}]*\)\s*\{", source)
    if not match:
        raise AssertionError(f"Missing definition: {name}")
    start = source.rfind("\n", 0, match.start()) + 1
    end = source.index("\n}", match.end()) + 2
    return source[start:end]


class GameplanRolesHostTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("gcc") or shutil.which("clang")
        if not compiler:
            raise unittest.SkipTest("Host C compiler required")
        cls.temp = tempfile.TemporaryDirectory(prefix="fnx-gameplan-roles-")
        cls.addClassCleanup(cls.temp.cleanup)
        hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
        plan = (ROOT / "source/manager_league_native_plan.inc").read_text(encoding="utf-8")
        restore = (ROOT / "source/manager_league_native_restore.inc").read_text(encoding="utf-8")
        source = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "gameplan_preset.h"
#include "gameplan_native_settings.h"
#define PES_PREMATCH_GAMEPLAN_POSITION_COUNT 9u
enum { MANAGER_PLAN_MEMBER_MARKER=0x4d, MANAGER_PLAN_MEMBER_VERSION=1 };
typedef struct { uint8_t bytes[52]; } TmpdbMatchPlanSettingsValue;
typedef struct { uint8_t player_id[16]; uint32_t member_id; } PrematchGameplanPlayer;
typedef struct {
  void *squad_data;
  uint32_t player_count, position_picker_focus, position_focus, position_picker_open;
  PrematchGameplanPlayer players[40];
  TmpdbMatchPlanSettingsValue settings;
} PrematchGameplanSide;
static PrematchGameplanSide exhibition_gameplan_sides[2];
static int manager;
static int manager_dummy_plan_editor(void) { return manager; }
static uint32_t native_member(void *squad, const void *key) {
  PrematchGameplanSide *s=squad;
  for(uint32_t i=0;i<s->player_count;i++)
    if(!memcmp(s->players[i].player_id,key,16)) return s->players[i].member_id;
  return 0xfeu;
}
static uint32_t (*match_squad_data_get_member_id)(void *,const void *)=native_member;
static const PrematchGameplanPlayer *prematch_gameplan_picker_player(
    const PrematchGameplanSide *s,uint32_t i) { return i<s->player_count?&s->players[i]:NULL; }
static void native_captain(void *squad,uint32_t id) {
  ((PrematchGameplanSide *)squad)->settings.bytes[49]=id;
}
static void native_taker(void *squad,uint32_t kind,uint32_t id) {
  assert(kind<6u);((PrematchGameplanSide *)squad)->settings.bytes[40+kind]=id;
}
static void native_attacker(void *squad,uint32_t slot,uint32_t id) {
  assert(slot<3u);((PrematchGameplanSide *)squad)->settings.bytes[46+slot]=id;
}
static void (*match_squad_data_set_captain)(void *,uint32_t)=native_captain;
static void (*match_squad_data_set_piece_taker)(void *,uint32_t,uint32_t)=native_taker;
static void (*match_squad_data_set_attacker)(void *,uint32_t,uint32_t)=native_attacker;
static int save_ok = 1;
static int prematch_gameplan_save_and_refresh(uint32_t side) { (void)side; return save_ok; }
static void *live_gameplan_window;
static uint8_t registry[0x4a18], info[0x1720], plan[0x900];
static int8_t team_ai[2][0x255];
static uint32_t orders[2][11];
static const void *registry_instance(void) { return registry; }
static void *plan_instance(void) { return plan; }
static const void *get_team_ai(const void *r, uint32_t side) {
  assert(r == registry);
  return team_ai[side];
}
static const void *get_order_info(const void *r, uint32_t side) {
  assert(r == registry);
  return orders[side];
}
static uint32_t get_member_id(const void *order_info, uint32_t order) {
  return ((const uint32_t *)order_info)[order];
}
static void set_current_kicker(void *additional, uint32_t slot, uint8_t member) {
  ((uint8_t *)additional)[slot] = member;
}
static const void *(*match_global_registry_get_instance)(void) = registry_instance;
static const void *(*match_global_registry_get_team_ai_info)(const void *, uint32_t) = get_team_ai;
static const void *(*match_global_registry_get_order_info)(const void *, uint32_t) = get_order_info;
static void *(*exhibition_matchplan_get_instance)(void) = plan_instance;
static uint32_t (*match_order_info_get_member_id)(const void *, uint32_t) = get_member_id;
static void (*matchplan_additional_set_current_kicker)(void *, uint32_t, uint8_t) = set_current_kicker;
'''
        source += "\n".join(function(text, name) for text, name in (
            (hooks, "prematch_gameplan_position_member"),
            (hooks, "live_gameplan_update_current_kicker"),
            (hooks, "prematch_gameplan_apply_position"),
            (plan, "manager_league_native_plan_members_valid"),
            (plan, "manager_league_native_plan_snapshot_members"),
            (restore, "manager_league_native_plan_rekey_settings"),
        ))
        source += r'''
static void make_plan(GameplanPreset *saved,uint32_t side,int marked) {
  PrematchGameplanSide *s=&exhibition_gameplan_sides[side];
  memset(s,0,sizeof(*s));memset(saved,0,sizeof(*saved));
  saved->team_id=91;saved->player_count=s->player_count=20;s->squad_data=s;
  memset(saved->settings,0xff,50);saved->settings[50]=1;saved->settings[51]=0;
  for(uint32_t i=0;i<20;i++) {
    memcpy(saved->players[i].player_id,&i,4);
    memcpy(s->players[i].player_id,&i,4);
    saved->players[i].order_no=i;
    const uint32_t old=i<18?(i*5u)%18u:0xffu;
    s->players[i].member_id=i<18?(old+7u)%18u:0xffu;
    if(i<18) saved->settings[i]=old;
    if(marked) {
      saved->players[i].reserved[0]=old;
      saved->players[i].reserved[1]=MANAGER_PLAN_MEMBER_MARKER;
      saved->players[i].reserved[2]=MANAGER_PLAN_MEMBER_VERSION;
    }
  }
  for(uint32_t i=40;i<50;i++)saved->settings[i]=(i*7u)%18u;
  memcpy(s->settings.bytes,saved->settings,sizeof(saved->settings));
}
static void roles(void) {
  static const uint8_t offsets[9]={49,44,43,40,41,45,46,47,48};
  for(uint32_t side=0;side<2;side++) {
    PrematchGameplanSide *s=&exhibition_gameplan_sides[side];
    s->squad_data=s;s->player_count=1;s->players[0].member_id=9;
    for(uint32_t i=0;i<52;i++)s->settings.bytes[i]=i;
    for(uint32_t row=0;row<9;row++) {
      assert(prematch_gameplan_position_member(s,row)==offsets[row]);
      uint8_t before[52];memcpy(before,s->settings.bytes,52);
      s->position_focus=row;s->position_picker_focus=0;s->position_picker_open=1;
      prematch_gameplan_apply_position(side);
      assert(!s->position_picker_open);
      assert(s->settings.bytes[offsets[row]]==9);
      for(uint32_t i=0;i<52;i++) if(i!=offsets[row])assert(s->settings.bytes[i]==before[i]);
      memcpy(s->settings.bytes,before,52);
    }
    assert(prematch_gameplan_position_member(s,9)==0xff);
  }
}
static void rekey(int marked,int is_manager,uint32_t side) {
  GameplanPreset saved;manager=is_manager;make_plan(&saved,side,marked);
  TmpdbMatchPlanSettingsValue settings;memcpy(settings.bytes,saved.settings,52);
  assert(manager_league_native_plan_rekey_settings(side,&saved,&settings));
  for(uint32_t i=0;i<50;i++) {
    uint32_t old=saved.settings[i];
    assert(settings.bytes[i]==(old==0xff?0xff:(old+7u)%18u));
  }
  assert(settings.bytes[50]==1 && settings.bytes[51]==0);
}
static void invalid(void) {
  GameplanPreset saved;manager=0;make_plan(&saved,0,1);
  TmpdbMatchPlanSettingsValue settings,before;
  memcpy(settings.bytes,saved.settings,52);settings.bytes[45]=18;before=settings;
  assert(!manager_league_native_plan_rekey_settings(0,&saved,&settings));
  assert(!memcmp(&settings,&before,52));
  memcpy(settings.bytes,saved.settings,52);before=settings;
  saved.players[3].reserved[0]=saved.players[2].reserved[0];
  assert(!manager_league_native_plan_rekey_settings(0,&saved,&settings));
  assert(!memcmp(&settings,&before,52));
  make_plan(&saved,0,0);saved.settings[3]=saved.settings[2];
  assert(!manager_league_native_plan_rekey_settings(0,&saved,&settings));
}
static void snapshot(void) {
  for(uint32_t side=0;side<2;side++) {
    GameplanPreset saved;manager=0;make_plan(&saved,side,0);
    for(uint32_t i=0;i<18;i++)saved.settings[i]=exhibition_gameplan_sides[side].players[i].member_id;
    assert(manager_league_native_plan_snapshot_members(side,&saved));
    assert(manager_league_native_plan_members_valid(&saved));
    for(uint32_t i=0;i<20;i++)
      assert(saved.players[i].reserved[0]==exhibition_gameplan_sides[side].players[i].member_id);
  }
}
static void current_restart(uint32_t side, uint32_t phase, uint32_t restart, float x, float z) {
  const uint32_t set_play = 3;
  memcpy(info + 0x1168, &phase, sizeof(phase));
  memcpy(info + 0x116c, &set_play, sizeof(set_play));
  memcpy(info + 0x1514, &restart, sizeof(restart));
  memcpy(info + 0x1518, &side, sizeof(side));
  memcpy(info + 0x151c, &x, sizeof(x));
  memcpy(info + 0x1524, &z, sizeof(z));
}
static void select_role(uint32_t side, uint32_t row) {
  PrematchGameplanSide *s = &exhibition_gameplan_sides[side];
  s->position_focus = row;
  s->position_picker_open = 1;
  prematch_gameplan_apply_position(side);
}
static void live_kickers(void) {
  const void *match_info = info;
  const float half_length = 52.5f;
  const float *field = &half_length;
  memcpy(registry + 0x4f0, &match_info, sizeof(match_info));
  memcpy(registry + 0x4a10, &field, sizeof(field));
  live_gameplan_window = info;
  memset(orders, 0xff, sizeof(orders));
  for (uint32_t side = 0; side < 2; ++side) {
    PrematchGameplanSide *s = &exhibition_gameplan_sides[side];
    s->squad_data = s;
    s->player_count = 1;
    s->players[0].member_id = 16 + side;
    orders[side][3] = 16 + side;
    info[0x1708 + side * 11 + 3] = 1;
    team_ai[side][0x254] = side ? -1 : 1;
  }
  uint8_t *home = plan + 0x448;
  uint8_t *away = home + 0x340;
  home[0] = 4;
  away[0] = 8;
  current_restart(0, 2, 4, 52.5f, 34.0f);
  select_role(0, 2); // Left corner edit during a right corner.
  select_role(1, 1); // The defending team's default can change independently.
  assert(home[0] == 4 && away[0] == 8);
  select_role(0, 1);
  assert(home[0] == 16 && away[0] == 8);

  current_restart(1, 2, 4, -52.5f, 34.0f);
  select_role(1, 1);
  assert(away[0] == 8);
  select_role(1, 2); // Same corner in world coordinates is left for Away.
  assert(away[0] == 17);

  current_restart(0, 2, 5, 20.5f, 0.0f); // Exactly 32 m is long.
  home[0] = 4;
  select_role(0, 4);
  assert(home[0] == 4);
  select_role(0, 3);
  assert(home[0] == 16);
  current_restart(0, 2, 5, 30.0f, 0.0f);
  const uint32_t secondary = 3;
  memcpy(info + 0x1700, &secondary, sizeof(secondary));
  home[0] = 4;
  home[1] = 16;
  select_role(0, 4);
  assert(home[0] == 16 && home[1] == 0xff);
  exhibition_gameplan_sides[0].players[0].member_id = 11;
  orders[0][5] = 11;
  info[0x1708 + 5] = 1;
  select_role(0, 4);
  assert(home[0] == 11 && home[1] == 16);
  exhibition_gameplan_sides[0].players[0].member_id = 16;
  current_restart(0, 2, 5, -7.5f, 0.0f); // Exactly 60 m is native position-based.
  home[0] = 4;
  select_role(0, 3);
  assert(home[0] == 4);

  current_restart(0, 9, 6, 41.5f, 0.0f);
  select_role(0, 5);
  assert(home[0] == 4);
  current_restart(0, 2, 6, 41.5f, 0.0f);
  info[0x1708 + 3] = 0;
  select_role(0, 5);
  assert(home[0] == 4);
  info[0x1708 + 3] = 1;
  save_ok = 0;
  select_role(0, 5);
  assert(home[0] == 4);
  save_ok = 1;
  select_role(0, 0); // Captain is persisted via the usual team settings.
  assert(exhibition_gameplan_sides[0].settings.bytes[49] == 16 && home[0] == 4);
  select_role(0, 5);
  assert(home[0] == 16);
}
int main(int argc,char **argv) {
  assert(argc==2);
  if(!strcmp(argv[1],"roles"))roles();
  else if(!strcmp(argv[1],"marked")){rekey(1,0,0);rekey(1,0,1);rekey(1,1,0);}
  else if(!strcmp(argv[1],"legacy")){rekey(0,0,0);rekey(0,0,1);}
  else if(!strcmp(argv[1],"invalid"))invalid();
  else if(!strcmp(argv[1],"snapshot"))snapshot();
  else if(!strcmp(argv[1],"live"))live_kickers();
  else return 2;
  return 0;
}
'''
        path = Path(cls.temp.name) / "roles.c"
        path.write_text(source, encoding="utf-8")
        cls.exe = Path(cls.temp.name) / "roles.exe"
        result = subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra",
            "-Werror", "-I", str(ROOT / "source"), str(path),
            str(ROOT / "source/gameplan_preset.c"), "-lm", "-o", str(cls.exe)],
            capture_output=True, text=True)
        if result.returncode:
            raise AssertionError(result.stdout + result.stderr)

    def run_case(self, name):
        result = subprocess.run([str(self.exe), name], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_displayed_role_and_applied_native_assignment_agree(self):
        self.run_case("roles")

    def test_pause_reapplies_only_the_matching_eligible_current_taker(self):
        self.run_case("live")

    def test_all_members_lineup_captain_six_takers_and_attackers_rekey(self):
        self.run_case("marked")

    def test_legacy_presets_recover_member_identity_from_native_order_map(self):
        self.run_case("legacy")

    def test_invalid_metadata_or_penalty_member_is_rejected_without_partial_change(self):
        self.run_case("invalid")

    def test_both_offline_sides_snapshot_members_before_canonical_id_conversion(self):
        self.run_case("snapshot")


class NativeGameplanSettingsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.library = Path(os.environ.get("PES21_NX_LIBUE4", ROOT / "dist/pes21_nx/libUE4.so"))
        if not cls.library.is_file():
            raise unittest.SkipTest("Optional user-owned PES21 libUE4.so fixture unavailable")
        try:
            import unicorn
        except ImportError:
            raise unittest.SkipTest("Optional Unicorn ARM64 runtime required")
        cls.unicorn = unicorn
        # Unicorn's Windows allocator probes raise handled SEH notifications.
        # Python's global fault logger otherwise prints false crash reports.
        if os.name == "nt":
            import faulthandler
            if faulthandler.is_enabled():
                faulthandler.disable()
                cls.addClassCleanup(faulthandler.enable)
        blob = cls.library.read_bytes()
        if hashlib.sha256(blob).hexdigest() != "a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187":
            raise AssertionError("Native role tables require the supported PES21 library fixture")
        if blob[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<H", blob, 18)[0] != 183:
            raise AssertionError("Expected the supported AArch64 ELF fixture")
        shoff = struct.unpack_from("<Q", blob, 40)[0]
        entsize, count, names_index = struct.unpack_from("<HHH", blob, 58)
        cls.sections = [struct.unpack_from("<IIQQQQIIQQ", blob, shoff + i * entsize)
                        for i in range(count)]
        def z(data, index):
            return data[index:data.index(0, index)].decode("utf-8")
        names = cls.sections[names_index]
        section_names = blob[names[4]:names[4] + names[5]]
        symbols = next(s for s in cls.sections if z(section_names, s[0]) == ".dynsym")
        strings = cls.sections[symbols[6]]
        strings = blob[strings[4]:strings[4] + strings[5]]
        cls.symbols = {}
        for offset in range(symbols[4], symbols[4] + symbols[5], symbols[9]):
            name, _, _, _, address, size = struct.unpack_from("<IBBHQQ", blob, offset)
            cls.symbols[z(strings, name)] = (address, size)
        cls.blob = blob

    def raw(self, address, size):
        section = next(s for s in self.sections if s[3] <= address < s[3] + s[5])
        offset = section[4] + address - section[3]
        return self.blob[offset:offset + size]

    def call(self, symbol, args=(), setup=None):
        from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_SP, UC_ARM64_REG_LR
        address, size = self.symbols[symbol]
        uc = self.unicorn.Uc(self.unicorn.UC_ARCH_ARM64, self.unicorn.UC_MODE_ARM)
        begin = address & ~0xfff
        uc.mem_map(begin, ((address + size + 0xfff) & ~0xfff) - begin)
        uc.mem_write(address, self.raw(address, size))
        uc.mem_map(0x100000, 0x20000)
        uc.reg_write(UC_ARM64_REG_SP, 0x11f000)
        uc.reg_write(UC_ARM64_REG_LR, 0x11ff00)
        for index, value in enumerate(args):
            uc.reg_write(UC_ARM64_REG_X0 + index, value)
        if setup:
            setup(uc)
        uc.emu_start(address, 0x11ff00, count=2000)
        return uc

    def test_native_menu_uses_non_sequential_six_slot_taker_enum(self):
        # Native menu rows: right corner, left corner, long FK, short FK, PK.
        # The lookup also has captain and three attacker entries.
        def setup(uc):
            uc.mem_map(0x81e0000, 0x1000)
            uc.mem_write(0x81e007c, self.raw(0x81e007c, 236))
        from unicorn.arm64_const import UC_ARM64_REG_X0
        for row, expected in zip((3, 4, 5, 6, 7), (4, 3, 0, 1, 5)):
            with self.subTest(menu_row=row):
                uc = self.call("_ZN4menu16GetSetPieceTakerENS_15ListElementKindE", (row,), setup)
                self.assertEqual(uc.reg_read(UC_ARM64_REG_X0), expected)

    def test_actual_native_setter_getter_includes_second_fk_and_penalty(self):
        from unicorn.arm64_const import UC_ARM64_REG_X0
        for kind in range(6):
            with self.subTest(taker_kind=kind):
                def setup(uc):
                    uc.mem_write(0x100334, struct.pack("<40I", *range(40)))
                    uc.mem_write(0x1003d4, bytes(range(12)))
                uc = self.call("_ZN5tmpdb9SquadData16SetSetPieceTakerENS_17MatchPlanSettings13SetPieceTakerE8MemberId",
                               (0x100000, kind, 17), setup)
                after = uc.mem_read(0x1003d4, 12)
                expected = bytearray(range(12))
                expected[1 + kind] = 17
                self.assertEqual(after, expected)
                squad = uc.mem_read(0x100000, 0x500)
                read = self.call("_ZNK5tmpdb9SquadData24GetSetPieceTakerMemberIdENS_17MatchPlanSettings13SetPieceTakerE",
                                 (0x100000, kind), lambda v: v.mem_write(0x100000, bytes(squad)))
                self.assertEqual(read.reg_read(UC_ARM64_REG_X0), 17)

    def test_native_role_slots_and_current_kicker_are_independent(self):
        from unicorn.arm64_const import UC_ARM64_REG_X0

        plan, settings = 0x100000, 0x101000
        duties = bytes((15, 2, 10, 13, 3, 16, 9, 14, 6, 11))
        logical = bytes(range(39, -1, -1)) + duties + bytes((1, 0))
        saved = self.call("_ZN9matchPlan14CommonDataInfo20SetMatchPlanSettingsERKN5tmpdb17MatchPlanSettingsE",
                          (plan, settings), lambda vm: vm.mem_write(settings, logical + bytes(4)))
        common = bytes(saved.mem_read(plan, 0x218))
        captain = self.call("_ZNK9matchPlan14CommonDataInfo16GetCaptainPlayerEv",
                            (plan,), lambda vm: vm.mem_write(plan, common))
        self.assertEqual(captain.reg_read(UC_ARM64_REG_X0), duties[9])
        for kind, member in enumerate(duties[:6]):
            with self.subTest(kind=kind):
                kicker = self.call("_ZNK9matchPlan14CommonDataInfo15GetKickerPlayerEh",
                                   (plan, kind), lambda vm: vm.mem_write(plan, common))
                self.assertEqual(kicker.reg_read(UC_ARM64_REG_X0), member)

        additional = plan + 0x218
        state = self.call("_ZN9matchPlan18AdditionalDataInfo16SetCurrentKickerENS0_16KickerSelectKindEh",
                          (additional, 0, duties[4]), lambda vm: vm.mem_write(additional, b"\x04\x0a"))
        current = bytes(state.mem_read(additional, 2))
        self.assertEqual(current, bytes((duties[4], 10)))
        resumed = self.call("_ZNK9matchPlan18AdditionalDataInfo16GetCurrentKickerENS0_16KickerSelectKindE",
                            (additional, 0), lambda vm: vm.mem_write(additional, current))
        self.assertEqual(resumed.reg_read(UC_ARM64_REG_X0), duties[4])


if __name__ == "__main__":
    unittest.main()
