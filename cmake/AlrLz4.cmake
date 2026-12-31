# Builds the block functions of LZ4 as a static library. Link to alr_lz4 to use them.
# The configure step downloads the source one time, and each preset uses it again.
# Before each release, look for a newer version: https://github.com/lz4/lz4/releases

set(alr_lz4_version 1.12.0)
# The release page has the same value in lz4-1.12.0.tar.gz.sha256.
set(alr_lz4_sha256 90da509d3f0e5d4c6457ab1046a32c986a8e0785ab899086df1cffbcc2220954)

string(SUBSTRING "${alr_lz4_sha256}" 0 12 key)
set(lz4_dir "${ALR_DEPS_DIR}/lz4-${alr_lz4_version}-${key}")
# Two presets can need the source at the same time.
file(LOCK "${ALR_DEPS_DIR}/lz4.lock" TIMEOUT 600)
if(NOT EXISTS "${lz4_dir}/LICENSE.txt")
  set(tarball "${ALR_DEPS_DIR}/download/lz4-${alr_lz4_version}.tar.gz")
  file(DOWNLOAD
    "https://github.com/lz4/lz4/releases/download/v${alr_lz4_version}/lz4-${alr_lz4_version}.tar.gz"
    "${tarball}" EXPECTED_HASH "SHA256=${alr_lz4_sha256}" TLS_VERIFY ON)
  file(REMOVE_RECURSE "${lz4_dir}" "${lz4_dir}.work")
  file(ARCHIVE_EXTRACT INPUT "${tarball}" DESTINATION "${lz4_dir}.work")
  set(source "${lz4_dir}.work/lz4-${alr_lz4_version}/lib")
  # Only the block functions. The frame and file functions of LZ4 use the heap.
  file(COPY "${source}/lz4.c" "${source}/lz4.h" DESTINATION "${lz4_dir}")
  # The last file shows that the folder is complete.
  file(COPY_FILE "${source}/LICENSE" "${lz4_dir}/LICENSE.txt")
  file(REMOVE_RECURSE "${lz4_dir}.work")
endif()
file(LOCK "${ALR_DEPS_DIR}/lz4.lock" RELEASE)

add_library(alr_lz4 STATIC "${lz4_dir}/lz4.c")
target_include_directories(alr_lz4 SYSTEM INTERFACE "${lz4_dir}")
# The working memory is on the stack (about 16 KB), and the functions that use the heap do not exist.
target_compile_definitions(alr_lz4 PRIVATE LZ4_HEAPMODE=0 LZ4_STATIC_LINKING_ONLY_DISABLE_MEMORY_ALLOCATION)
# Our compiler rules do not apply to LZ4, but the sanitizers do.
set_target_properties(alr_lz4 PROPERTIES C_CLANG_TIDY "" COMPILE_WARNING_AS_ERROR OFF)
if(ALR_SANITIZE)
  target_compile_options(alr_lz4 PRIVATE ${alr_sanitize} -fno-omit-frame-pointer)
endif()
