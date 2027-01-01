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
  "-DCOMMAND=$<TARGET_FILE:alr>\;--wrong" -DEXIT=255 "-DSTDERR_MATCHES=^usage: alr --version\n")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  alr_test(alr.version_to_full_disk
    "-DCOMMAND=sh\;-c\;\"$1\" --version >/dev/full\;sh\;$<TARGET_FILE:alr>" -DEXIT=255)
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

add_executable(scram_check scram_check.c)
target_link_libraries(scram_check PRIVATE alr_secure)
foreach(case IN ITEMS standard_example same_connection other_connection)
  alr_test(scram.${case} "-DCOMMAND=$<TARGET_FILE:scram_check>\;${case}" -DEXIT=0)
endforeach()

add_executable(compression_check compression_check.c)
target_link_libraries(compression_check PRIVATE alr_link)
foreach(case IN ITEMS large_packet small_packet noise stops_trying other_side_without wrong_size limit_first not_permitted)
  alr_test(compression.${case} "-DCOMMAND=$<TARGET_FILE:compression_check>\;${case}" -DEXIT=0)
endforeach()

add_executable(login_packets_check login_packets_check.c)
target_link_libraries(login_packets_check PRIVATE alr_secure)
foreach(side IN ITEMS controller target)
  alr_test(login_packets.not_compressed_from_${side} "-DCOMMAND=$<TARGET_FILE:login_packets_check>\;${side}" -DEXIT=0)
endforeach()

# login.test.ts uses these programs.
add_executable(network_check network_check.c)
target_link_libraries(network_check PRIVATE alr_common)
add_executable(false_target false_target.c)
target_link_libraries(false_target PRIVATE alr_secure)

# hostile_target.test.ts uses this program.
add_executable(hostile_target hostile_target.c)
target_link_libraries(hostile_target PRIVATE alr_secure)

# folder_race.test.ts uses this program.
add_executable(folder_check folder_check.c)
target_link_libraries(folder_check PRIVATE alr_platform)

# jobs.test.ts loads this library into the Target Tool. A static program cannot load one.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ALR_STATIC)
  add_library(slow_start MODULE slow_start.c)
  target_compile_definitions(slow_start PRIVATE _GNU_SOURCE)
  # Not alr_options: each command loads it too, and with the sanitizers that is not possible.
  target_compile_options(slow_start PRIVATE -Wall -Wextra -Werror)
  set_target_properties(slow_start PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:alr>")
endif()

# update.test.ts uses these programs. They have the same objects as the normal ones, but another version:
#   next    a newer version that supports this version of the Controller
#   strict  a newer version that does not support it
#   broken  the version of <next>, but it does not work
foreach(kind IN ITEMS next strict)
  foreach(program IN ITEMS alr alr-broker alr-target)
    add_executable(${program}-${kind} $<TARGET_OBJECTS:${program}> other_version.c)
    target_link_libraries(${program}-${kind} PRIVATE $<TARGET_PROPERTY:${program},LINK_LIBRARIES>)
    set_target_properties(${program}-${kind} PROPERTIES OUTPUT_NAME ${program}
      RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:alr>/versions/${kind}")
  endforeach()
endforeach()
add_executable(alr-target-broken broken_target.c)
target_link_libraries(alr-target-broken PRIVATE alr_platform)
set_target_properties(alr-target-broken PROPERTIES OUTPUT_NAME alr-target
  RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:alr>/versions/broken")
foreach(program IN ITEMS alr-next alr-broker-next alr-target-next alr-target-broken)
  target_compile_definitions(${program} PRIVATE ALR_TEST_VERSION="900.0.0" ALR_TEST_OLDEST_CONTROLLER="0.1.0")
endforeach()
foreach(program IN ITEMS alr-strict alr-broker-strict alr-target-strict)
  target_compile_definitions(${program} PRIVATE ALR_TEST_VERSION="901.0.0" ALR_TEST_OLDEST_CONTROLLER="900.0.0")
endforeach()

# login.test.ts uses these programs. They are the ones of a release: a test cannot answer in the place of a person.
foreach(program IN ITEMS alr alr-broker alr-target)
  add_executable(${program}-release $<TARGET_OBJECTS:${program}> "${PROJECT_SOURCE_DIR}/src/platform/terminal_no_tests.c")
  target_link_libraries(${program}-release PRIVATE $<TARGET_PROPERTY:${program},LINK_LIBRARIES>)
  set_target_properties(${program}-release PROPERTIES OUTPUT_NAME ${program}
    RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:alr>/versions/release")
endforeach()

# These tests use the programs as an agent does: through the Broker and TLS to a Target Tool on this PC.
if(ALR_BUN_TESTS)
  find_program(ALR_BUN NAMES bun REQUIRED)
  foreach(file IN ITEMS ping run long_commands jobs files folders folder_race copy compression output broker other_user false_broker hostile_target login slow_connections names access removed_jobs account
      plugin kit script update setup_windows setup_ssh install_linux system services)
    add_test(NAME bun.${file}
      COMMAND "${CMAKE_COMMAND}" -E env "ALR_BIN=$<TARGET_FILE_DIR:alr>"
        "${ALR_BUN}" test --timeout 60000 "./${file}.test.ts"
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(bun.${file} PROPERTIES TIMEOUT 600)
  endforeach()
  # With ALR_LARGE_TESTS=1 it copies a file of more than 4 GB.
  set_tests_properties(bun.copy PROPERTIES TIMEOUT 1800)
endif()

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
foreach(program IN ITEMS alr alr-broker alr-target tls_check)
  add_test(NAME ${program}.dependencies
    COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:${program}>" ${list_libraries}
      "-DFORBIDDEN=${forbidden}" -P "${CMAKE_CURRENT_SOURCE_DIR}/dependencies.cmake")
endforeach()

if(MSVC)
  set(list_sections "-DTOOL=${ALR_DUMPBIN}" "-DARGUMENTS=/nologo /headers")
else()
  set(list_sections "-DTOOL=${CMAKE_READELF}" "-DARGUMENTS=-W -S")
endif()
# The sanitizers add memory to each array.
if(NOT ALR_SANITIZE)
  add_test(NAME alr-target.memory
    COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:alr-target>" ${list_sections} -DLIMIT=6000000
      -P "${CMAKE_CURRENT_SOURCE_DIR}/static_memory.cmake")
endif()

# The build runs the same script on the repo. See cmake/AlrSourceScan.cmake.
function(alr_scan_test fixture)
  alr_test(source_scan.${fixture}
    "-DCOMMAND=${CMAKE_COMMAND}\;-DROOT=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/${fixture}\;-P\;${PROJECT_SOURCE_DIR}/cmake/source_scan.cmake"
    ${ARGN})
endfunction()
alr_scan_test(scan_clean -DEXIT=0)
alr_scan_test(scan_goto -DEXIT=1 "-DSTDERR_MATCHES=src/bad.c: goto is not permitted")
alr_scan_test(scan_open_comment -DEXIT=1 "-DSTDERR_MATCHES=src/bad.c: a comment has no end")
alr_scan_test(scan_direct_output -DEXIT=1
  "-DSTDERR_MATCHES=src/cli/cmd_bad.c: a command must print through cli/output.h, not with printf")
alr_scan_test(scan_os_header -DEXIT=1 "-DSTDERR_MATCHES=src/bad.c: <windows.h> is permitted only in src/platform")
alr_scan_test(scan_os_condition -DEXIT=1 "-DSTDERR_MATCHES=src/bad.c: an operating system condition is permitted only in src/platform")

if(ALR_FUZZ)
  add_subdirectory(fuzz)
endif()
