# 可重跑分层门禁：cmake -P cmake/gate_check.cmake -DGW_GATE_ROOT=<src 目录>
# 可选参数：
#   GW_GATE_MIN_FILES  扫描文件数下限（默认 1）
#   GW_GATE_SPEC_FILE  目标表覆盖文件（仅负例与守护用例使用，每行一条 name|dir|rank|deps|allow）
# 违规或文件数不足时以非 0 退出。

cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED GW_GATE_ROOT)
    message(FATAL_ERROR "GW_GATE_ROOT is required")
endif()
if(NOT DEFINED GW_GATE_MIN_FILES)
    set(GW_GATE_MIN_FILES 1)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/layer_gate.cmake")

if(DEFINED GW_GATE_SPEC_FILE)
    if(NOT EXISTS "${GW_GATE_SPEC_FILE}")
        message(FATAL_ERROR "GW_GATE_SPEC_FILE not found: ${GW_GATE_SPEC_FILE}")
    endif()
    file(STRINGS "${GW_GATE_SPEC_FILE}" _spec)
else()
    gw_gate_spec_from_table(_spec)
endif()

gw_gate_scan("${GW_GATE_ROOT}" "${_spec}" _errors)
if(_errors)
    string(REPLACE ";" "\n" _msg "${_errors}")
    message(FATAL_ERROR "Glasswing layer violation:\n${_msg}")
endif()
if(GW_GATE_LAST_FILE_COUNT LESS GW_GATE_MIN_FILES)
    message(FATAL_ERROR
        "gate scanned ${GW_GATE_LAST_FILE_COUNT} files, below minimum ${GW_GATE_MIN_FILES}")
endif()
message(STATUS "Glasswing layer gate: OK (${GW_GATE_LAST_FILE_COUNT} files scanned)")
