# Build and test: cmake --workflow --preset <name>. "cmake --list-presets" lists the names.
# On Windows, windows-tidy needs a Visual Studio developer prompt. windows-msvc does not.
cmake_minimum_required(VERSION 3.25)
project(agent-local-remote VERSION 0.1.0 LANGUAGES C)

option(ALR_CLANG_TIDY "Run clang-tidy on each C file. A finding fails the build." OFF)
option(ALR_SANITIZE "Use the address and undefined-behaviour sanitizers (Linux)." OFF)
option(ALR_STATIC "Link the programs with no shared library. It needs a musl system, for example Alpine." OFF)

option(ALR_FUZZ "Build the fuzz tests with libFuzzer (Clang on Linux). It needs ALR_SANITIZE." OFF)
set(ALR_FUZZ_SECONDS 30 CACHE STRING "How long each fuzz test looks for new defects in ctest.")
# A program for people must not have it, because any program could then answer in the place of the person.
option(ALR_TEST_INPUT "Only for tests: the programs can read a password from the standard input." OFF)
option(ALR_BUN_TESTS "Run the tests that need Bun. Only the tests use Bun, not the build." ${ALR_TEST_INPUT})
if(ALR_BUN_TESTS AND NOT ALR_TEST_INPUT)
  message(FATAL_ERROR "ALR_BUN_TESTS needs ALR_TEST_INPUT.")
endif()

if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "Only Windows and Linux are supported.")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_COMPILE_WARNING_AS_ERROR ON)
# A Target has no other software, so the programs must not need the Visual C++ runtime DLL.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

include(cmake/AlrOptions.cmake)
include(cmake/AlrOpenSSL.cmake)
include(cmake/AlrLz4.cmake)
include(cmake/AlrSourceScan.cmake)

add_subdirectory(src)

enable_testing()
add_subdirectory(tests)
