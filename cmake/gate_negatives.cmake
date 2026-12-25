# 八类门禁负例：cmake -P cmake/gate_negatives.cmake -DGW_NEGATIVE_KIND=<kind>
# kind ∈ closure | unresolved | rank | dup | unowned | nonroot | thread | sampling
# 每类在临时目录合成最小 fixture，断言恰好一条错误且规则码精确匹配；
# 随后调用 gate_check.cmake 扫描同一 fixture，断言其退出码非 0。
# 断言全部通过时脚本以 0 退出；任一断言失败时 FATAL（ctest 判定失败）。

cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED GW_NEGATIVE_KIND)
    message(FATAL_ERROR "GW_NEGATIVE_KIND is required")
endif()
if(NOT DEFINED GW_NEGATIVE_TMP)
    set(GW_NEGATIVE_TMP "${CMAKE_CURRENT_BINARY_DIR}/gw_gate_neg_${GW_NEGATIVE_KIND}")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/layer_gate.cmake")

set(_root "${GW_NEGATIVE_TMP}")
file(REMOVE_RECURSE "${_root}")
file(MAKE_DIRECTORY "${_root}/low" "${_root}/high" "${_root}/other" "${_root}/shared")

set(_spec "")
set(_expect "")

if(GW_NEGATIVE_KIND STREQUAL "closure")
    file(WRITE "${_root}/high/b.h" "#pragma once\n")
    file(WRITE "${_root}/low/a.cpp" "#include \"high/b.h\"\n")
    set(_spec "low|low|1||" "high|high|2|low|")
    set(_expect "layer violation: closure:")
elseif(GW_NEGATIVE_KIND STREQUAL "unresolved")
    file(WRITE "${_root}/low/a.cpp" "#include \"low/missing.h\"\n")
    set(_spec "low|low|1||")
    set(_expect "layer violation: unresolved include:")
elseif(GW_NEGATIVE_KIND STREQUAL "rank")
    file(WRITE "${_root}/high/b.h" "#pragma once\n")
    file(WRITE "${_root}/low/a.cpp" "#include \"high/b.h\"\n")
    set(_spec "low|low|1|high|" "high|high|2||")
    set(_expect "layer violation: rank:")
elseif(GW_NEGATIVE_KIND STREQUAL "dup")
    file(WRITE "${_root}/shared/x.h" "#pragma once\n")
    set(_spec "low|low|0||shared/x.h" "high|high|1|low|shared/x.h")
    set(_expect "layer violation: duplicate ownership:")
elseif(GW_NEGATIVE_KIND STREQUAL "unowned")
    file(WRITE "${_root}/other/x.h" "#pragma once\n")
    set(_spec "low|low|0||")
    set(_expect "layer violation: unowned file:")
elseif(GW_NEGATIVE_KIND STREQUAL "nonroot")
    file(WRITE "${_root}/low/a.cpp" "#include \"a.h\"\n")
    set(_spec "low|low|0||")
    set(_expect "layer violation: non-root include:")
elseif(GW_NEGATIVE_KIND STREQUAL "thread")
    # 非独占文件创建原始线程：必须由 WorkerThread/AsyncJob 兜底生命周期。
    file(WRITE "${_root}/low/a.cpp" "void f() { std::thread worker([]() {}); }\n")
    set(_spec "low|low|0||")
    set(_expect "layer violation: thread:")
elseif(GW_NEGATIVE_KIND STREQUAL "sampling")
    # 采样符号回流：源码行出现禁用样式即必须失败。
    file(WRITE "${_root}/low/a.cpp" "int f() { return static_cast<int>(sizeof(SceneSample)); }\n")
    set(_spec "low|low|0||")
    set(_expect "layer violation: sampling:")
else()
    message(FATAL_ERROR "unknown GW_NEGATIVE_KIND: ${GW_NEGATIVE_KIND}")
endif()

gw_gate_scan("${_root}" "${_spec}" _errors)
list(LENGTH _errors _n)
if(NOT _n EQUAL 1)
    message(FATAL_ERROR
        "negative ${GW_NEGATIVE_KIND}: expected exactly 1 error, got ${_n}: ${_errors}")
endif()
list(GET _errors 0 _first)
if(NOT _first MATCHES "${_expect}")
    message(FATAL_ERROR
        "negative ${GW_NEGATIVE_KIND}: expected rule '${_expect}', got '${_first}'")
endif()

# 写入 spec 覆盖文件，验证 gate_check 的退出码语义。
set(_spec_file "${_root}/spec.txt")
file(WRITE "${_spec_file}" "")
foreach(_entry IN LISTS _spec)
    file(APPEND "${_spec_file}" "${_entry}\n")
endforeach()
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        "-DGW_GATE_ROOT=${_root}"
        "-DGW_GATE_SPEC_FILE=${_spec_file}"
        -P "${CMAKE_CURRENT_LIST_DIR}/gate_check.cmake"
    RESULT_VARIABLE _rc
    OUTPUT_QUIET
    ERROR_QUIET)
if(_rc EQUAL 0)
    message(FATAL_ERROR
        "negative ${GW_NEGATIVE_KIND}: gate_check accepted a violating fixture")
endif()

message(STATUS "gate negative ${GW_NEGATIVE_KIND}: OK (${_first})")
