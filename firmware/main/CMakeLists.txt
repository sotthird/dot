idf_component_register(
    SRCS
        "main.c"
        "app.c"
        "brightness.c"
        "radio.c"
        "status_ui.c"
        "serial_link.c"
        "settings.c"
        "setup_link.c"
        "update.c"
        "wifi.c"
        "wifi_ui.c"
        "apps/ci/ci.c"
        "apps/ci/ci_ui.c"
        "apps/cpu/cpu.c"
        "apps/cpu/cpu_ui.c"
        "apps/equity/equity.c"
        "apps/equity/equity_ui.c"
        "apps/spotify/spotify.c"
        "apps/spotify/spotify_ui.c"
        "apps/usage/usage.c"
        "apps/usage/usage_bar.c"
        "apps/usage/usage_buddy.c"
        "apps/usage/usage_digits.c"
        "apps/usage/fonts/usage_font_34.c"
        "apps/usage/fonts/usage_font_92.c"
        "apps/usage/usage_standalone.c"
        "apps/usage/usage_ui.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        board
        app_update
        bt
        esp_driver_usb_serial_jtag
        esp_event
        esp_app_format
        esp_http_client
        esp_https_ota
        esp_netif
        esp_wifi
        mbedtls
        heap
        nvs_flash
)

idf_build_get_property(PROJECT_DIR PROJECT_DIR)

# A build with apps or settings of its own must not be replaced by the standard one
if(DEFINED ENV{DOT_VERSION})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DOT_RELEASE_BUILD=1)
endif()
add_custom_target(check_dot_version
    COMMAND ${CMAKE_COMMAND} "-DCONFIGURED=$ENV{DOT_VERSION}" -P ${PROJECT_DIR}/version_changed.cmake
    VERBATIM)
add_dependencies(${COMPONENT_LIB} check_dot_version)
