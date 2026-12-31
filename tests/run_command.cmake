# Runs one command and checks its external results.
#   -DCOMMAND=<program;argument;...>  -DEXIT=<exit code>
#   -DSTDOUT_LINE=<text>     optional: stdout is exactly this line and one LF
#   -DSTDERR_MATCHES=<regex> optional
execute_process(COMMAND ${COMMAND}
  RESULT_VARIABLE exit OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
set(report "exit: ${exit}\nstdout: [${out}]\nstderr: [${err}]")
if(NOT exit STREQUAL EXIT)
  message(FATAL_ERROR "Expected exit ${EXIT}.\n${report}")
endif()
if(DEFINED STDOUT_LINE AND NOT out STREQUAL "${STDOUT_LINE}\n")
  message(FATAL_ERROR "Expected stdout [${STDOUT_LINE}] and one LF.\n${report}")
endif()
if(DEFINED STDERR_MATCHES AND NOT err MATCHES "${STDERR_MATCHES}")
  message(FATAL_ERROR "Expected stderr to match [${STDERR_MATCHES}].\n${report}")
endif()
