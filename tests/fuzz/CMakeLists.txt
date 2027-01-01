# Fuzz tests with libFuzzer. docs/fuzz-tests.md explains them. Only the preset linux-fuzz builds them.

# The sources of a program without its main function and without <files>.
function(alr_program_sources out program)
  get_target_property(files ${program} SOURCES)
  list(REMOVE_ITEM files ${ARGN})
  list(TRANSFORM files PREPEND "${PROJECT_SOURCE_DIR}/src/")
  set(${out} ${files} PARENT_SCOPE)
endfunction()

# alr_fuzz_test(<name> LIBRARIES <library>... SOURCES <file>... [WRAP <function>...] [LENGTH <bytes>])
# <name>.inputs runs each saved input. <name>.short looks for new defects.
function(alr_fuzz_test name)
  cmake_parse_arguments(ARG "" "LENGTH" "LIBRARIES;SOURCES;WRAP" ${ARGN})
  add_executable(fuzz_${name} fuzz_${name}.c ${ARG_SOURCES})
  target_compile_definitions(fuzz_${name} PRIVATE _GNU_SOURCE)
  target_link_libraries(fuzz_${name} PRIVATE ${ARG_LIBRARIES})
  target_link_options(fuzz_${name} PRIVATE -fsanitize=fuzzer)
  foreach(function IN LISTS ARG_WRAP)
    target_link_options(fuzz_${name} PRIVATE "-Wl,--wrap=${function}")
  endforeach()
  set(inputs "${CMAKE_CURRENT_SOURCE_DIR}/inputs/${name}")
  file(GLOB saved CONFIGURE_DEPENDS "${inputs}/*")
  add_test(NAME fuzz.${name}.inputs COMMAND fuzz_${name} ${saved})
  set(found "${CMAKE_CURRENT_BINARY_DIR}/found/${name}")
  file(MAKE_DIRECTORY "${found}")
  add_test(NAME fuzz.${name}.short COMMAND fuzz_${name} -max_total_time=${ALR_FUZZ_SECONDS} -timeout=20
    -rss_limit_mb=4096 -max_len=${ARG_LENGTH} -print_final_stats=1 "-dict=${CMAKE_CURRENT_SOURCE_DIR}/words.dict"
    "-artifact_prefix=${CMAKE_CURRENT_BINARY_DIR}/${name}-" "${found}" "${inputs}")
  math(EXPR limit "${ALR_FUZZ_SECONDS} + 300")
  set_tests_properties(fuzz.${name}.short PROPERTIES TIMEOUT ${limit})
endfunction()

alr_fuzz_test(link LIBRARIES alr_link LENGTH 8192)
alr_fuzz_test(login SOURCES secrets.c LIBRARIES alr_secure LENGTH 512
  WRAP alr_scram_derive alr_random_bytes)
alr_fuzz_test(tls SOURCES network.c LIBRARIES alr_secure LENGTH 8192)

set(world network.c packets.c plain_tls.c world.c)
# files.c replaces the process for the files: the operations run in the program of the fuzz test.
# Without target/system_helper.c, a fuzz test has no code that stops a process or changes a service.
alr_program_sources(target_sources alr-target target/file_process.c target/files.c target/main.c target/system_helper.c
  target/update_run.c)
alr_fuzz_test(target SOURCES ${world} files.c holders.c secrets.c target_system.c ${target_sources} LIBRARIES alr_copy alr_secure
  LENGTH 8192 WRAP alr_platform_now_ms alr_scram_derive alr_random_bytes)
alr_program_sources(broker_sources alr-broker broker/main.c broker/login.c broker/new_password.c broker/setup.c cli/client.c)
alr_fuzz_test(broker SOURCES ${world} ${broker_sources} LIBRARIES alr_secure LENGTH 8192
  WRAP alr_platform_now_ms alr_broker_stop alr_platform_errors_to_file alr_copy_source)
