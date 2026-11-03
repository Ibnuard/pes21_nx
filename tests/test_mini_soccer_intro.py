"""Stock entrance isolation, ownership and bounded native ABI verification."""
import copy
import re
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from build_mini_soccer_intro import combine, fnv
from fixdemo_scene_table import parse_scene_table, serialize_scene_table
from test_fixdemo_scene_table import table_fixture


def fixture():
    current = table_fixture()
    current.update(condition_count=10, file_count=10)
    current["cuts"][0]["variants"][0].update(
        conditions=[256] + [0]*9, files=["own_walkout.fdc"] + [""]*9)
    stock = copy.deepcopy(current)
    stock["scenes"][0]["name"] = "ENT_MOBILE_CMN"
    stock["cuts"][0]["variants"][0]["files"][0] = "own_stock.fdc"
    return current, stock


def test_stock_append_preserves_existing_scene_cut_and_end_lifecycle():
    current, stock = fixture()
    before = copy.deepcopy((current, stock))
    result = combine(current, stock)
    assert (current, stock) == before
    assert result["cuts"][0] == current["cuts"][0]
    assert result["scenes"][0] == current["scenes"][0]
    assert result["cuts"][1]["id"] == result["scenes"][1]["id"] == 0x10002
    rows = result["scenes"][1]["cuts"]
    assert [row["cut_id"] for row in rows] == [0x10002, 0]
    assert rows[-1] == stock["scenes"][0]["cuts"][-1]
    assert parse_scene_table(serialize_scene_table(result), 1) == result


@pytest.mark.parametrize("bad", ["kind", "controls", "stock", "terminal"])
def test_unreviewed_entrance_inputs_are_rejected(bad):
    current, stock = fixture()
    if bad == "kind": current["kind"] = 7
    if bad == "controls": current["has_controls"] = True
    if bad == "stock": stock["scenes"][0]["name"] = "OTHER"
    if bad == "terminal": stock["scenes"][0]["cuts"][-1]["cut_id"] = 123
    with pytest.raises(ValueError): combine(current, stock)


def test_runtime_parser_owns_only_native_allocation_and_mode_selects_its_scene(tmp_path):
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc: pytest.skip("Host C compiler required")
    original = b"project entrance input"
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define PES_MINI_SOCCER_EXPERIMENT 1
#define PESNX_MINI_SOCCER_INTRO_HOST_TEST 1
#define FNX_MINI_SOCCER_INTRO_DATA_H 1
'''+ f'#define MINI_INTRO_ORIGINAL_BYTES {len(original)}u\n#define MINI_INTRO_ORIGINAL_FNV {fnv(original)}u\n' + r'''
#define MINI_INTRO_TABLE_BYTES 12u
static int active, calls, allocations, failures, fail_alloc, retired;
static void *allocated;
static int mini_soccer_active(void) {return active;}
static void scene_runtime_note(const char *area,const char *text) {(void)area;(void)text;}
static void fatal_error(const char *text) {(void)text;failures++;}
#include "mini_soccer_intro.inc"
static void *allocate(uint32_t size,uint32_t align) {
  assert(size==12 && !align); if(fail_alloc)return NULL;
  allocated=malloc(size);allocations++;return allocated;
}
static void release_old(void *p) {assert(p!=allocated);retired++;free(p);}
static uint64_t size(void *file) {return MINI_INTRO_ORIGINAL_BYTES;}
static void *data(void *file) {return file;}
static void setup(void *body) {
  calls++;
  void **memory=(void **)((uint8_t *)body+0x78);
  if(*memory) {assert(*memory==allocated);free(*memory);*memory=NULL;}
  *(void **)((uint8_t *)body+0x70)=NULL;
}
static void scene(void *entrance) {**(uint32_t **)((uint8_t *)entrance+8)=0x10001;}
int main(void) {
  unsigned char body[0x180]={0},entrance[16]={0};
  char original[]="project entrance input";
  uint32_t scene_id=0;
  *(void **)(entrance+8)=&scene_id;
  mini_intro_alloc=allocate;mini_intro_free=release_old;
  mini_intro_file_size=size;mini_intro_file_body=data;
  mini_intro_setup_original=setup;mini_intro_scene_original=scene;
  *(uint32_t *)(body+0x178)=7;*(void **)(body+0x70)=original;
  mini_intro_setup(body);assert(calls==1 && !allocations && !mini_intro_loaded);
  *(uint32_t *)(body+0x178)=1;*(void **)(body+0x70)=original;
  mini_intro_setup(body);assert(calls==2 && allocations==1 && mini_intro_loaded);
  assert(!*(void **)(body+0x78) && !*(void **)(body+0x70));
  active=0;mini_intro_scene(entrance);assert(scene_id==0x10001 && !failures);
  active=1;mini_intro_scene(entrance);assert(scene_id==0x10002 && !failures);
  active=0;mini_intro_scene(entrance);assert(scene_id==0x10001 && !failures);
  original[0]='X';*(void **)(body+0x70)=original;
  mini_intro_setup(body);assert(calls==3 && allocations==1 && !mini_intro_loaded);
  active=1;mini_intro_scene(entrance);assert(failures==1 && scene_id==0x10001);
  original[0]='p';fail_alloc=1;*(void **)(body+0x70)=original;
  mini_intro_setup(body);assert(calls==4 && !mini_intro_loaded);
  fail_alloc=0;
  void *old=malloc(MINI_INTRO_ORIGINAL_BYTES);
  memcpy(old,original,MINI_INTRO_ORIGINAL_BYTES);
  *(void **)(body+0x78)=old;*(uint64_t *)(body+0x80)=MINI_INTRO_ORIGINAL_BYTES;
  mini_intro_setup(body);
  assert(calls==5 && allocations==2 && retired==1 && mini_intro_loaded);
  assert(!*(void **)(body+0x78));
  mini_intro_scene(entrance);assert(scene_id==0x10002 && failures==1);
  return 0;
}
'''
    source, exe = tmp_path/"intro.c", tmp_path/"intro.exe"
    source.write_text(code)
    subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "-I", str(ROOT/"source"),
                    str(source), "-o", str(exe)], check=True, capture_output=True)
    subprocess.run([str(exe)], check=True, timeout=15)


def test_intro_uses_distinct_selector_without_replacing_start_end():
    text = (ROOT/"source/mini_soccer_intro.inc").read_text()
    assert "StartDemoEvent" not in text and "EndDemoEvent" not in text
    assert re.search(r"mini_intro_scene_original\(entrance\);\s*if \(!mini_soccer_active", text)
