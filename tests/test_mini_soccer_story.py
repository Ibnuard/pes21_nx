from pathlib import Path
import re
import shutil
import struct
import subprocess

import pytest
from test_com_defence_v130 import native, _run
from test_gameplan_editor import function
from test_result_flow import build_and_run


ROOT = Path(__file__).resolve().parents[1]


def test_story_full_season_and_save_recovery(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    exe = tmp_path / "story.exe"
    files = ("mini_soccer_story.c", "mini_soccer_save.c", "mini_soccer_competition.c",
             "league_tournament.c", "cup_tournament.c")
    subprocess.run([
        compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "source"),
        str(ROOT / "tests/test_mini_soccer_story.c"),
        *(str(ROOT / "source" / name) for name in files),
        "-o", str(exe),
    ], check=True)
    subprocess.run([str(exe)], cwd=tmp_path, check=True, timeout=15)
    assert {path.name for path in (tmp_path / "SaveData").iterdir()} == {
        "footballnx_mini_story_a.bin", "footballnx_mini_story_b.bin",
        "footballnx_mini_competition_a.bin",
    }


@pytest.mark.parametrize("incoming,outgoing", [(29, 6), (11, 8)])
def test_own_runtime_substitution_reservation_orders_incoming_before_outgoing(native, incoming, outgoing):
    read, machine, _, registers = native
    add = 0x6809000
    reserved = 0x6808F60
    selected = 0x6808FB0
    copy = 0x6808EA8
    flow_exec = 0x61FB964
    cpu_side = 0x6800D94
    uc, mapping = machine(((add, 56, 0xD368FA6D), (reserved, 16, 0x853C092D),
                           (copy, 136, 0x550683B4), (selected, 80, 0x775BF532),
                           (cpu_side, 100, 0xCA91EDB3), (flow_exec, 1480, 0x42F5D4A3),
                           (0x67E58A0, 36, 0x29BA246C), (0x67E58C4, 36, 0xBBC209B0),
                           (0x6808E88, 8, 0x5EA91F7A), (0x6808F30, 32, 0x195D8C6C),
                           (0x6808D58, 44, 0x28A816C7), (0x680724C, 32, 0x9060A637),
                           (0x6812BC8, 52, 0x8C423956)))
    mapping(0x81AAC40, 48)
    uc.mem_write(0x81AAC40, read(0x81AAC40, 48))
    mapping(0x9590150, 8)
    queue, read_queue, cursor = 0x1000900, 0x1001000, 0x1002000
    # Resolve only this native state's imports. Context is absent so no
    # messages are sent. The engine still translates both real member IDs.
    for site, target in ((0x39268D0, 0x67E58A0), (0x38FC600, 0x67E58C4),
                         (0x3913A30, 0x6808E88), (0x3849BE0, 0x6808F30),
                         (0x390E990, 0x6808D58), (0x38B32E0, 0x680724C),
                         (0x381D530, 0x6812BC8)):
        mapping(site, 4)
        uc.mem_write(site, struct.pack("<I", 0x14000000 | ((target-site)//4 & 0x3ffffff)))
    mapping(0x38B5DA0, 8)
    uc.mem_write(0x38B5DA0, struct.pack("<2I", 0xAA1F03E0, 0xD65F03C0))
    mapping(0x95C2B68, 8)
    mapping(0x81A9788, 11)
    uc.mem_write(0x81A9788, read(0x81A9788, 11))
    registry, singleton, orders, flow = 0x1003000, 0x1000100, 0x1006200, 0x1008000
    for address, pointer in ((0x95C2B68, singleton), (singleton, registry),
                             (registry+0x2A80, read_queue-0x90), (registry+0x2AD0, 0x1006000),
                             (registry+0x2B20, orders), (registry+0x2B70, orders),
                             (registry+0x4F0, 0x100C000)):
        uc.mem_write(address, struct.pack("<Q", pointer))
    uc.mem_write(orders + 4, struct.pack("<40I", *range(40)))
    uc.mem_write(flow + 0xD52, b"\x05")
    _run(uc, registers, reserved, queue)
    assert not uc.reg_read(registers.UC_ARM64_REG_X0)
    _run(uc, registers, add, queue, 1, incoming, outgoing)
    assert struct.unpack("<4I", uc.mem_read(queue, 16)) == (1, 1, outgoing, incoming)
    _run(uc, registers, flow_exec, flow, 0)
    assert uc.reg_read(registers.UC_ARM64_REG_X0) == 1  # Read copy is empty.
    _run(uc, registers, copy, read_queue, queue)
    assert uc.mem_read(read_queue, 16) == uc.mem_read(queue, 16)
    _run(uc, registers, flow_exec, flow, 0)
    assert struct.unpack("<2I", uc.mem_read(flow + 0x2F48, 8)) == (incoming, outgoing)
    assert uc.mem_read(flow + 0x2C4F, 1) == b"\x01"
    _run(uc, registers, reserved, read_queue)
    assert uc.reg_read(registers.UC_ARM64_REG_X0) == 1
    for member, present in ((incoming, 1), (outgoing, 1), (7, 0)):
        _run(uc, registers, selected, read_queue, member)
        assert uc.reg_read(registers.UC_ARM64_REG_X0) == present

    # HOME slot has physical pad 0 and is initially a native human owner.
    for slot in range(1, 24):
        uc.mem_write(cursor + slot * 0xA0, b"\x02")
        uc.mem_write(cursor + slot * 0xA0 + 0x0D, b"\x01")
    _run(uc, registers, cpu_side, cursor, 0)
    assert uc.reg_read(registers.UC_ARM64_REG_X0) == 1
    uc.mem_write(cursor + 0x0D, b"\x01")
    uc.mem_write(cursor + 0x10, struct.pack("<i", -1))
    _run(uc, registers, cpu_side, cursor, 0)
    assert not uc.reg_read(registers.UC_ARM64_REG_X0)


def test_story_spectator_clock_pause_and_nameplate(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    story = (ROOT / "source/mini_soccer_story_native.inc").read_text(encoding="utf-8")
    hooks = (ROOT / "source/ue4_hooks.c").read_text(encoding="utf-8")
    stubs = r'''
#include <assert.h>
#include <string.h>
#include "mini_soccer_story.h"
#define PES_MINI_SOCCER_EXPERIMENT 1
typedef enum { STORY_LAB_OFF, STORY_LAB_BENCH, STORY_LAB_PLAYER, STORY_LAB_OUT } StoryLabPhase;
static StoryLabPhase phase;
static uint32_t story_lab_career, story_lab_clock_verified;
static MiniStoryFixture story_lab_fixture;
static uint8_t registry[0x600], env[0x90], model[32], info[0x1a34];
static unsigned pause_calls, native_returns, name_calls, stamina_updates;
static uint32_t tmpdb_minutes=3u;
static uint64_t pause_resume_transition_tick, pause_open_cover_tick, pause_editor_transition_tick;
static uint64_t match_stamina_anchor_seen_tick[2];
static uint64_t armGetSystemTick(void) { return 10; }
static StoryLabPhase mini_story_lab_phase(void) { return phase; }
static int mini_story_lab_active(void) { return phase != STORY_LAB_OFF; }
static void *exhibition_get_tmpdb_match(void) { return &tmpdb_minutes; }
static void set_match_time(void *match, uint32_t minutes) { *(uint32_t *)match=minutes; }
static void (*exhibition_match_set_match_time)(void *,uint32_t)=set_match_time;
static void scene_runtime_note(const char *section, const char *message) {
  assert(*section && *message);
}
static void *mini_footballer_pointer(const void *ptr, size_t index) {
  void *value;
  memcpy(&value, (const uint8_t *)ptr + index, sizeof(value));
  return value;
}
static void pad_back(void *p) { assert(p); ++pause_calls; }
static void exec_return(void *p) { assert(p); ++native_returns; }
static void (*match_pause_pad_event_back)(void *)=pad_back;
static void (*match_story_pause_exec_return)(void *)=exec_return;
static uint32_t disp(void *p, uint32_t index) {
  assert(p == model && index <= 3u);
  ++name_calls;
  return 1u;
}
static uint32_t (*match_story_cursor_name_disp_original)(void *, uint32_t)=disp;
static void match_stamina_publish_from_model(void *p, uint32_t side) {
  assert(p == model && side == 0u); ++stamina_updates;
}
'''
    functions = "\n".join(function(story, name) for name in (
        "mini_story_match_length", "mini_story_finish_spectator_clock", "pes_controller_story_spectating"))
    functions += "\n" + "\n".join(function(hooks, name) for name in (
        "match_pause_resume_play", "pes_story_cursor_name_get_disp"))
    checks = r'''
int main(void) {
  uint8_t *env_ptr=env, *info_ptr=info;
  memcpy(registry+0x590u, &env_ptr, sizeof(env_ptr));
  memcpy(model+0x18u, &info_ptr, sizeof(info_ptr));
  story_lab_fixture=(MiniStoryFixture){.kind=MINI_STORY_LEAGUE,.length=5u};
  phase=STORY_LAB_BENCH;
  story_lab_career=story_lab_clock_verified=1u;
  assert(mini_story_match_length()==3u);
  story_lab_fixture.starter=1u;
  assert(mini_story_match_length()==5u);
  story_lab_fixture.starter=0u;
  memset(env,0x5a,sizeof(env));
  uint8_t expected[sizeof(env)];
  memcpy(expected, env, sizeof(env));
  const float before=3.f, after=5.f;
  memcpy(env+0x58u, &before, sizeof(before));
  memcpy(expected+0x58u, &after, sizeof(after));

  assert(match_pause_resume_play(model));
  assert(native_returns==1u && pause_calls==0u && pause_resume_transition_tick==10u);
  info[0x1a32u]=1u;
  match_stamina_anchor_seen_tick[0]=10u;
  assert(!pes_story_cursor_name_get_disp(model,0u));
  assert(!info[0x1a32u] && !match_stamina_anchor_seen_tick[0] && stamina_updates==1u);
  assert(pes_story_cursor_name_get_disp(model,2u) && name_calls==1u);

  phase=STORY_LAB_PLAYER;
  assert(mini_story_match_length()==5u);
  mini_story_finish_spectator_clock(registry);
  assert(!memcmp(env,expected,sizeof(env)));
  assert(tmpdb_minutes==5u);
  assert(pes_story_cursor_name_get_disp(model,0u) && name_calls==2u);
  phase=STORY_LAB_OFF;
  assert(match_pause_resume_play(model) && pause_calls==1u);
}
'''
    driver, exe = tmp_path / "spectator.c", tmp_path / "spectator.exe"
    driver.write_text(stubs + functions + checks, encoding="utf-8")
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source"), str(driver), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=15)


def test_story_camera_selects_player_from_a_private_native_snapshot():
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    story = (ROOT / "source/mini_soccer_story_native.inc").read_text(encoding="utf-8")
    footballer = (ROOT / "source/mini_soccer_footballer.inc").read_text(encoding="utf-8")
    notes = re.search(r"enum \{\s*STORY_ENTRY_WRITER.*?\};", story, re.S)[0]
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef enum { STORY_LAB_OFF, STORY_LAB_BENCH, STORY_LAB_PLAYER, STORY_LAB_OUT } StoryLabPhase;
static uint32_t story_lab_entry_notes, story_lab_cursor_slot=1, story_lab_cursor_personal=7;
static uint32_t plugin=5, notes;
static StoryLabPhase phase=STORY_LAB_BENCH;
static StoryLabPhase mini_story_lab_phase(void) { return phase; }
static uint32_t plugin_id(void *camera) { assert(camera == &plugin); return plugin; }
static uint32_t (*story_lab_camera_plugin_id)(void *)=plugin_id;
static void scene_runtime_note(const char *section, const char *message) {
  assert(!strcmp(section, "mini story lab") && *message); ++notes;
}
''' + notes + "\n" + function(footballer, "mini_footballer_read") + "\n" + "\n".join(
        function(story, name) for name in ("mini_story_lab_owns_cursor",
            "mini_story_lab_cursor_has_player", "mini_story_lab_first_entry_note",
            "pes_story_camera_env")) + r'''
int main(void) {
  uint8_t env[0x90], expect[0x90], match[0x1800]={0}, cursor[0x156c]={0};
  uint8_t *home=cursor+0xa0;
  memset(env,0x5a,sizeof(env));
  env[0x44]=5; env[0x45]=0;
  memcpy(expect,env,sizeof(env));
  assert(pes_story_camera_env(env, match, cursor, &plugin) == env);
  phase=STORY_LAB_PLAYER;
  assert(pes_story_camera_env(env, match, cursor, &plugin) == env);
  assert(notes == 0);
  home[0x18]=7; home[0x20]=home[0x24]=6; home[0x6c]=3;
  cursor[0x150c]=3;
  match[0x170e]=1;
  const uint8_t *selected=pes_story_camera_env(env, match, cursor, &plugin);
  assert(selected != env && notes == 1);
  assert(!memcmp(env,expect,sizeof(env)));
  expect[0x44]=8; expect[0x45]=1;
  assert(!memcmp(selected,expect,sizeof(env)));
  assert(!memcmp(pes_story_camera_env(env, match, cursor, &plugin),expect,sizeof(env)));
  assert(notes == 1);
  plugin=8;
  pes_story_camera_env(env, match, cursor, &plugin);
  pes_story_camera_env(env, match, cursor, &plugin);
  assert(notes == 2);
  phase=STORY_LAB_OUT;
  assert(pes_story_camera_env(env, match, cursor, &plugin) == env);
  memcpy(env,expect,sizeof(env));
  selected=pes_story_camera_env(env, match, cursor, &plugin);
  assert(selected != env && selected[0x44] == 5 && selected[0x45] == 0);
  assert(!memcmp(env,expect,sizeof(env)));
}
'''
    build_and_run(compiler, code)


def test_story_tracks_completed_passes_from_writer_before_hud_refresh():
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    source = (ROOT / "source/mini_soccer_story_native.inc").read_text(encoding="utf-8")
    code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
enum { MINI_STORY_TACKLES, MINI_STORY_PASSES, MINI_STORY_SHOTS, MINI_STORY_GOALS };
static uint32_t story_lab_member = 29u, story_lab_played, story_lab_stats[4];
static unsigned active = 1u;
typedef struct { unsigned attempts[40], completed[40]; } Stats;
static int mini_story_lab_active(void) { return active; }
static const void *player(const void *stats, uint32_t side, uint32_t member) {
  assert(side == 0 && member == 29u);
  return &((const Stats *)stats)->completed[member];
}
static uint32_t data(const void *count, uint32_t kind, uint32_t half) {
  assert(half == 5u);
  return kind == 0x17u ? *(const unsigned *)count : 0u;
}
static void write_pass(void *record, void *stats, const void *registry, const void *event) {
  const unsigned *pass = event;
  assert(record && registry);
  ++((Stats *)stats)->attempts[pass[0]];
  ((Stats *)stats)->completed[pass[0]] += pass[1];
}
static const void *(*pause_stats_player)(const void *, uint32_t, uint32_t) = player;
static uint32_t (*pause_player_data)(const void *, uint32_t, uint32_t) = data;
static void (*story_lab_update_pass_original)(void *, void *, const void *, const void *) = write_pass;
''' + "\n".join(function(source, name) for name in (
        "mini_story_lab_stats_player", "mini_story_lab_snapshot_passes",
        "mini_story_lab_update_pass", "mini_story_lab_stats_snapshot")) + r'''
int main(void) {
  Stats current = {0}, stale = {0};
  const unsigned completed[] = {29u,1u}, missed[] = {29u,0u}, teammate[] = {3u,1u};
  mini_story_lab_update_pass(&current,&current,&current,teammate);
  assert(story_lab_stats[MINI_STORY_PASSES] == 0u);
  story_lab_played = 1u;
  mini_story_lab_update_pass(&current,&current,&current,missed);
  mini_story_lab_update_pass(&current,&current,&current,teammate);
  assert(story_lab_stats[MINI_STORY_PASSES] == 0u);
  mini_story_lab_update_pass(&current,&current,&current,completed);
  mini_story_lab_update_pass(&current,&current,&current,completed);
  assert(story_lab_stats[MINI_STORY_PASSES] == 2u && current.attempts[29] == 3u);
  mini_story_lab_stats_snapshot(&stale);
  mini_story_lab_stats_snapshot(&current);
  assert(story_lab_stats[MINI_STORY_PASSES] == 2u);
  active = 0u;
  mini_story_lab_update_pass(&current,&current,&current,completed);
  assert(story_lab_stats[MINI_STORY_PASSES] == 2u && current.completed[29] == 3u);
}
'''
    build_and_run(compiler, code)


def test_story_appearance_selection_reaches_the_native_part_loaders():
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    profile = (ROOT / "source/mini_soccer_story_profile.inc").read_text(encoding="utf-8")
    code = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static struct { unsigned faces, hairs, face[256]; char hair[256][32]; } story_profile_catalog;
static unsigned char actor[0x380];
static uintptr_t hair_methods[0x8a0 / sizeof(uintptr_t) + 1];
static uintptr_t *hair_vtable = hair_methods;
static unsigned calls, black_hair_calls;
static char head[24], style[32];
static void real(void *p, const char *key) {
  assert(p == actor); snprintf(head,sizeof(head),"%s",key); ++calls;
}
static void hair(void *p, const char *key) {
  assert(p == actor); snprintf(style,sizeof(style),"%s",key); ++calls;
}
static void mini_story_profile_black_hair(void *p, void *component) {
  assert(p == actor && component == &hair_vtable && style[0]);
  ++black_hair_calls;
}
static void clear_hair(void *component, void *mesh, bool pose) {
  assert(component == &hair_vtable && !mesh && pose);
  style[0] = 0;
  ++calls;
}
static struct { void (*load_real)(void *, const char *);
  void (*load_montage)(void *, const char *); void (*load_hair)(void *, const char *);
} story_profile_native={real,real,hair};
''' + "\n".join(function(profile, name) for name in (
        "mini_story_profile_model_key", "mini_story_profile_load_model")) + r'''
int main(void) {
  hair_methods[0x8a0 / sizeof(uintptr_t)] = (uintptr_t)clear_hair;
  void *hair_component=&hair_vtable;
  memcpy(actor+0x370,&hair_component,sizeof(hair_component));
  story_profile_catalog.faces=story_profile_catalog.hairs=256;
  story_profile_catalog.face[122]=113596;
  strcpy(story_profile_catalog.hair[230],"st_sg_up_19_NM");
  char key[16];
  assert(mini_story_profile_model_key(key,122,230));
  mini_story_profile_load_model(actor,key);
  assert(calls==2 && !strcmp(head,"113596") && !strcmp(style,"st_sg_up_19_NM"));
  assert(mini_story_profile_model_key(key,0,230));
  mini_story_profile_load_model(actor,key);
  assert(calls==4 && !strcmp(head,"fnx_story_base"));
  assert(mini_story_profile_model_key(key,122,0));
  mini_story_profile_load_model(actor,key);
  assert(calls==6 && !strcmp(head,"113596") && !style[0]);
  mini_story_profile_load_model(actor,"40937");
  assert(calls==7 && !strcmp(head,"40937"));
  assert(black_hair_calls==2);
}
'''
    build_and_run(compiler, code)


def test_native_camera_switches_between_wide_and_player_plugins(native):
    _, machine, api, regs = native
    change = 0x6654D78
    uc, mapping = machine(((change, 612, 0x7EA9FB27),))
    control, camera, env = 0x1001000, 0x1001800, 0x1002000
    match, record, plugin = 0x1003000, 0x1005000, 0x1006000
    uc.mem_write(control, struct.pack("<Q", camera))
    uc.mem_write(match + 0x116C, struct.pack("<I", 1))
    mapping(0x9584DA8, 8)
    uc.mem_write(0x9584DA8, struct.pack("<Q", 0x1007000))
    allocate, vertical, wide, install = 0x38B8D60, 0x38D24C0, 0x38D2DE0, 0x38DC790
    for address in (0x38F5AA0, 0x38ABEC0, allocate, vertical, wide, install):
        mapping(address, 4)
        uc.mem_write(address, struct.pack("<I", 0xD65F03C0))
    switched = []

    def capture(machine, address, _size, _data):
        if address == allocate:
            machine.reg_write(regs.UC_ARM64_REG_X0, plugin)
        elif address in (vertical, wide):
            switched.append((address, machine.reg_read(regs.UC_ARM64_REG_W1)))
        elif address == install:
            assert machine.reg_read(regs.UC_ARM64_REG_X0) == camera
            assert machine.reg_read(regs.UC_ARM64_REG_X1) == plugin

    uc.hook_add(api.UC_HOOK_CODE, capture)
    for old, desired, expected in ((5, 5, []), (5, 8, [(vertical, 8)]),
                                    (8, 5, [(wide, 5)])):
        switched.clear()
        uc.mem_write(env + 0x44, bytes([desired]))
        _run(uc, regs, change, control, old, match, record, env, 0, 0, 0)
        assert switched == expected


def test_story_queues_on_native_writer_and_confirms_live_order(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    source = (ROOT / "source/mini_soccer_story_native.inc").read_text(encoding="utf-8")
    footballer = (ROOT / "source/mini_soccer_footballer.inc").read_text(encoding="utf-8")
    driver = tmp_path / "story_entry.c"
    code = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mini_soccer_story.h"
typedef enum { STORY_LAB_OFF, STORY_LAB_BENCH, STORY_LAB_PLAYER, STORY_LAB_OUT } StoryLabPhase;
typedef struct { unsigned admitted, ready, plan_slot[11]; } MiniSoccerNativeTeam;
static MiniSoccerNativeTeam mini_soccer_native_teams[2];
static MiniStoryFixture story_lab_fixture;
static uint32_t story_lab_phase, story_lab_career=1u, story_lab_member=29u;
static uint32_t story_lab_cursor_slot=24u, story_lab_entry_notes;
static uint32_t story_lab_cursor_personal, story_lab_entering, story_lab_clock_pending;
static uint8_t story_lab_cursor_flags[3];
static void *story_lab_cursor_info;
static uint32_t story_lab_last_requested=UINT32_MAX, story_lab_entry, story_lab_played;
static uint32_t mini_footballer_member, mini_footballer_actor, mini_footballer_waiting_plan=1u;
static uint32_t mini_footballer_use_live_entry;
static uint32_t pause_scores[2], minute, clock_handoff, fixed_handoff, updates, timers, footballer_active;
static uint8_t global[0x2aa0], cursor[0x1600], writable_cursor[0x1600], match[0x1800], owner[0x20], self[16];
static uint8_t read_team[0xe0], write_team[0xe0];
static uint32_t orders[40];
static int mini_story_lab_active(void) { return story_lab_phase!=STORY_LAB_OFF; }
static const void *mini_soccer_native_registry(void) { return global; }
static int mini_soccer_players_setup_failed(void) { return 0; }
static const void *mini_footballer_get_orders(const void *registry, uint32_t side) {
  assert(registry==global && side==0u); return orders;
}
static void *mini_footballer_pointer(const void *p, size_t off) {
  void *value; memcpy(&value,(const uint8_t *)p+off,sizeof(value)); return value;
}
static uint32_t mini_footballer_read(const void *p, size_t off) {
  uint32_t value; memcpy(&value,(const uint8_t *)p+off,sizeof(value)); return value;
}
static void put_ptr(uint8_t *p, size_t off, void *value) {
  memcpy(p+off,&value,sizeof(value));
}
static void put_word(uint8_t *p, size_t off, uint32_t value) {
  memcpy(p+off,&value,sizeof(value));
}
static void mini_footballer_write(void *p, size_t off, uint32_t value) { put_word(p,off,value); }
static uint32_t story_lab_minute(const void *p) { assert(p==global); return minute; }
static uint32_t story_lab_order_member(const void *p, uint32_t i) { return ((const uint32_t *)p)[i]; }
static uint32_t mini_soccer_native_order(const void *p, uint32_t member) {
  for (uint32_t i=0u;i<40u;++i) if (story_lab_order_member(p,i)==member) return i;
  return 255u;
}
static uint32_t mini_footballer_get_player(const void *p, uint32_t member) {
  const uint32_t order=mini_soccer_native_order(p,member); return order<11u ? order : 255u;
}
static int story_lab_can_change(const void *p, uint32_t order, uint32_t member, const void *c) {
  assert(p==orders && c==cursor); return story_lab_order_member(p,order)==member;
}
static uint32_t story_lab_is_selected(const void *q, uint32_t member) {
  return mini_footballer_read(q,0u) &&
      (mini_footballer_read(q,8u)==member || mini_footballer_read(q,12u)==member);
}
static uint32_t story_lab_add_reserve(void *q, uint32_t reason, uint32_t in, uint32_t out) {
  assert(q==write_team+0x90u && reason==1u && in==29u && out==6u);
  put_word(q,0u,1u); put_word(q,4u,reason); put_word(q,8u,out); put_word(q,12u,in);
  return 1u;
}
static const void *story_lab_player_info(const void *p, uint32_t actor) {
  assert(p==global && actor==6u); return &orders[actor];
}
static unsigned story_lab_energy(const void *p) { assert(p==&orders[6]); return 100u; }
static const void *get_team(const void *p, uint32_t side) {
  assert(p==global && side==0u); return read_team;
}
static const void *(*match_global_registry_get_team_ai_info)(const void *, uint32_t)=get_team;
static int mini_soccer_footballer_begin(uint32_t seed) { assert(seed==minute); return footballer_active=1u; }
static void mini_soccer_footballer_end(void) { footballer_active=0u; }
static int mini_soccer_footballer_active(void) { return footballer_active; }
static void mini_soccer_footballer_cursor_info_ready(void *p) {
  assert(p==writable_cursor && !writable_cursor[0x0du]);
  assert(!mini_footballer_read(p,0x10u) && mini_footballer_read(p,0x18u)==7u && writable_cursor[3]==2u);
  writable_cursor[0x6cu]=3u;
  put_word(p,0x1508u,3u);
  put_word(p,0x20u,mini_footballer_actor);
  put_word(p,0x24u,mini_footballer_actor);
  ++fixed_handoff;
}
static void mini_story_finish_spectator_clock(const void *p) { assert(p==global); ++clock_handoff; }
static void scene_runtime_note(const char *section, const char *message) { assert(*section && *message); }
static void pause_resume_reveal(void) { }
static void story_lab_flow_timer_original(void *p) { assert(p==self); ++timers; }
static void story_lab_team_update_original(void *p, const void *registry, void *q) {
  assert(p==self && registry==global && q); ++updates;
}
static void story_lab_cursor_update_original(void *p,const void *registry,void *teams,void *q) {
  assert(p==self && registry==global && teams==write_team && q==writable_cursor);
  // The native update should see the restored owner even on the first frame.
  assert(!writable_cursor[0x0du] && mini_footballer_read(q,0x18u)==7u);
  assert(mini_footballer_read(q,0x20u)==6u);
  put_word(q,0x18u,32u);
}
'''
    notes = re.search(r"enum \{\s*STORY_ENTRY_WRITER.*?\};", source, re.S)[0]
    code += "\n".join(function(footballer, name) for name in (
        "mini_footballer_store_player", "mini_footballer_home_slot"))
    code += "\n" + notes + "\n" + "\n".join(function(source, name) for name in (
        "mini_story_lab_phase", "mini_story_lab_first_entry_note",
        "mini_story_lab_parked_cursor",
        "mini_story_lab_restore_home_cursor", "mini_story_lab_cursor_ready",
        "mini_story_lab_owns_cursor", "mini_story_lab_cursor_has_player",
        "mini_story_lab_accepts_pad", "mini_story_lab_update_lineup", "mini_story_lab_cursor_update",
        "mini_story_lab_flow_timer", "mini_story_lab_team_update"))
    code += r'''
int main(void) {
  put_ptr(global,0x4f0u,match); put_ptr(global,0x310u,cursor);
  put_ptr(global,0x2a70u,owner); put_word(owner,0u,1u);
  put_ptr(owner,8u,read_team); put_ptr(owner,0x18u,write_team);
  put_word(match,0x116cu,1u); match[0x1708u+6u]=1u;
  mini_soccer_native_teams[0]=(MiniSoccerNativeTeam){.ready=1u,.admitted=1u<<6,.plan_slot={[6]=4u}};
  for (unsigned i=0u;i<40u;++i) orders[i]=i;
  story_lab_phase=STORY_LAB_BENCH;
  story_lab_fixture=(MiniStoryFixture){.kind=MINI_STORY_LEAGUE,.earliest=40u,.deadline=55u};
  memset(writable_cursor,0xff,sizeof(writable_cursor));
  writable_cursor[0]=writable_cursor[6]=writable_cursor[0x0du]=0u;
  writable_cursor[3]=2u;
  put_word(writable_cursor,0x10u,0u); put_word(writable_cursor,0x18u,7u);
  mini_story_lab_cursor_ready(writable_cursor);
  assert(story_lab_cursor_slot==0u && writable_cursor[0x0du]==1u);
  assert(mini_footballer_read(writable_cursor,0x10u)==UINT32_MAX);
  assert(!mini_story_lab_accepts_pad(writable_cursor,6u));
  memcpy(cursor,writable_cursor,sizeof(cursor));
  minute=44u;
  mini_story_lab_team_update(self,global,write_team);
  assert(!mini_footballer_read(write_team,0x90u));
  minute=45u;
  mini_story_lab_team_update(self,global,read_team);
  assert(!mini_footballer_read(read_team,0x90u));
  mini_story_lab_team_update(self,global,write_team);
  mini_story_lab_team_update(self,global,write_team);
  assert(updates==4u && mini_footballer_read(write_team,0x90u)==1u);
  assert(!mini_footballer_read(read_team,0x90u) && cursor[0x0du]==1u);
  memcpy(read_team,write_team,sizeof(read_team));
  mini_story_lab_update_lineup(NULL);
  assert((story_lab_entry_notes&STORY_ENTRY_PUBLISHED) && !story_lab_played);
  minute=49u;
  orders[6]=29u; orders[29]=6u;
  put_word(match,0x116cu,3u);
  mini_soccer_native_teams[0].admitted=0u;
  assert(!clock_handoff && !fixed_handoff);
  memcpy(writable_cursor,cursor,sizeof(cursor));
  // A native reset can clear the ID. A preexisting sample may have put pad 0
  // back onto that same HOME seat while the CPU flag was still set.
  put_word(writable_cursor,0x18u,32u);
  put_word(writable_cursor,0x10u,0u);
  writable_cursor[3]=1u;
  mini_story_lab_cursor_update(self,global,write_team,writable_cursor);
  assert(fixed_handoff==2u && cursor[0x0du]==1u);
  assert(story_lab_entering && story_lab_phase==STORY_LAB_PLAYER);
  assert(story_lab_clock_pending && mini_footballer_use_live_entry);
  memcpy(cursor,writable_cursor,sizeof(cursor));
  minute=50u;
  mini_story_lab_flow_timer(self);
  assert(!clock_handoff && story_lab_clock_pending);
  put_word(match,0x116cu,1u);
  mini_story_lab_flow_timer(self);
  assert(timers==2u && story_lab_phase==STORY_LAB_PLAYER);
  assert(story_lab_played && story_lab_entry==49u && mini_footballer_actor==6u);
  assert(mini_footballer_member==29u && !mini_footballer_waiting_plan);
  assert(clock_handoff==1u && fixed_handoff==2u);
  assert(!mini_story_lab_accepts_pad(cursor,5u));
  assert(mini_story_lab_accepts_pad(cursor,6u));
  assert(story_lab_entry_notes&STORY_ENTRY_P1_INPUT);
}
'''
    exe = tmp_path / "story_entry.exe"
    driver.write_text(code, encoding="utf-8")
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source"), str(driver),
                    str(ROOT / "source/mini_soccer_story.c"),
                    str(ROOT / "source/mini_soccer_competition.c"),
                    str(ROOT / "source/league_tournament.c"),
                    str(ROOT / "source/cup_tournament.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=15)


def test_native_story_model_body_labels_round_trip(native):
    read, machine, _, registers = native
    get_data, set_data = 0x6D51970, 0x6D51FCC
    uc, mapping = machine(((get_data, 1628, 0x0EDE79EB), (set_data, 5644, 0xC37A9D99)))
    table = 0x8217360
    mapping(table, 432)
    uc.mem_write(table, read(table, 432))
    player, value = 0x1001000, 0x1002000
    original = bytes([0x35]) * 0x120
    uc.mem_write(player, original)
    for label, number in ((46, 183), (47, 77)):
        _run(uc, registers, set_data, player, label, number)
    assert uc.mem_read(player + 2, len(original) - 2) == original[2:]
    for label, number in ((46, 183), (47, 77)):
        _run(uc, registers, get_data, player, label, value)
        assert struct.unpack("<I", uc.mem_read(value, 4))[0] == number


def test_story_match_profile_pins_match_owned_runtime(native):
    _, machine, _, _ = native
    source = (ROOT / "source/mini_soccer_story_profile.inc").read_text(encoding="utf-8")
    pins = [(int(address, 16), int(size), int(digest, 16))
            for address, size, digest in re.findall(
                r"\{0x([0-9a-f]+)u,(\d+)u,0x([0-9a-f]+)u\}", source)]
    assert pins
    machine(pins)


def test_stock_preview_mesh_load_and_appearance_updates(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    count = 9  # Body, boots, four faces and three non-bald hairstyles.
    header = struct.pack("<8s2I", b"FNXSP151", 4, 4)
    first = len(header) + count * 16
    texture = first + count * 3 * 28
    index = b"".join(struct.pack("<4I", first + i * 84, texture, 3, 0x808080)
                     for i in range(count))
    vertices = b"".join(
        struct.pack("<6fI", x, y, z, .5, .5, 1., 0)
        for height, z in ((.55, 0.), (.10, 0.), (1.60, .10), (1.62, .10),
                          (1.56, .10), (1.59, .10), (1.73, .12), (1.74, .12), (1.75, .12))
        for x, y in ((-.14, height), (.14, height), (0., height + .2))
    )
    packed = header + index + vertices + bytes([220, 190, 160, 255]) * (192 * 192)
    (tmp_path / "player.mesh").write_bytes(packed)
    (tmp_path / "truncated.mesh").write_bytes(packed[:-1])
    source = tmp_path / "test.c"
    source.write_text(r'''
#include <assert.h>
#include <string.h>
#include "mini_soccer_player_preview.h"
int main(void) {
  MiniPlayerPreview model = {0}, rejected = {0};
  assert(!mini_player_preview_load(&rejected, "truncated.mesh"));
  assert(!rejected.bank.file);
  assert(mini_player_preview_load(&model, "player.mesh"));
  assert(model.faces == 4u && model.hairstyles == 4u);
  static uint8_t original[MINI_PREVIEW_SIZE*MINI_PREVIEW_SIZE*4u], edited[sizeof(original)];
  static float depth[MINI_PREVIEW_SIZE*MINI_PREVIEW_SIZE];
  MiniStoryPlayer player = {.height=175, .weight=70};
  mini_player_preview_render(&model, &player, MINI_PREVIEW_FULL_BODY, original, depth);
  assert(original[4u*(219u*MINI_PREVIEW_SIZE+160u)+3u] == 255u);
  assert(original[3] == 0u);
  player.hair = 1u;
  mini_player_preview_render(&model, &player, MINI_PREVIEW_UPPER_BODY, edited, depth);
  assert(memcmp(original, edited, sizeof(original)) != 0);
  memcpy(original, edited, sizeof(original));
  player.face = 2u;
  mini_player_preview_render(&model, &player, MINI_PREVIEW_UPPER_BODY, edited, depth);
  assert(memcmp(original, edited, sizeof(original)) != 0);
  assert(model.parts[2].asset == 4u && model.parts[3].asset == 6u);
  mini_player_preview_free(&model);
  assert(!model.bank.file && !model.parts[2].vertices);
}
''', encoding="utf-8")
    binary = tmp_path / "preview.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source"), str(source),
                    str(ROOT / "source/mini_soccer_player_preview.c"), "-lm",
                    "-o", str(binary)], check=True)
    subprocess.run([str(binary)], cwd=tmp_path, check=True)


def test_story_binding_uses_the_current_native_order_and_only_changes_its_match_slot(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    source = (ROOT / "source/mini_soccer_story_native.inc").read_text(encoding="utf-8")
    code = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mini_soccer_story.h"
static MiniStoryFixture story_lab_fixture;
static MiniStoryPlayer story_lab_profile;
static unsigned story_lab_career, story_lab_member = 255u, published_id;
static unsigned char match[0x1248u + 40u * 0x380u], team[0x400u];
static unsigned orders[40];
static int mini_story_lab_active(void) { return 1; }
static uint32_t mini_footballer_read(const void *ptr, size_t pos) {
  uint32_t value;
  memcpy(&value, (const unsigned char *)ptr + pos, sizeof(value));
  return value;
}
static void scene_runtime_note(const char *section, const char *message) {
  assert(*section && *message);
}
static void *exhibition_matchplan_common_side(unsigned side) {
  assert(side == 0u);
  return orders;
}
static unsigned char *get_team(void *context, const uint32_t *side) {
  assert(context == match && *side == 0u);
  return team;
}
static const void *get_player(const void *context, const uint32_t *side, const uint32_t *member) {
  assert(context == match && *side == 0u);
  return match + 0x1248u + *member * 0x380u;
}
static unsigned get_count(const void *plan) { assert(plan == orders); return 19u; }
static unsigned get_member(const void *plan, unsigned order) {
  assert(plan == orders);
  return orders[order];
}
static void mini_story_profile_apply(void *record, const MiniStoryPlayer *profile,
    const uint8_t ratings[MINI_STORY_RATING_COUNT]) {
  assert(ratings == story_lab_fixture.ratings && ratings[MINI_STORY_SPEED] == 72u);
  memcpy((unsigned char *)record + 0x38u, profile->name, sizeof(profile->name));
}
static void mini_story_profile_bind_match(unsigned id, const MiniStoryPlayer *profile) {
  assert(profile == &story_lab_profile);
  published_id = id;
}
static unsigned char *(*exhibition_tmpdb_match_get_team)(void *, const uint32_t *) = get_team;
static const void *(*match_tmpdb_match_get_player)(const void *, const uint32_t *, const uint32_t *) = get_player;
static unsigned (*matchplan_common_get_player_num)(const void *) = get_count;
static unsigned (*matchplan_common_get_member_id)(const void *, unsigned) = get_member;
'''
    code += function(source, "mini_story_match_order") + function(source, "mini_story_match_bind")
    code += r'''
int main(void) {
  for (unsigned i = 0; i < 19u; ++i) {
    const uint32_t id = 700u + i;
    orders[i] = i;
    memcpy(match + 0x1248u + i * 0x380u + 0x30u, &id, sizeof(id));
    memcpy(team + 0x114u + i * 8u, &id, sizeof(id));
  }
  story_lab_career = 1;
  story_lab_fixture.ratings[MINI_STORY_SPEED] = 72u;
  story_lab_profile = (MiniStoryPlayer){.name = "Ari Pratama", .role = MINI_STORY_MIDFIELDER, .shirt = 27u};
  orders[11] = 16u; orders[16] = 11u;
  team[0x25cu + 15u * 2u] = 27u;
  assert(mini_story_match_bind(match));
  assert(story_lab_member == 16u && published_id == 716u);
  assert(!strcmp((char *)match + 0x1248u + 16u * 0x380u + 0x38u, "Ari Pratama"));
  assert(team[0x25cu + 16u * 2u] == 28u && team[0x25cu + 15u * 2u] == 27u);
  assert(!match[0x1248u + 11u * 0x380u + 0x38u]);
  memset(team + 0x114u + 7u * 8u, 0, 4u);
  story_lab_fixture.starter = 1u;
  assert(!mini_story_match_bind(match));
  assert(published_id == 716u && !match[0x1248u + 7u * 0x380u + 0x38u]);
  return 0;
}
'''
    driver, exe = tmp_path / "bind.c", tmp_path / "bind.exe"
    driver.write_text(code, encoding="utf-8")
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source"), str(driver), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=15)
