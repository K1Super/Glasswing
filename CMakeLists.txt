cmake_minimum_required(VERSION 3.25)

project(Glasswing VERSION 1.3.6 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 版本资源由 project(VERSION) 生成，exe 文件属性、安装包与清单共用同一版本号。
configure_file(resources/glasswing-version.rc.in
    "${CMAKE_CURRENT_BINARY_DIR}/glasswing-version.rc" @ONLY)

# C++/WinRT 头文件随 Windows SDK 安装；解析 Include/<version>/cppwinrt 并显式注入包含路径。
set(GW_KITS_ROOT "")
execute_process(
    COMMAND reg query "HKLM\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots" /v KitsRoot10
    OUTPUT_VARIABLE GW_KITS_QUERY
    ERROR_QUIET
    OUTPUT_STRIP_TRAILING_WHITESPACE)
string(REGEX MATCH "KitsRoot10[ \t]+REG_SZ[ \t]+([^\r\n]+)" GW_KITS_MATCH "${GW_KITS_QUERY}")
if(CMAKE_MATCH_1)
    file(TO_CMAKE_PATH "${CMAKE_MATCH_1}" GW_KITS_ROOT)
endif()

set(GW_KITS_CANDIDATES "")
if(GW_KITS_ROOT)
    list(APPEND GW_KITS_CANDIDATES "${GW_KITS_ROOT}")
endif()
list(APPEND GW_KITS_CANDIDATES
    "C:/Program Files (x86)/Windows Kits/10"
    "C:/Program Files/Windows Kits/10")

set(GW_CPPWINRT_CANDIDATES "")
foreach(_kits IN LISTS GW_KITS_CANDIDATES)
    if(NOT EXISTS "${_kits}/Include")
        continue()
    endif()
    file(GLOB _cppwinrt_headers "${_kits}/Include/*/cppwinrt/winrt/base.h")
    foreach(_header IN LISTS _cppwinrt_headers)
        if(_header MATCHES "Include/([^/]+)/cppwinrt/winrt/base\\.h$")
            list(APPEND GW_CPPWINRT_CANDIDATES "${CMAKE_MATCH_1}|${_kits}")
        endif()
    endforeach()
endforeach()

set(GW_CPPWINRT_INCLUDE "")
set(_gw_best_version "")
set(_gw_best_kits "")
foreach(_candidate IN LISTS GW_CPPWINRT_CANDIDATES)
    string(REPLACE "|" ";" _pair "${_candidate}")
    list(GET _pair 0 _version)
    list(GET _pair 1 _kits)
    if(_gw_best_version STREQUAL "" OR _version VERSION_GREATER _gw_best_version)
        set(_gw_best_version "${_version}")
        set(_gw_best_kits "${_kits}")
    endif()
endforeach()
if(NOT _gw_best_version STREQUAL "")
    set(GW_CPPWINRT_INCLUDE "${_gw_best_kits}/Include/${_gw_best_version}/cppwinrt")
endif()
if(NOT GW_CPPWINRT_INCLUDE OR NOT EXISTS "${GW_CPPWINRT_INCLUDE}/winrt/base.h")
    message(FATAL_ERROR
        "cppwinrt headers (winrt/base.h) not found under Windows Kits Include/*/cppwinrt")
endif()
message(STATUS "cppwinrt include: ${GW_CPPWINRT_INCLUDE}")

function(gw_common target)
    target_compile_definitions(${target} PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
        WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    # 警告即错误：发布前任何新增警告都必须按根因修复，不得放宽等级（A1/R22）。
    # SDK 与 cppwinrt 头属于外部依赖，统一按外部头零警告处理，避免清单噪音。
    target_compile_options(${target} PRIVATE
        /utf-8 /W4 /WX /permissive- /Zc:__cplusplus
        /external:W0 /external:env:INCLUDE)
endfunction()

include(cmake/layer_gate.cmake)

set(SYS_COMMON shell32 ole32 advapi32 user32 gdi32 shlwapi shcore uuid)
set(SYS_ALL
    d2d1 d3d11 dxgi dwrite windowscodecs dcomp dwmapi shlwapi shell32 ole32 oleaut32 propsys
    user32 gdi32 shcore WindowsApp gdiplus version uuid advapi32 wtsapi32 coremessaging)

gw_add_target(gw_base RANK 0 DIR base PUBLIC_SYSTEM_LIBS ${SYS_COMMON}
    SYSTEM_LIBS dbghelp)
target_include_directories(gw_base PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
# cppwinrt 属于外部依赖：以 SYSTEM 注入，配合 /external:W0 不计入本项目警告
target_include_directories(gw_base SYSTEM PUBLIC
    "${GW_CPPWINRT_INCLUDE}")

# 平台层：11 个领域目标，按共享契约归属保持单向依赖
gw_add_target(gw_platform_runtime RANK 1 DIR platform/runtime DEPS gw_base)
gw_add_target(gw_platform_imaging RANK 1 DIR platform/imaging DEPS gw_base
    SYSTEM_LIBS windowscodecs)
gw_add_target(gw_platform_dragdrop RANK 1 DIR platform/dragdrop DEPS gw_base)
gw_add_target(gw_platform_media RANK 2 DIR platform/media
    DEPS gw_base gw_platform_runtime gw_platform_imaging
    SYSTEM_LIBS WindowsApp)
gw_add_target(gw_platform_shell RANK 2 DIR platform/shell
    DEPS gw_base gw_platform_runtime gw_platform_imaging
    SYSTEM_LIBS version)
gw_add_target(gw_platform_storage RANK 3 DIR platform/storage
    DEPS gw_base gw_platform_runtime gw_platform_shell)
gw_add_target(gw_platform_desktop RANK 3 DIR platform/desktop
    DEPS gw_base gw_platform_runtime gw_platform_shell
    SYSTEM_LIBS dwmapi propsys)
gw_add_target(gw_platform_capture RANK 4 DIR platform/capture
    DEPS gw_base gw_platform_runtime gw_platform_imaging gw_platform_storage)
gw_add_target(gw_platform_clipboard RANK 5 DIR platform/clipboard
    DEPS gw_base gw_platform_runtime gw_platform_imaging gw_platform_dragdrop gw_platform_storage gw_platform_capture)
gw_add_target(gw_platform_immersive RANK 5 DIR platform/immersive
    DEPS gw_base gw_platform_capture gw_platform_desktop
    SYSTEM_LIBS dwmapi)

# 界面核心层：6 个领域目标
gw_add_target(gw_ui_core_geometry RANK 6 DIR ui/core/geometry DEPS gw_base)
gw_add_target(gw_ui_core_motion RANK 6 DIR ui/core/motion DEPS gw_base gw_platform_runtime
    SYSTEM_LIBS dwmapi)
# 布局度量单一来源：低于 theme 的层号，供主题与所有界面目标共享常量
gw_add_target(gw_ui_core_metrics RANK 5 DIR ui/core/metrics DEPS gw_base)
gw_add_target(gw_ui_core_theme RANK 6 DIR ui/core/theme DEPS gw_base gw_ui_core_metrics)
gw_add_target(gw_ui_core_render RANK 7 DIR ui/core/render
    DEPS gw_base gw_ui_core_geometry gw_ui_core_theme
    SYSTEM_LIBS d2d1 d3d11 dxgi dwrite dcomp windowscodecs)
gw_add_target(gw_ui_core_composition RANK 8 DIR ui/core/composition
    DEPS gw_base gw_ui_core_render
    SYSTEM_LIBS d2d1 dxgi dcomp WindowsApp coremessaging)
gw_add_target(gw_ui_core_window RANK 9 DIR ui/core/window
    DEPS gw_base gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render gw_ui_core_composition
    SYSTEM_LIBS d2d1 d3d11 dxgi dwrite dcomp dwmapi windowscodecs coremessaging)

# 界面共享浮层与任务栏、灵动岛
gw_add_target(gw_ui_overlay RANK 10 DIR ui/overlay
    DEPS gw_base gw_ui_core_window gw_ui_core_render gw_ui_core_theme
    SYSTEM_LIBS d2d1 dwrite)
gw_add_target(gw_ui_taskbar_model RANK 11 DIR ui/taskbar/model
    DEPS gw_base gw_platform_shell gw_platform_storage gw_platform_desktop)
gw_add_target(gw_ui_taskbar_preview RANK 12 DIR ui/taskbar/preview
    DEPS gw_base gw_platform_desktop gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render gw_ui_core_window gw_ui_taskbar_model
    SYSTEM_LIBS d2d1 dwrite dwmapi)
gw_add_target(gw_ui_taskbar_dock RANK 13 DIR ui/taskbar/dock
    DEPS gw_base gw_platform_shell gw_platform_desktop gw_platform_dragdrop gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render gw_ui_core_window gw_ui_overlay gw_ui_taskbar_model gw_ui_taskbar_preview
    SYSTEM_LIBS d2d1 dwrite dwmapi)
gw_add_target(gw_ui_island RANK 13 DIR ui/island
    DEPS gw_base gw_platform_clipboard gw_platform_capture gw_platform_media gw_platform_desktop gw_platform_shell gw_platform_storage gw_platform_dragdrop gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render gw_ui_core_composition gw_ui_core_window gw_ui_overlay
    SYSTEM_LIBS d2d1 dwrite dcomp dwmapi coremessaging)

gw_add_target(gw_shell RANK 14 DIR shell DEPS gw_base)

gw_add_target(gw_app RANK 15 DIR app
    DEPS gw_base
         gw_platform_runtime gw_platform_imaging gw_platform_dragdrop
         gw_platform_media gw_platform_shell gw_platform_storage gw_platform_desktop
         gw_platform_capture gw_platform_clipboard gw_platform_immersive
         gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render
         gw_ui_core_composition gw_ui_core_window gw_ui_overlay
         gw_ui_taskbar_model gw_ui_taskbar_preview gw_ui_taskbar_dock gw_ui_island gw_shell
    SYSTEM_LIBS gdiplus dwmapi oleaut32 propsys wtsapi32 version uuid coremessaging)

gw_add_target(Glasswing EXECUTABLE WIN32 RANK 16 DEPS gw_app SYSTEM_LIBS ${SYS_ALL}
    ALLOW_FILES src/main.cpp SOURCES resources/glasswing.rc)
set_target_properties(Glasswing PROPERTIES VS_DPI_AWARE "PerMonitor")
target_include_directories(Glasswing PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/resources"
    "${CMAKE_CURRENT_BINARY_DIR}")
set_source_files_properties(resources/glasswing.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/glasswing.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/glasswing.manifest;${CMAKE_CURRENT_SOURCE_DIR}/resources/glasswing-logo-64.png;${CMAKE_CURRENT_SOURCE_DIR}/resources/glasswing-logo-128.png;${CMAKE_CURRENT_BINARY_DIR}/glasswing-version.rc")

gw_add_target(GlasswingTests EXECUTABLE RANK 17 DIR tests
    DEPS gw_app
    SYSTEM_LIBS ${SYS_ALL})

gw_verify_layers()

enable_testing()
add_test(NAME glasswing_tests COMMAND GlasswingTests)
add_test(NAME gw_gate_real
    COMMAND ${CMAKE_COMMAND}
            -DGW_GATE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/src
            -DGW_GATE_MIN_FILES=200
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/gate_check.cmake)
foreach(_kind closure unresolved rank dup unowned nonroot thread sampling)
    add_test(NAME gw_gate_neg_${_kind}
        COMMAND ${CMAKE_COMMAND}
                -DGW_NEGATIVE_KIND=${_kind}
                -DGW_NEGATIVE_TMP=${CMAKE_CURRENT_BINARY_DIR}/gw_gate_neg_${_kind}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/gate_negatives.cmake)
endforeach()

# 布局度量常量门禁：主题目录外禁止布局 constexpr，作为 ctest 一等项执行。
find_program(GW_PWSH_EXECUTABLE NAMES pwsh powershell)
if(GW_PWSH_EXECUTABLE)
    add_test(NAME gw_metrics
        COMMAND ${GW_PWSH_EXECUTABLE} -NoProfile -File ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-metrics.ps1)
    # 词条门禁：生产源码中的中文字面量按文件与总数双重基线，只降不升
    add_test(NAME gw_i18n
        COMMAND ${GW_PWSH_EXECUTABLE} -NoProfile -File ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-i18n-literals.ps1)
    # 令牌门禁：颜色字面量白名单、字段注册表覆盖与视图孤儿检查
    add_test(NAME gw_tokens
        COMMAND ${GW_PWSH_EXECUTABLE} -NoProfile -File ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-tokens.ps1)
    # 性能门禁：渲染热路径显式分配点只减不增
    add_test(NAME gw_allocations
        COMMAND ${GW_PWSH_EXECUTABLE} -NoProfile -File ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-allocations.ps1)
    # 验收门禁：规则—验收—用例—证据矩阵覆盖率 100%
    add_test(NAME gw_traceability
        COMMAND ${GW_PWSH_EXECUTABLE} -NoProfile -File ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-traceability.ps1)
endif()
