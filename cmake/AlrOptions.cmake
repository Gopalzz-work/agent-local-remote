# The compiler rules for our own C code. OpenSSL and LZ4 must not link to alr_options.
add_library(alr_options INTERFACE)

if(MSVC)
  target_compile_options(alr_options INTERFACE /W4 /permissive- /utf-8)
  # The replacements that MSVC recommends (such as memcpy_s) do not exist in glibc and musl.
  target_compile_definitions(alr_options INTERFACE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(alr_options INTERFACE
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wvla -Wformat=2
    -Wundef -Wstrict-prototypes -Wmissing-prototypes)
endif()

if(ALR_SANITIZE)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "ALR_SANITIZE works on Linux only.")
  endif()
  set(alr_sanitize -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_compile_options(alr_options INTERFACE ${alr_sanitize} -fno-omit-frame-pointer)
  target_link_options(alr_options INTERFACE ${alr_sanitize})
endif()

if(ALR_FUZZ)
  if(NOT ALR_SANITIZE OR NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "ALR_FUZZ needs Clang and ALR_SANITIZE.")
  endif()
  # The programs tell libFuzzer which code an input reached.
  list(APPEND alr_sanitize -fsanitize=fuzzer-no-link)
  target_compile_options(alr_options INTERFACE -fsanitize=fuzzer-no-link)
  target_link_options(alr_options INTERFACE -fsanitize=fuzzer-no-link)
endif()

if(ALR_STATIC)
  # A plain -static program has a fixed address, which helps an attacker.
  target_link_options(alr_options INTERFACE -static-pie)
endif()

if(ALR_CLANG_TIDY)
  find_program(ALR_CLANG_TIDY_EXE NAMES clang-tidy REQUIRED)
  execute_process(COMMAND "${ALR_CLANG_TIDY_EXE}" --version
    OUTPUT_VARIABLE alr_tidy_version COMMAND_ERROR_IS_FATAL ANY)
  # An older version ignores bugprone-unsafe-functions.CustomFunctions with no message.
  if(NOT alr_tidy_version MATCHES "version ([0-9]+)" OR CMAKE_MATCH_1 LESS 20)
    message(FATAL_ERROR "clang-tidy 20 or later is necessary: ${ALR_CLANG_TIDY_EXE}")
  endif()
  set(CMAKE_C_CLANG_TIDY "${ALR_CLANG_TIDY_EXE}")
endif()
