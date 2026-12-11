"""Exercise scoped model choices and the compatible boot-time ABI."""
from pathlib import Path
import shutil

import pytest
from test_result_flow import build_and_run

ROOT = Path(__file__).resolve().parents[1]


def test_scoped_player_stadium_and_referee_choices():
    cc = shutil.which("gcc")
    if not cc:
        pytest.skip("host C compiler required")
    source = (ROOT / "source/model_quality_policy.inc").read_text()
    policy = source.split("static uint32_t model_quality_at_call", 1)[1]
    policy = "static uint32_t model_quality_at_call" + policy.split(
        "static __attribute__", 1)[0]
    build_and_run(cc, r"""
#include <assert.h>
#include <stdint.h>
static uintptr_t model_player_class_start=100, model_stadium_name_return=200;
static uintptr_t model_stadium_load_return=300;
static int player, stadium, model_quality_diagnostic_native;
static int video_player_detail(void) { return player; }
static int video_stadium_detail(void) { return stadium; }
""" + policy + r"""
int main(void) {
  assert(model_quality_at_call(2,100,0)==1);
  assert(model_quality_at_call(2,200,0)==2);
  assert(model_quality_at_call(2,400,0)==2);
  player=3; stadium=1;
  assert(model_quality_at_call(0,100,0)==2);
  assert(model_quality_at_call(0,120,0)==2);
  assert(model_quality_at_call(0,128,0)==2);
  assert(model_quality_at_call(2,300,0)==1);
  assert(model_quality_at_call(2,100,1)==1);
  assert(model_quality_at_call(1,400,0)==1);
  player=1; stadium=2;
  assert(model_quality_at_call(2,100,0)==0);
  assert(model_quality_at_call(0,200,0)==2);
  model_quality_diagnostic_native=1;
  assert(model_quality_at_call(2,100,0)==2);
}
""")


def test_exact_native_dispatch_sites():
    from test_referee_native_contract import RefereeNativeContractTests as native
    native.setUpClass()
    try:
        target = native.plts["_ZN8UESystem3Env10GetQualityEv"]
        sites = {
            "_ZN13UEPlayerModel8LoadImplEv": [0xa4, 0xb8, 0xc0],
            "_ZN14AStadiumLoader8GetFNameEv": [0x3c],
            "_ZN14AStadiumLoader10LoadedCallEv": [0x30],
        }
        for symbol, offsets in sites.items():
            for offset in offsets:
                site = native.symbols[symbol][0] + offset
                word = native.word(site)
                assert word >> 26 == 0x25
                branch = word & 0x03ffffff
                assert site + 4 * ((branch ^ 0x02000000) - 0x02000000) == target
    finally:
        native.tearDownClass()
