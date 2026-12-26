cmake_minimum_required(VERSION 3.20)

set(WINCUSTOMIZER_VERSION "1.0.4" CACHE STRING "Application semantic version (major.minor.patch)")
project(WinCustomizer VERSION ${WINCUSTOMIZER_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(WinCustomizer WIN32
    src/main.cpp
    src/core/config.cpp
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
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.manifest;${CMAKE_CURRENT_SOURCE_DIR}/resources/app.ico"
)

target_include_directories(WinCustomizer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(WinCustomizer PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    APP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    APP_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    APP_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    APP_VERSION_STR="${PROJECT_VERSION}"
    APP_VERSION_WSTR=L"${PROJECT_VERSION}"
)

if(MSVC)
    target_compile_options(WinCustomizer PRIVATE
        /W3
        /permissive-
        /utf-8
        /EHsc
        $<$<CONFIG:Release>:/O2 /GL /Gy>
    )
    target_link_options(WinCustomizer PRIVATE
        /MANIFEST:NO
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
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
    windowsapp
)
