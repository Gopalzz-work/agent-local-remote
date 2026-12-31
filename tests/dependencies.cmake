# Checks that a program does not need a shared library that a Target can lack.
#   -DPROGRAM=<file>  -DFORBIDDEN=<regex>
#   -DTOOL=<program>  -DARGUMENTS=<text>   the command that prints the libraries of PROGRAM
separate_arguments(ARGUMENTS UNIX_COMMAND "${ARGUMENTS}")
execute_process(COMMAND "${TOOL}" ${ARGUMENTS} "${PROGRAM}" OUTPUT_VARIABLE out COMMAND_ERROR_IS_FATAL ANY)
if(NOT out MATCHES "Program Headers|Image has the following dependencies")
  message(FATAL_ERROR "The tool did not read the program:\n${out}")
endif()
if(out MATCHES "${FORBIDDEN}")
  message(FATAL_ERROR "Found ${CMAKE_MATCH_0}:\n${out}")
endif()
