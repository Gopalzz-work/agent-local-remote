# alr_test(<name> <-D definitions of run_command.cmake>...)
function(alr_test name)
  add_test(NAME "${name}"
    COMMAND "${CMAKE_COMMAND}" ${ARGN} -P "${CMAKE_CURRENT_SOURCE_DIR}/run_command.cmake")
endfunction()

# The version is a literal here, so that the test does not repeat the source of the programs.
foreach(program IN ITEMS alr alr-broker alr-target)
  alr_test(${program}.version
    "-DCOMMAND=$<TARGET_FILE:${program}>\;--version" -DEXIT=0 "-DSTDOUT_LINE=${program} 0.1.0")
endforeach()

alr_test(alr.wrong_argument
  "-DCOMMAND=$<TARGET_FILE:alr>\;--wrong" -DEXIT=2 "-DSTDERR_MATCHES=^usage: alr --version\n$")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  alr_test(alr.version_to_full_disk
    "-DCOMMAND=sh\;-c\;\"$1\" --version >/dev/full\;sh\;$<TARGET_FILE:alr>" -DEXIT=1)
endif()
