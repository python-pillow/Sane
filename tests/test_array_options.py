"""Tests for scalar and array option values against the mock libsane backend.

The mock is loaded with LD_PRELOAD in a dedicated subprocess so it only
shadows libsane inside the test's controlled process. Like the snap regression
test, it runs on CPython only because the LD_PRELOAD shim is not reliable
under cpyext.
"""
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
MOCK_SRC = ROOT / "tests" / "mock" / "libsane_mock.c"
RUNNER = ROOT / "tests" / "mock" / "run_options_mock.py"
SHIM = ROOT / "build" / "libsane_mock.so"

pytestmark = pytest.mark.skipif(
    sys.implementation.name != "cpython",
    reason="LD_PRELOAD mock is only reliable on CPython",
)


@pytest.fixture(scope="module", autouse=True)
def shim():
    (ROOT / "build").mkdir(exist_ok=True)
    subprocess.run(
        ["gcc", "-shared", "-fPIC", "-O2", "-o", str(SHIM), str(MOCK_SRC)],
        check=True,
    )
    if not list(ROOT.glob("_sane.cpython-*.so")):
        subprocess.run(
            [sys.executable, "setup.py", "build_ext", "--inplace"],
            cwd=ROOT,
            check=True,
        )
    return SHIM


def run_scenario(scenario):
    env = os.environ.copy()
    env["LD_PRELOAD"] = str(SHIM)
    env["ARRAY_MOCK_SCENARIO"] = scenario
    proc = subprocess.run(
        [sys.executable, str(RUNNER)],
        env=env,
        cwd=ROOT,
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert proc.returncode == 0, "scenario failed:\n%s\n%s" % (
        proc.stdout,
        proc.stderr,
    )


@pytest.mark.parametrize(
    "scenario", ["read", "malformed", "inactive", "write", "errors"]
)
def test_option_values(scenario):
    run_scenario(scenario)
