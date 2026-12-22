cmake_minimum_required(VERSION 3.25)

project(Glasswing VERSION 1.2.8 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 版本资源由 project(VERSION) 生成，exe 文件属性、安装包与清单共用同一版本号。
configure_file(resources/glasswing-version.rc.in
    "${CMAKE_CURRENT_BINARY_DIR}/glasswing-version.rc" @ONLY)

# C++/WinRT 头文件随 Windows SDK 安装；从 SDK 根目录解析 cppwinrt 目录。
set(GW_CPPWINRT_INCLUDE "")
execute_process(
    COMMAND reg query "HKLM\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots" /v KitsRoot10
    OUTPUT_VARIABLE GW_KITS_QUERY
    ERROR_QUIET
    OUTPUT_STRIP_TRAILING_WHITESPACE)
string(REGEX MATCH "KitsRoot10[ \t]+REG_SZ[ \t]+([^\r\n]+)" GW_KITS_MATCH "${GW_KITS_QUERY}")
if(CMAKE_MATCH_1 AND CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION)
    file(TO_CMAKE_PATH "${CMAKE_MATCH_1}" GW_KITS_ROOT)
    set(GW_CPPWINRT_INCLUDE
        "${GW_KITS_ROOT}Include/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/cppwinrt")
    if(NOT EXISTS "${GW_CPPWINRT_INCLUDE}/winrt/base.h")
        set(GW_CPPWINRT_INCLUDE "")
    endif()
endif()

set(GW_SOURCES
    src/main.cpp
    src/app/app.cpp
    src/app/immersive_guard.cpp
    src/platform/app_identity.cpp
    src/platform/async_job.cpp
    src/platform/autostart.cpp
    src/platform/backdrop_probe.cpp
    src/platform/backdrop_stats.cpp
    src/platform/clipboard_index.cpp
    src/platform/clipboard_history.cpp
    src/platform/clipboard_image.cpp
    src/platform/clipboard_marker.cpp
    src/platform/drop_files.cpp
    src/platform/drop_paths.cpp
    src/platform/drag_source.cpp
    src/platform/file_status.cpp
    src/platform/folder_watch.cpp
    src/platform/icon_cache.cpp
    src/platform/immersive/immersive_classifier.cpp
    src/platform/immersive/immersive_probe.cpp
    src/platform/image_decode.cpp
    src/platform/log.cpp
    src/platform/media_session.cpp
    src/platform/media_source.cpp
    src/platform/persistence.cpp
    src/platform/pinned_store.cpp
    src/platform/pointer_watch.cpp
    src/platform/preferences.cpp
    src/platform/screenshot_index.cpp
    src/platform/screenshot_store.cpp
    src/platform/shell_environment.cpp
    src/platform/shell_icon.cpp
    src/platform/shortcut.cpp
    src/platform/staging_store.cpp
    src/platform/store_format.cpp
    src/platform/win_util.cpp
    src/platform/window_catalog.cpp
    src/shell/single_instance.cpp
    src/ui/core/composited_window.cpp
    src/ui/core/composited_window_animation.cpp
    src/ui/core/composited_window_device.cpp
    src/ui/core/contrast.cpp
    src/ui/core/drag_image.cpp
    src/ui/core/entrance_timeline.cpp
    src/ui/core/frame_clock.cpp
    src/ui/core/geometry.cpp
    src/ui/core/graphics.cpp
    src/ui/core/hover_fade.cpp
    src/ui/core/image.cpp
    src/ui/core/logo_motion.cpp
    src/ui/core/motion.cpp
    src/ui/core/painter.cpp
    src/ui/core/scene_governor.cpp
    src/ui/core/theme.cpp
    src/ui/core/theme_transition.cpp
    src/ui/island/island_click_away.cpp
    src/ui/island/island_layout.cpp
    src/ui/island/island_window.cpp
    src/ui/island/island_window_actions.cpp
    src/ui/island/island_window_click_away.cpp
    src/ui/island/island_window_data.cpp
    src/ui/island/island_window_drag_out.cpp
    src/ui/island/island_window_draw.cpp
    src/ui/island/island_window_drop.cpp
    src/ui/island/island_window_immersive.cpp
    src/ui/island/island_window_input.cpp
    src/ui/island/island_window_lists.cpp
    src/ui/island/island_window_media.cpp
    src/ui/island/island_window_menu.cpp
    src/ui/island/island_window_signal.cpp
    src/ui/taskbar/dock_indicator.cpp
    src/ui/taskbar/dock_layout.cpp
    src/ui/taskbar/dock_model.cpp
    src/ui/taskbar/dock_preview.cpp
    src/ui/taskbar/dock_window.cpp
    src/ui/taskbar/dock_window_draw.cpp
    src/ui/taskbar/dock_window_input.cpp
    src/ui/taskbar/dock_window_preview.cpp
    src/ui/taskbar/menu_window.cpp
    src/ui/taskbar/preview_layout.cpp
    src/ui/taskbar/preview_thumbnail_layer.cpp
    src/ui/taskbar/preview_window.cpp
    src/ui/taskbar/preview_window_draw.cpp
    src/ui/taskbar/tooltip_window.cpp
)

function(gw_common target)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    if(GW_CPPWINRT_INCLUDE)
        target_include_directories(${target} PRIVATE "${GW_CPPWINRT_INCLUDE}")
    endif()
    target_compile_definitions(${target} PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
        WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus)
endfunction()

add_executable(Glasswing WIN32 ${GW_SOURCES} resources/glasswing.rc)
set_source_files_properties(resources/glasswing.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/glasswing.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/glasswing.manifest;${CMAKE_CURRENT_SOURCE_DIR}/resources/glasswing-logo-64.png;${CMAKE_CURRENT_SOURCE_DIR}/resources/glasswing-logo-128.png;${CMAKE_CURRENT_BINARY_DIR}/glasswing-version.rc")
gw_common(Glasswing)
target_include_directories(Glasswing PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/resources"
    "${CMAKE_CURRENT_BINARY_DIR}")
set_target_properties(Glasswing PROPERTIES VS_DPI_AWARE "PerMonitor")
target_link_libraries(Glasswing PRIVATE
    d2d1 d3d11 dxgi dwrite windowscodecs dcomp dwmapi shlwapi shell32 ole32 oleaut32 propsys
    user32 gdi32 shcore WindowsApp gdiplus version uuid advapi32 wtsapi32)

add_executable(GlasswingTests
    src/tests/tests.cpp
    src/tests/signal_tests.cpp
    src/tests/immersive_tests.cpp
    src/tests/display_tests.cpp
    src/tests/scene_tests.cpp
    src/platform/app_identity.cpp
    src/platform/immersive/immersive_classifier.cpp
    src/platform/async_job.cpp
    src/platform/backdrop_stats.cpp
    src/platform/clipboard_index.cpp
    src/platform/drag_source.cpp
    src/platform/drop_files.cpp
    src/platform/drop_paths.cpp
    src/platform/icon_cache.cpp
    src/platform/image_decode.cpp
    src/platform/log.cpp
    src/platform/media_source.cpp
    src/platform/persistence.cpp
    src/platform/preferences.cpp
    src/platform/pinned_store.cpp
    src/platform/screenshot_index.cpp
    src/platform/shell_icon.cpp
    src/platform/staging_store.cpp
    src/platform/store_format.cpp
    src/platform/win_util.cpp
    src/ui/core/geometry.cpp
    src/ui/core/entrance_timeline.cpp
    src/ui/core/image.cpp
    src/ui/core/logo_motion.cpp
    src/ui/core/motion.cpp
    src/ui/core/contrast.cpp
    src/ui/core/scene_governor.cpp
    src/ui/core/theme.cpp
    src/ui/core/theme_transition.cpp
    src/ui/island/island_click_away.cpp
    src/ui/island/island_layout.cpp
    src/ui/taskbar/dock_indicator.cpp
    src/ui/taskbar/dock_layout.cpp
    src/ui/taskbar/dock_model.cpp
    src/ui/taskbar/preview_layout.cpp
)
gw_common(GlasswingTests)
target_link_libraries(GlasswingTests PRIVATE shell32 ole32 shlwapi shcore windowscodecs gdi32
    advapi32 version)

enable_testing()
add_test(NAME glasswing_tests COMMAND GlasswingTests)
