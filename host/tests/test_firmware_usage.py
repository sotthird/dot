"""Compiles the firmware's usage_math.h and checks which readings may replace the device's own."""

import shutil
import subprocess
from pathlib import Path

import pytest

USAGE = Path(__file__).parents[2] / "firmware" / "main" / "apps" / "usage"

PROGRAM = r"""
#undef NDEBUG
#include <assert.h>
#include "usage_math.h"

int main(void) {
    assert(usage_is_plan(28, 9, 295, 9000));
    assert(usage_is_plan(0, 9, -1, 9000));    /* no 5-hour window is running */
    assert(!usage_is_plan(-1, -1, -1, -1));   /* token counts alone */
    assert(!usage_is_plan(50, 20, -1, -1));   /* budgets */
    assert(!usage_is_plan(50, -1, 10, -1));

    assert(usage_retry_after_ms(0) == 0 && usage_retry_after_ms(-5) == 0);
    assert(usage_retry_after_ms(30) == 30000);
    assert(usage_retry_after_ms(2000000000) == 3600000);
}
"""


def test_what_counts_as_the_plan_utilization(tmp_path):
    compiler = shutil.which("cc") or shutil.which("gcc")
    if not compiler:
        pytest.skip("no C compiler")
    source = tmp_path / "test.c"
    source.write_text(PROGRAM)
    subprocess.run(
        [compiler, "-Wall", "-Werror", f"-I{USAGE}", source, "-o", tmp_path / "t"], check=True
    )
    subprocess.run([tmp_path / "t"], check=True)
