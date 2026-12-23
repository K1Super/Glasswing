# 目标表：分层门禁与构建目标的唯一事实源。
# 格式：name|dir|rank|deps|allow_files
# - dir 为相对 src 的目录；可执行目标可为空。
# - deps 用逗号分隔；必须指向严格更低 rank 的目标。
# - allow_files 用逗号分隔，相对仓库根，用于不属于 DIR 的源文件。
# CMakeLists.txt 与 cmake/gate_check.cmake 共同 include 本文件；
# 禁止在其它位置复制目标表。

set(GW_TARGET_TABLE
    "gw_base|base|0||"
    "gw_platform_runtime|platform/runtime|1|gw_base|"
    "gw_platform_imaging|platform/imaging|1|gw_base|"
    "gw_platform_dragdrop|platform/dragdrop|1|gw_base|"
    "gw_platform_backdrop|platform/backdrop|2|gw_base,gw_platform_runtime|"
    "gw_platform_media|platform/media|2|gw_base,gw_platform_runtime,gw_platform_imaging|"
    "gw_platform_shell|platform/shell|2|gw_base,gw_platform_runtime,gw_platform_imaging|"
    "gw_platform_storage|platform/storage|3|gw_base,gw_platform_runtime,gw_platform_shell|"
    "gw_platform_desktop|platform/desktop|3|gw_base,gw_platform_runtime,gw_platform_shell|"
    "gw_platform_capture|platform/capture|4|gw_base,gw_platform_runtime,gw_platform_imaging,gw_platform_storage|"
    "gw_platform_clipboard|platform/clipboard|5|gw_base,gw_platform_runtime,gw_platform_imaging,gw_platform_dragdrop,gw_platform_storage,gw_platform_capture|"
    "gw_platform_immersive|platform/immersive|5|gw_base,gw_platform_capture,gw_platform_desktop|"
    "gw_ui_core_geometry|ui/core/geometry|6|gw_base|"
    "gw_ui_core_motion|ui/core/motion|6|gw_base,gw_platform_runtime|"
    "gw_ui_core_metrics|ui/core/metrics|5|gw_base|"
    "gw_ui_core_theme|ui/core/theme|6|gw_base,gw_ui_core_metrics|"
    "gw_ui_core_render|ui/core/render|7|gw_base,gw_ui_core_geometry,gw_ui_core_theme|"
    "gw_ui_core_composition|ui/core/composition|8|gw_base,gw_ui_core_render|"
    "gw_ui_core_window|ui/core/window|9|gw_base,gw_ui_core_geometry,gw_ui_core_motion,gw_ui_core_theme,gw_ui_core_render,gw_ui_core_composition|"
    "gw_ui_overlay|ui/overlay|10|gw_base,gw_ui_core_window,gw_ui_core_render,gw_ui_core_theme|"
    "gw_ui_taskbar_model|ui/taskbar/model|11|gw_base,gw_platform_shell,gw_platform_storage,gw_platform_desktop|"
    "gw_ui_taskbar_preview|ui/taskbar/preview|12|gw_base,gw_platform_desktop,gw_ui_core_geometry,gw_ui_core_motion,gw_ui_core_theme,gw_ui_core_render,gw_ui_core_window,gw_ui_taskbar_model|"
    "gw_ui_taskbar_dock|ui/taskbar/dock|13|gw_base,gw_platform_shell,gw_platform_desktop,gw_platform_dragdrop,gw_ui_core_geometry,gw_ui_core_motion,gw_ui_core_theme,gw_ui_core_render,gw_ui_core_window,gw_ui_overlay,gw_ui_taskbar_model,gw_ui_taskbar_preview|"
    "gw_ui_island|ui/island|13|gw_base,gw_platform_clipboard,gw_platform_capture,gw_platform_media,gw_platform_desktop,gw_platform_shell,gw_platform_storage,gw_platform_dragdrop,gw_ui_core_geometry,gw_ui_core_motion,gw_ui_core_theme,gw_ui_core_render,gw_ui_core_composition,gw_ui_core_window,gw_ui_overlay|"
    "gw_shell|shell|14|gw_base|"
    "gw_app|app|15|gw_base,gw_platform_runtime,gw_platform_imaging,gw_platform_dragdrop,gw_platform_backdrop,gw_platform_media,gw_platform_shell,gw_platform_storage,gw_platform_desktop,gw_platform_capture,gw_platform_clipboard,gw_platform_immersive,gw_ui_core_geometry,gw_ui_core_motion,gw_ui_core_theme,gw_ui_core_render,gw_ui_core_composition,gw_ui_core_window,gw_ui_overlay,gw_ui_taskbar_model,gw_ui_taskbar_preview,gw_ui_taskbar_dock,gw_ui_island,gw_shell|"
    "Glasswing||16|gw_app|main.cpp"
    "GlasswingTests|tests|17|gw_app|")

# 从目标表取某个目标的数据；未找到时输出空串并返回 false。
function(gw_table_lookup _name _out_dir _out_rank _out_deps _out_allow)
    set(_found FALSE)
    set(_dir "")
    set(_rank "")
    set(_deps "")
    set(_allow "")
    foreach(_entry IN LISTS GW_TARGET_TABLE)
        string(REPLACE "|" ";" _parts "${_entry}")
        list(LENGTH _parts _plen)
        if(_plen LESS 5)
            continue()
        endif()
        list(GET _parts 0 _n)
        if(NOT _n STREQUAL _name)
            continue()
        endif()
        list(GET _parts 1 _dir)
        list(GET _parts 2 _rank)
        list(GET _parts 3 _deps)
        list(GET _parts 4 _allow)
        set(_found TRUE)
        break()
    endforeach()
    set(${_out_dir} "${_dir}" PARENT_SCOPE)
    set(${_out_rank} "${_rank}" PARENT_SCOPE)
    set(${_out_deps} "${_deps}" PARENT_SCOPE)
    set(${_out_allow} "${_allow}" PARENT_SCOPE)
    if(NOT _found)
        set(${_out_dir} "" PARENT_SCOPE)
        set(${_out_rank} "" PARENT_SCOPE)
        set(${_out_deps} "" PARENT_SCOPE)
        set(${_out_allow} "" PARENT_SCOPE)
    endif()
endfunction()
