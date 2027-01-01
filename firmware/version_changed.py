"""PlatformIO, before a build: CMake reads DOT_VERSION only when it configures, so have it do that
again if the variable changed. Otherwise a build of your own could still be marked as a release, and
be replaced by the next one."""

import os
from pathlib import Path

Import("env")  # noqa: F821

build = Path(env.subst("$BUILD_DIR"))  # noqa: F821
seen = build / "dot_version.txt"
version = os.environ.get("DOT_VERSION", "")
if not seen.is_file() or seen.read_text() != version:
    (build / "CMakeCache.txt").unlink(missing_ok=True)
    build.mkdir(parents=True, exist_ok=True)
    seen.write_text(version)
