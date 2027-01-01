cmake_minimum_required(VERSION 3.16)

# The version on the device, which it compares with the latest release. The release workflow sets
# DOT_VERSION to the tag, which also marks the build as a release: only those are offered updates
# (main/CMakeLists.txt). Otherwise ESP-IDF asks `git describe`.
if(DEFINED ENV{DOT_VERSION})
    set(PROJECT_VER "$ENV{DOT_VERSION}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(dot)
