# Downloads OpenSSL, checks its hash and builds the static libraries. AlrOpenSSL.cmake runs it.
#   -DVERSION -DSHA256   the release
#   -DSYSTEM -DOPTIONS   for the Configure script of OpenSSL
#   -DOUT=<folder>       gets include, lib and LICENSE.txt. The script does nothing if they exist.
#   -DCC -DMAKE -DPERL -DNASM   NASM only for MSVC
cmake_minimum_required(VERSION 3.25)

get_filename_component(deps "${OUT}" DIRECTORY)
# Two presets can need the same build at the same time.
file(LOCK "${deps}/openssl.lock" GUARD PROCESS TIMEOUT 3600)
if(EXISTS "${OUT}/LICENSE.txt")
  return()
endif()

set(tarball "${deps}/download/openssl-${VERSION}.tar.gz")
file(DOWNLOAD "https://github.com/openssl/openssl/releases/download/openssl-${VERSION}/openssl-${VERSION}.tar.gz"
  "${tarball}" EXPECTED_HASH "SHA256=${SHA256}" TLS_VERIFY ON)

set(work "${OUT}.work")
file(REMOVE_RECURSE "${OUT}" "${work}")
file(ARCHIVE_EXTRACT INPUT "${tarball}" DESTINATION "${work}")
set(source "${work}/openssl-${VERSION}")

# The output goes to a file, because it is long and MSBuild finds false errors in it.
set(log "${OUT}.log")
file(REMOVE "${log}")
function(run)
  execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${source}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
  file(APPEND "${log}" "${output}")
  if(NOT result EQUAL 0)
    string(LENGTH "${output}" length)
    if(length GREATER 4000)
      math(EXPR start "${length} - 4000")
      string(SUBSTRING "${output}" ${start} -1 output)
    endif()
    message(FATAL_ERROR "OpenSSL: ${ARGV0} failed (${result}). Full output: ${log}\n${output}")
  endif()
endfunction()

separate_arguments(options UNIX_COMMAND "${OPTIONS}")
if(SYSTEM MATCHES "^VC-")
  get_filename_component(nasm_dir "${NASM}" DIRECTORY)
  set(ENV{PATH} "${nasm_dir};$ENV{PATH}")
  set(compiler "")
  set(jobs /S)
  set(suffix .lib)
else()
  set(compiler "CC=${CC}")
  if(DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL})
    set(jobs -j$ENV{CMAKE_BUILD_PARALLEL_LEVEL})
  else()
    cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)
    set(jobs -j${cores})
  endif()
  # make must not use the job server of an outer make.
  unset(ENV{MAKEFLAGS})
  set(suffix .a)
endif()
run("${PERL}" Configure ${SYSTEM} ${options} ${compiler})
run("${MAKE}" ${jobs} build_libs)

file(COPY "${source}/libssl${suffix}" "${source}/libcrypto${suffix}" DESTINATION "${OUT}/lib")
file(COPY "${source}/include/openssl" DESTINATION "${OUT}/include" FILES_MATCHING PATTERN "*.h")
if(SYSTEM MATCHES "^VC-")
  # The linker looks for it when it makes a debug build.
  file(COPY "${source}/ossl_static.pdb" DESTINATION "${OUT}/lib")
endif()
# The last file shows that the build is complete.
file(COPY_FILE "${source}/LICENSE.txt" "${OUT}/LICENSE.txt")
file(REMOVE_RECURSE "${work}")
file(REMOVE "${log}")
