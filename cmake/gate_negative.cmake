# ctest 负例：验证门禁能够报出违规并阻断。期望扫描失败且输出 layer violation。

if(NOT DEFINED GW_GATE_SRC)
    message(FATAL_ERROR "GW_GATE_SRC is required")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/layer_gate.cmake")

set(_root "${GW_GATE_SRC}/cmake/gate_fixtures/violation")
set(_spec "low|low|0||" "high|high|1|low|")
gw_gate_scan("${_root}" "${_spec}" _errors)
list(LENGTH _errors _n)
if(_n EQUAL 0)
    message(FATAL_ERROR "gate negative fixture did not fail")
endif()
list(GET _errors 0 _first)
if(NOT _first MATCHES "layer violation: closure:")
    message(FATAL_ERROR "gate negative fixture returned unexpected error: ${_errors}")
endif()
message(FATAL_ERROR "${_errors}")
