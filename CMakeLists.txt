cmake_minimum_required(VERSION 3.20)

set(WINCUSTOMIZER_VERSION "" CACHE STRING "Optional version override (major.minor.patch); defaults to VERSION file")
option(WINCUSTOMIZER_AUTO_BUMP "Automatically increment patch version in VERSION file after each build" ON)

set(WINCUSTOMIZER_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${WINCUSTOMIZER_VERSION_FILE}")

if(WINCUSTOMIZER_VERSION STREQUAL "")
    file(STRINGS "${WINCUSTOMIZER_VERSION_FILE}" _ver_lines LIMIT_COUNT 1)
    list(GET _ver_lines 0 _resolved_version)
    string(STRIP "${_resolved_version}" _resolved_version)
else()
    set(_resolved_version "${WINCUSTOMIZER_VERSION}")
endif()

project(WinCustomizer VERSION ${_resolved_version} LANGUAGES CXX)

set(WINCUSTOMIZER_VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/app_version.h")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/app_version.h.in"
    "${WINCUSTOMIZER_VERSION_HEADER}"
    @ONLY
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(WinCustomizer WIN32
    src/main.cpp
    src/core/config.cpp
    src/core/logger.cpp
    src/core/updater.cpp
    src/core/context_menu_config.cpp
    src/core/shell_extensions.cpp
    src/core/explorer_store.cpp
    src/core/system_media.cpp
    src/core/win_utils.cpp
    src/core/math_eval.cpp
    src/core/d2d_renderer.cpp
    src/core/ui_tooltip.cpp
    src/hooks/shell_inspector.cpp
    src/hooks/hook_manager.cpp
    src/modules/window_manager.cpp
    src/modules/cursor_theme_manager.cpp
    src/modules/monitor_switcher.cpp
    src/modules/file_locksmith.cpp
    src/modules/folder_dialog_interceptor.cpp
    src/modules/open_with_interceptor.cpp
    src/modules/shortcut_manager.cpp
    src/modules/text_capture.cpp
    src/modules/text_translator.cpp
    src/modules/notification_manager.cpp
    src/modules/holiday_service.cpp
    src/modules/weather_service.cpp
    src/modules/ai_limits_service.cpp
    src/modules/device_battery_service.cpp
    src/modules/speed_test_service.cpp
    src/ui/input_dialog.cpp
    src/ui/file_dialog.cpp
    src/ui/folder_icon_picker.cpp
    src/ui/open_with_dialog.cpp
    src/ui/context_menu.cpp
    src/ui/color_picker_popup.cpp
    src/ui/context_menu_editor.cpp
    src/ui/file_explorer.cpp
    src/ui/file_op_progress.cpp
    src/ui/start_menu.cpp
    src/ui/clipboard_history.cpp
    src/ui/zone_overlay.cpp
    src/ui/media_flyout.cpp
    src/ui/volume_mixer.cpp
    src/ui/notification_toast.cpp
    src/ui/action_center.cpp
    src/ui/monitor_preset_editor.cpp
    src/ui/shortcut_editor.cpp
    src/ui/custom_taskbar.cpp
    src/ui/weather_popup.cpp
    src/ui/ai_limits_popup.cpp
    src/ui/media_popup.cpp
    src/ui/device_battery_popup.cpp
    src/ui/speed_test_popup.cpp
    src/ui/control_center.cpp
    src/ui/tray_icon.cpp
    resources/app.rc
)

set_source_files_properties(resources/app.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.manifest;${CMAKE_CURRENT_SOURCE_DIR}/resources/app.ico;${WINCUSTOMIZER_VERSION_HEADER}"
)

target_include_directories(WinCustomizer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_BINARY_DIR}/generated
)

target_compile_definitions(WinCustomizer PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(WinCustomizer PRIVATE
        /W3
        /permissive-
        /utf-8
        /EHsc
        $<$<CONFIG:Release>:/O2 /GL /Gy /Zi>
    )
    target_link_options(WinCustomizer PRIVATE
        /MANIFEST:NO
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF /DEBUG>
    )
endif()

target_link_libraries(WinCustomizer PRIVATE
    d2d1
    dwrite
    dwmapi
    shell32
    shlwapi
    ole32
    oleaut32
    uuid
    psapi
    comctl32
    uxtheme
    user32
    gdi32
    advapi32
    powrprof
    comdlg32
    dxva2
    windowscodecs
    propsys
    iphlpapi
    pdh
    rstrtmgr
    version
    winhttp
    bcrypt
    setupapi
    cfgmgr32
    dbghelp
    windowsapp
)

if(WINCUSTOMIZER_AUTO_BUMP AND NOT DEFINED ENV{CI} AND WINCUSTOMIZER_VERSION STREQUAL "")
    add_custom_command(TARGET WinCustomizer POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DVERSION_FILE=${WINCUSTOMIZER_VERSION_FILE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/bump_version.cmake
        COMMENT "Incrementing patch version in VERSION file"
        VERBATIM
    )
endif()
