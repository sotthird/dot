"""Compiles the firmware's update_version.h and checks which releases it offers."""

import shutil
import subprocess
from pathlib import Path

import pytest

MAIN = Path(__file__).parents[2] / "firmware" / "main"

PROGRAM = r"""
#undef NDEBUG
#include <assert.h>
#include "update_stall.h"
#include "update_version.h"

int main(void) {
    assert(update_version_newer("v1.1.0", "v1.0.9"));
    assert(update_version_newer("v1.10.0", "v1.9.0"));
    assert(update_version_newer("v2.0.0", "v1.9.9"));
    assert(!update_version_newer("v1.0.0", "v1.0.0"));
    assert(!update_version_newer("v1.0.0", "v1.0.1"));

    /* Builds that are not releases are left alone */
    assert(!update_version_newer("v1.0.1", "v1.0.0-3-gabc1234"));
    assert(!update_version_newer("v0.1.0", "4e87195-dirty"));

    /* Anything else that a server may answer */
    assert(!update_version_newer("", "v1.0.0"));
    assert(!update_version_newer("v2.0.0-rc1", "v1.0.0"));
    assert(!update_version_newer("<html>", "v1.0.0"));
    assert(!update_version_newer("v2.0", "v1.0.0"));
    assert(!update_version_newer("v2.0.0/../x", "v1.0.0"));

    /* A download that stops, and one that is only slow */
    update_stall_t s = {0};
    assert(!update_stalled(&s, 0, 1000) && !update_stalled(&s, 0, 60999));
    assert(update_stalled(&s, 0, 61000));
    assert(!update_stalled(&s, 10, 62000) && !update_stalled(&s, 10, 121000));
    assert(!update_stalled(&s, 11, 122000) && !update_stalled(&s, 11, 181999));
    assert(update_stalled(&s, 11, 182000));
}
"""


def test_which_releases_are_offered(tmp_path):
    compiler = shutil.which("cc") or shutil.which("gcc")
    if not compiler:
        pytest.skip("no C compiler")
    source = tmp_path / "test.c"
    source.write_text(PROGRAM)
    subprocess.run(
        [compiler, "-Wall", "-Werror", f"-I{MAIN}", source, "-o", tmp_path / "t"], check=True
    )
    subprocess.run([tmp_path / "t"], check=True)
