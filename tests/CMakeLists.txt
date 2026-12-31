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

add_executable(tls_check tls_check.c)
target_link_libraries(tls_check PRIVATE alr_tls)
foreach(case IN ITEMS
    controller_and_target
    target_accepts_post_quantum controller_accepts_post_quantum
    target_refuses_classic_exchange controller_refuses_classic_exchange
    target_refuses_classic_key controller_refuses_classic_key
    target_refuses_missing_key)
  alr_test(tls.${case} "-DCOMMAND=$<TARGET_FILE:tls_check>\;${case}" -DEXIT=0)
endforeach()

# tls_check has the same link settings as the programs, and it always contains OpenSSL.
if(MSVC)
  find_program(ALR_DUMPBIN NAMES dumpbin HINTS "${compiler_dir}" REQUIRED)
  set(list_libraries "-DTOOL=${ALR_DUMPBIN}" "-DARGUMENTS=/nologo /dependents")
  set(forbidden "[^ \n]*(ssl|crypto|vcruntime|ucrtbase|api-ms-win-crt)[^ \n]*[.]dll")
else()
  set(list_libraries "-DTOOL=${CMAKE_READELF}" "-DARGUMENTS=-W -l -d")
  if(ALR_STATIC)
    set(forbidden "INTERP|NEEDED")
  else()
    set(forbidden "NEEDED[^\n]*(ssl|crypto)")
  endif()
endif()
foreach(program IN ITEMS alr-broker alr-target tls_check)
  add_test(NAME ${program}.dependencies
    COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:${program}>" ${list_libraries}
      "-DFORBIDDEN=${forbidden}" -P "${CMAKE_CURRENT_SOURCE_DIR}/dependencies.cmake")
endforeach()

# The build runs the same script on the repo. See cmake/AlrSourceScan.cmake.
function(alr_scan_test fixture)
  alr_test(source_scan.${fixture}
    "-DCOMMAND=${CMAKE_COMMAND}\;-DROOT=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/${fixture}\;-P\;${PROJECT_SOURCE_DIR}/cmake/source_scan.cmake"
    ${ARGN})
endfunction()
alr_scan_test(scan_clean -DEXIT=0)
alr_scan_test(scan_goto -DEXIT=1 "-DSTDERR_MATCHES=src/bad.c: goto is not permitted")
alr_scan_test(scan_open_comment -DEXIT=1 "-DSTDERR_MATCHES=src/bad.c: a comment has no end")
alr_scan_test(scan_os_header -DEXIT=1 "-DSTDERR_MATCHES=src/bad.c: <windows.h> is permitted only in src/platform")
alr_scan_test(scan_os_condition -DEXIT=1 "-DSTDERR_MATCHES=src/bad.c: an operating system condition is permitted only in src/platform")
