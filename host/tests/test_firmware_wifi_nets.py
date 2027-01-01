"""Compiles the firmware's network list (wifi_nets.h, plain C) and checks which one it tries."""

import shutil
import subprocess
from pathlib import Path

import pytest

MAIN = Path(__file__).parents[2] / "firmware" / "main"

PROGRAM = r"""
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include "wifi_nets.h"

static wifi_nets_t l;

int main(void) {
    assert(wifi_nets_next(&l) == -1);
    assert(!wifi_nets_add(&l, "", "x"));
    assert(!wifi_nets_add(&l, "123456789012345678901234567890123", ""));
    assert(wifi_nets_add(&l, "home", "a") && wifi_nets_add(&l, "office", "b"));
    assert(wifi_nets_add(&l, "phone", ""));

    /* A new password changes the entry in place */
    assert(wifi_nets_add(&l, "home", "new") && l.count == 3);
    assert(wifi_nets_find(&l, "home") == 0 && strcmp(l.nets[0].pass, "new") == 0);

    /* The most recently used of those in range, then the next, then the last used one unseen */
    l.nets[1].visible = l.nets[2].visible = true;
    assert(wifi_nets_next(&l) == 1);
    l.nets[1].tried = true;
    assert(wifi_nets_next(&l) == 2);
    l.nets[2].tried = true;
    assert(wifi_nets_next(&l) == 0);
    l.nets[0].tried = true;
    assert(wifi_nets_next(&l) == -1);
    wifi_nets_new_round(&l);
    assert(wifi_nets_next(&l) == 0);

    /* Joining moves to the front and keeps the order of the rest */
    assert(wifi_nets_promote(&l, "phone") && !wifi_nets_promote(&l, "phone"));
    assert(!wifi_nets_promote(&l, "unknown"));
    assert(strcmp(l.nets[0].ssid, "phone") == 0 && strcmp(l.nets[1].ssid, "home") == 0 &&
           strcmp(l.nets[2].ssid, "office") == 0);

    /* Forgetting leaves nothing behind */
    assert(wifi_nets_remove(&l, "home") && !wifi_nets_remove(&l, "home"));
    assert(l.count == 2 && strcmp(l.nets[1].ssid, "office") == 0 && !l.nets[2].pass[0]);

    char name[] = "net0";
    for (; l.count < WIFI_NETS_MAX; name[3]++)
        assert(wifi_nets_add(&l, name, ""));
    assert(!wifi_nets_add(&l, "one more", "") && wifi_nets_add(&l, "office", "changed"));
    assert(wifi_nets_remove(&l, "phone") && l.count == WIFI_NETS_MAX - 1);
    puts("ok");
    return 0;
}
"""


@pytest.mark.skipif(shutil.which("cc") is None, reason="needs a C compiler")
def test_wifi_nets(tmp_path):
    source, program = tmp_path / "test.c", tmp_path / "test"
    source.write_text(PROGRAM)
    subprocess.run(
        [
            "cc",
            "-Wall",
            "-Werror",
            "-fsanitize=address,undefined",
            f"-I{MAIN}",
            source,
            "-o",
            program,
        ],
        check=True,
    )
    assert subprocess.run([program], capture_output=True, text=True).stdout == "ok\n"
