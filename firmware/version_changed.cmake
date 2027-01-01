# idf.py, on every build: the same check as version_changed.py, but it can only stop
if(NOT "$ENV{DOT_VERSION}" STREQUAL "${CONFIGURED}")
    message(FATAL_ERROR "DOT_VERSION was \"${CONFIGURED}\" when this build was configured and is now "
                        "\"$ENV{DOT_VERSION}\". Run `idf.py reconfigure` first.")
endif()
