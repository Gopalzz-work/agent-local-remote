# Builds OpenSSL as two static libraries. Link to alr_openssl to use them.
# A finished build stays in ALR_DEPS_DIR, and each preset and each CI run uses it again.
# Necessary programs: Perl and make on Linux, native Perl and NASM on Windows.
# Before each release, look for a newer 3.5 patch: https://openssl-library.org/source/

set(alr_openssl_version 3.5.10)
set(alr_openssl_sha256 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03)

# The parts that are left out. What stays is TLS 1.3, X25519, ML-KEM, ML-DSA, AES-GCM, SHA-2, SHA-3,
# HMAC, HKDF, PBKDF2, and X.509 and PEM files.
set(alr_openssl_without
  # Programs, documents and tests of OpenSSL.
  apps docs tests makedepend
  # Code that OpenSSL loads at run time, and settings from a file outside the program.
  shared dso module engine legacy autoload-config
  # Names of source files. They put folder names of the build PC into the programs.
  filenames
  # Old TLS versions, DTLS and QUIC. Only TLS 1.3 stays.
  ssl3 tls1 tls1_1 tls1_2 dgram dtls quic
  # TLS functions that we do not use.
  comp ct nextprotoneg psk srp srtp ssl-trace tls-deprecated-ec
  # Certificate services and message formats. A key is trusted by its value, not by an authority.
  cmp cms http ocsp rfc3779 ts
  # Old functions, console prompts and system features that we do not use.
  async deprecated ktls multiblock thread-pool ui-console winstore
  # Ciphers.
  aria bf camellia cast chacha des idea ocb poly1305 rc2 rc4 rc5 seed siv sm4
  # Hash and password functions.
  argon2 blake2 cmac md2 md4 mdc2 rmd160 scrypt siphash sm3 whirlpool
  # Signatures and key exchange. X25519 needs "ec" and "ecx".
  dh dsa ec2m ecdsa gost slh-dsa sm2)

if(MSVC)
  set(system VC-WIN64A)
  set(make_names nmake)
  set(machine windows-x64)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64)$")
  set(system linux-${CMAKE_SYSTEM_PROCESSOR})
  set(make_names make)
  # It tells glibc from musl.
  execute_process(COMMAND "${CMAKE_C_COMPILER}" -dumpmachine
    OUTPUT_VARIABLE machine OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
else()
  message(FATAL_ERROR "No OpenSSL build for ${CMAKE_SYSTEM_PROCESSOR}.")
endif()

set(ALR_DEPS_DIR "${PROJECT_SOURCE_DIR}/build/deps" CACHE PATH "Folder for finished builds of third-party code.")
get_filename_component(compiler_dir "${CMAKE_C_COMPILER}" DIRECTORY)
find_program(ALR_MAKE NAMES ${make_names} HINTS "${compiler_dir}" REQUIRED)
# The Perl of MSYS2 cannot build for MSVC.
find_program(ALR_PERL NAMES perl HINTS C:/Strawberry/perl/bin REQUIRED)
if(MSVC)
  find_program(ALR_NASM NAMES nasm HINTS C:/Strawberry/c/bin REQUIRED)
endif()

list(TRANSFORM alr_openssl_without PREPEND no- OUTPUT_VARIABLE options)
list(JOIN options " " options)
# Everything that changes the libraries is part of the folder name.
file(SHA256 "${CMAKE_CURRENT_LIST_DIR}/build_openssl.cmake" key)
string(SHA256 key "${alr_openssl_sha256} ${options} ${system} ${machine} ${CMAKE_C_COMPILER_ID} ${key}")
string(SUBSTRING "${key}" 0 12 key)
set(openssl_dir "${ALR_DEPS_DIR}/openssl-${alr_openssl_version}-${key}")
set(ssl_library "${openssl_dir}/lib/libssl${CMAKE_STATIC_LIBRARY_SUFFIX}")
set(crypto_library "${openssl_dir}/lib/libcrypto${CMAKE_STATIC_LIBRARY_SUFFIX}")

add_custom_command(OUTPUT "${ssl_library}" "${crypto_library}"
  COMMAND "${CMAKE_COMMAND}"
    "-DVERSION=${alr_openssl_version}" "-DSHA256=${alr_openssl_sha256}"
    "-DSYSTEM=${system}" "-DOPTIONS=${options}" "-DOUT=${openssl_dir}"
    "-DCC=${CMAKE_C_COMPILER}" "-DMAKE=${ALR_MAKE}" "-DPERL=${ALR_PERL}" "-DNASM=${ALR_NASM}"
    -P "${CMAKE_CURRENT_LIST_DIR}/build_openssl.cmake"
  COMMENT "OpenSSL ${alr_openssl_version} (the first build takes some minutes)"
  VERBATIM)
add_custom_target(openssl_build DEPENDS "${ssl_library}" "${crypto_library}")

# CMake examines the include folder before the build makes it.
file(MAKE_DIRECTORY "${openssl_dir}/include")
find_package(Threads REQUIRED)
add_library(alr_openssl INTERFACE)
add_dependencies(alr_openssl openssl_build)
target_include_directories(alr_openssl SYSTEM INTERFACE "${openssl_dir}/include")
target_link_libraries(alr_openssl INTERFACE "${ssl_library}" "${crypto_library}" Threads::Threads)
if(WIN32)
  target_link_libraries(alr_openssl INTERFACE ws2_32 advapi32 crypt32 user32)
endif()
