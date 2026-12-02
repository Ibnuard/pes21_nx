"""Execute the production selection and hard-mark scope policy on host fixtures."""
from pathlib import Path
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def test_production_marking_policy(tmp_path):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("Host C compiler required for COM marking policy")
    executable = tmp_path / "marking.exe"
    built = subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra",
        (ROOT / "tests/test_com_shape_v140.c").as_posix(), "-lm", "-o", executable.as_posix()],
        capture_output=True, text=True, timeout=60)
    assert built.returncode == 0, built.stdout + built.stderr
    run = subprocess.run([str(executable)], capture_output=True, text=True, timeout=20)
    assert run.returncode == 0, run.stdout + run.stderr
    assert "COM v140 shape policy: pass" in run.stdout
