configure_file(common/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/common/version.h" @ONLY)

# The only code that can use operating system headers and conditions.
if(WIN32)
  add_library(alr_platform STATIC platform/platform_windows.c)
else()
  add_library(alr_platform STATIC platform/platform_linux.c)
endif()
target_include_directories(alr_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(alr_platform PUBLIC alr_options)

add_library(alr_common STATIC common/program.c)
target_include_directories(alr_common PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(alr_common PUBLIC alr_platform)

add_executable(alr cli/main.c)
add_executable(alr-broker broker/main.c)
add_executable(alr-target target/main.c)
foreach(program IN ITEMS alr alr-broker alr-target)
  target_link_libraries(${program} PRIVATE alr_common)
endforeach()
