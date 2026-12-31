# Each full build scans the C code. A finding fails the build.
add_custom_target(source_scan ALL
  COMMAND "${CMAKE_COMMAND}" "-DROOT=${PROJECT_SOURCE_DIR}" -P "${PROJECT_SOURCE_DIR}/cmake/source_scan.cmake"
  COMMENT "Scanning the C code for goto and for operating system code"
  VERBATIM)
