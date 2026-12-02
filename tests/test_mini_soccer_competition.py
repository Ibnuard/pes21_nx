from pathlib import Path
import shutil
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[1]


@pytest.fixture(scope="module")
def competition_binary(tmp_path_factory):
    compiler = shutil.which("gcc")
    if not compiler:
        pytest.skip("Host C compiler unavailable")
    output = tmp_path_factory.mktemp("mini-competition") / "competition.exe"
    subprocess.run([
        compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
        "-I", str(ROOT / "source"),
        str(ROOT / "tests/test_mini_soccer_competition.c"),
        str(ROOT / "source/mini_soccer_competition.c"),
        str(ROOT / "source/league_tournament.c"),
        str(ROOT / "source/cup_tournament.c"),
        "-o", str(output),
    ], check=True)
    return output


@pytest.mark.parametrize("scenario", [
    "schedule", "seed", "bounds", "abort", "progression", "scoring",
])
def test_mini_soccer_competition(competition_binary, scenario, tmp_path):
    subprocess.run([str(competition_binary), scenario], cwd=tmp_path, check=True)
    # The experimental session engine must not create Cup/League save files.
    assert not list(tmp_path.iterdir())
