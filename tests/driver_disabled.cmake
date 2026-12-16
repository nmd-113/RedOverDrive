execute_process(COMMAND "${APP}" --no-driver --probe "${REPORT}" RESULT_VARIABLE status TIMEOUT 15)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Driver-disabled probe failed: ${status}")
endif()
file(READ "${REPORT}" report)
if(NOT report MATCHES "Status: AMD driver access disabled for this session" OR report MATCHES "GPU: " OR
   NOT report MATCHES "Reset Shader Cache: Unavailable")
    message(FATAL_ERROR "Driver-disabled probe reported unexpected hardware")
endif()
