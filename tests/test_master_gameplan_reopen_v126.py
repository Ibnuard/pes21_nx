"""Exercise repeated office entry through real career saves and shared editor code.

Native scene scheduling and SquadData containers are modeled. The frontend,
save/return, canonical preset bridge, restore transaction and root navigation
are the production functions; this is not a Switch menu-session test.
"""
from pathlib import Path
import re
import shutil
import subprocess

import pytest

from test_gameplan_editor import function, struct

ROOT = Path(__file__).resolve().parents[1]


@pytest.fixture(scope="module")
def office_reopen_probe(tmp_path_factory):
    cc = shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("Host C compiler required")
    hooks = (ROOT / "source/ue4_hooks.c").read_text()
    bridge = (ROOT / "source/manager_league_native_plan.inc").read_text()
    restore = (ROOT / "source/manager_league_native_restore.inc").read_text()
    header = (ROOT / "source/ue4_hooks.h").read_text()
    frontend = (ROOT / "tests/test_master_league_frontend.c").read_text()
    # Reuse only the synthetic catalog and controller-driven frontend helpers.
    catalog = frontend[:frontend.index("static uint32_t term_tenths")]
    definitions = "\n".join(line for line in (header + "\n" + hooks).splitlines()
        if re.match(r"#define (PES_PAUSE_INPUT_|PES_PREMATCH_|PES_GAMEPLAN_BUTTON_|"
                    r"PREMATCH_GAMEPLAN_(MAX_PLAYERS|NO_SELECTION))", line))
    stubs = (ROOT / "tests/master_gameplan_reopen_v126_stubs.inc").read_text()
    cases = (ROOT / "tests/master_gameplan_reopen_v126_cases.inc").read_text()
    production = "\n".join(function(hooks, name) for name in (
        "prematch_gameplan_reset_side", "exhibition_gameplan_reset",
        "exhibition_gameplan_begin_prematch", "prematch_gameplan_team_id",
        "prematch_gameplan_identity_scope", "prematch_gameplan_read_preset",
        "prematch_gameplan_snapshot", "prematch_gameplan_save_preset"))
    production += "\n" + function(bridge, "manager_league_native_plan_members_valid")
    production += "\n" + function(bridge, "manager_league_native_plan_snapshot_members")
    production += "\n" + function(restore, "manager_league_native_plan_rekey_settings")
    production += "\n" + "\n".join(function(hooks, name) for name in (
        "prematch_gameplan_restore", "prematch_gameplan_load_preset",
        "exhibition_gameplan_prepare_matchplan", "exhibition_prematch_hub_admit",
        "exhibition_gameplan_open_custom",
        "prematch_gameplan_process_root"))
    dispatcher = function(hooks, "main_menu_2p_prematch_hub_process_pending")
    start = dispatcher.index("  if (native_office_plan_editor()")
    end = dispatcher.index("\n  }\n", start) + len("\n  }\n")
    production += "\nstatic void office_dispatch(void){\n" + dispatcher[start:end] + "\n}\n"
    text = catalog + '\n#include "gameplan_native_settings.h"\n' + definitions
    text += "\n" + "\n".join(struct(hooks, name) for name in (
        "TmpdbFormationValue", "TmpdbMatchPlanSettingsValue",
        "PrematchGameplanPlayer", "PrematchGameplanSide"))
    text += "\n" + stubs + "\n" + production + "\n" + cases
    directory = tmp_path_factory.mktemp("master-gameplan-reopen-v126")
    source = directory / "office.c"
    source.write_text(text)
    exe = directory / "office.exe"
    compiled = subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-function", "-Wno-unused-variable", "-I", str(ROOT / "source"),
        str(source), *[str(ROOT / "source" / name) for name in (
            "master_league_frontend.c", "master_league.c", "master_league_save.c",
            "gameplan_preset.c", "league_tournament.c", "cup_tournament.c")],
        "-o", str(exe)], capture_output=True, text=True)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    return exe


@pytest.mark.parametrize("mode", ["reopen", "save-failure", "load-failure"])
def test_office_gameplan_save_back_and_repeated_entry(office_reopen_probe, tmp_path, mode):
    result = subprocess.run([str(office_reopen_probe), mode], cwd=tmp_path,
        capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
