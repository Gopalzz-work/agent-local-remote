# Checks the size of the static arrays of a program. Each command on a Target has two more processes of alr-target, and
# Windows reserves this memory for each of them. A larger array must come from alr_start_memory (platform/memory.h).
#   -DPROGRAM=<file>  -DLIMIT=<bytes>
#   -DTOOL=<program>  -DARGUMENTS=<text>   the command that prints the sections of PROGRAM
separate_arguments(ARGUMENTS UNIX_COMMAND "${ARGUMENTS}")
execute_process(COMMAND "${TOOL}" ${ARGUMENTS} "${PROGRAM}" OUTPUT_VARIABLE out COMMAND_ERROR_IS_FATAL ANY)
if(NOT out MATCHES "[.]bss +NOBITS +[0-9a-f]+ +[0-9a-f]+ +([0-9a-f]+)" AND
   NOT out MATCHES "[.]data name[ \r\n]+([0-9A-F]+) virtual size")
  message(FATAL_ERROR "The tool did not read the program:\n${out}")
endif()
math(EXPR size "0x${CMAKE_MATCH_1}")
message(STATUS "${size} bytes")
if(size GREATER LIMIT)
  message(FATAL_ERROR "The static arrays have ${size} bytes. The limit is ${LIMIT}.")
endif()
