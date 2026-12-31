# Finds C code that the compilers and clang-tidy do not reject.
#   cmake -DROOT=<folder with src and tests> -P source_scan.cmake
# It reads the C files in src and tests, but not in tests/fixtures.
cmake_minimum_required(VERSION 3.25)

set(standard_headers
  assert complex ctype errno fenv float inttypes iso646 limits locale math signal stdalign stdarg
  stdatomic stdbool stddef stdint stdio stdlib stdnoreturn string tgmath threads time uchar wchar wctype)
# These permitted libraries are the same on each system.
set(library_header "^(openssl/.*|lz4\\.h)$")
# A command of the CLI prints only through cli/output.h, so that it has the output limit and the JSON option.
set(direct_output "(^|[^A-Za-z0-9_])(v?f?printf|f?puts|f?putc|putchar|fwrite|perror|stdout|stderr)([^A-Za-z0-9_]|$)")
set(os_condition "#[ \t]*(if|ifdef|ifndef|elif)[^\n]*(_WIN32|_WIN64|_MSC_VER|__MINGW|__linux|__unix|__gnu_linux|__GLIBC__)")

file(GLOB_RECURSE files RELATIVE "${ROOT}"
  "${ROOT}/src/*.c" "${ROOT}/src/*.h" "${ROOT}/src/*.h.in" "${ROOT}/tests/*.c" "${ROOT}/tests/*.h")
list(FILTER files EXCLUDE REGEX "^tests/fixtures/")
if(NOT files)
  message(FATAL_ERROR "No C files in ${ROOT}")
endif()

set(findings 0)
macro(report text)
  message(NOTICE "${file}: ${text}")
  math(EXPR findings "${findings} + 1")
endmacro()

# Removes each string, character constant and comment from <code>, from left to right.
# It uses no regex for a full comment, because the regex engine of CMake overflows its stack on a long one.
function(remove_text code_variable)
  set(rest "${${code_variable}}")
  # Join continued lines. Remove escapes that can hide the end of a string.
  string(REGEX REPLACE "\\\\\r?\n" "" rest "${rest}")
  string(REGEX REPLACE "\\\\[\\\"']" "" rest "${rest}")
  set(result "")
  while(rest MATCHES "[\"']|//|/\\*")
    set(start "${CMAKE_MATCH_0}")
    string(FIND "${rest}" "${start}" position)
    string(SUBSTRING "${rest}" 0 ${position} before)
    string(LENGTH "${start}" length)
    math(EXPR position "${position} + ${length}")
    string(SUBSTRING "${rest}" ${position} -1 rest)
    string(APPEND result "${before} ")

    if(start STREQUAL "/*")
      set(end "*/")
    elseif(start STREQUAL "//")
      set(end "\n")
    else()
      set(end "${start}")
    endif()
    string(FIND "${rest}" "${end}" position)
    string(FIND "${rest}" "\n" line_end)
    if(start STREQUAL "//")
      # Keep the line end, because it ends a preprocessor line too.
      set(length 0)
      if(position EQUAL -1)
        string(LENGTH "${rest}" position)
      endif()
    elseif(position EQUAL -1 AND start STREQUAL "/*")
      report("a comment has no end")
      set(findings ${findings} PARENT_SCOPE)
      break()
    elseif(NOT start STREQUAL "/*" AND (position EQUAL -1 OR (NOT line_end EQUAL -1 AND line_end LESS position)))
      # A quote with no partner in its line, for example in an #error text.
      continue()
    else()
      string(LENGTH "${end}" length)
    endif()
    math(EXPR position "${position} + ${length}")
    string(SUBSTRING "${rest}" ${position} -1 rest)
  endwhile()
  set(${code_variable} "${result}${rest}" PARENT_SCOPE)
endfunction()

foreach(file IN LISTS files)
  file(READ "${ROOT}/${file}" code)
  remove_text(code)

  if(code MATCHES "(^|[^A-Za-z0-9_])goto([^A-Za-z0-9_]|$)")
    report("goto is not permitted")
  endif()
  if(file MATCHES "^src/cli/cmd_" AND code MATCHES "${direct_output}")
    report("a command must print through cli/output.h, not with ${CMAKE_MATCH_2}")
  endif()
  # The fuzz tests are only for Linux, and they take the place of parts of the platform layer.
  if(file MATCHES "^(src/platform|tests/fuzz)/")
    continue()
  endif()
  if(code MATCHES "${os_condition}")
    report("an operating system condition is permitted only in src/platform")
  endif()
  string(REGEX MATCHALL "#[ \t]*include[ \t]*<[^>\n]*>" includes "${code}")
  foreach(include IN LISTS includes)
    string(REGEX REPLACE ".*<(.*)>" "\\1" header "${include}")
    string(REGEX REPLACE "\\.h$" "" name "${header}")
    if(NOT name IN_LIST standard_headers AND NOT header MATCHES "${library_header}")
      report("<${header}> is permitted only in src/platform")
    endif()
  endforeach()
endforeach()

if(findings)
  message(FATAL_ERROR "The source scan has ${findings} finding(s).")
endif()
