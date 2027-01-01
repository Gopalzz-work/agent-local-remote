configure_file(common/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/common/version.h" @ONLY)

# The only code that can use operating system headers and conditions.
if(WIN32)
  add_library(alr_platform STATIC
    platform/disk.c platform/memory.c platform/disk_windows.c platform/files_windows.c platform/folder_windows.c platform/io_windows.c
    platform/new_entry_windows.c
    platform/network.c platform/network_windows.c platform/platform_windows.c
    platform/process_windows.c platform/records_windows.c
    platform/shell.c platform/store.c platform/store_windows.c platform/walk.c platform/terminal_windows.c)
  target_link_libraries(alr_platform PRIVATE advapi32 bcrypt iphlpapi mswsock ntdll shell32 ws2_32)
else()
  add_library(alr_platform STATIC
    platform/disk.c platform/memory.c platform/disk_linux.c platform/files_linux.c platform/folder_linux.c platform/io_linux.c
    platform/write_linux.c
    platform/new_entry_linux.c
    platform/network.c platform/network_linux.c platform/platform_linux.c
    platform/process_linux.c platform/records_linux.c
    platform/shell.c platform/store.c platform/store_linux.c platform/walk.c platform/terminal_linux.c)
  # For the user of a local connection (struct ucred), accept4 and flock.
  target_compile_definitions(alr_platform PRIVATE _GNU_SOURCE)
endif()
# System data, processes and services of the Target.
if(WIN32)
  target_sources(alr_platform PRIVATE platform/services_windows.c platform/system_windows.c)
else()
  target_sources(alr_platform PRIVATE platform/services_linux.c platform/system_linux.c)
endif()
# The Setup Kit and the installed Target Tool.
if(WIN32)
  target_sources(alr_platform PRIVATE
    platform/account_windows.c platform/copy_windows.c platform/service_windows.c platform/uninstall_windows.c
    platform/terminal_run.c platform/terminal_run_windows.c)
  target_link_libraries(alr_platform PRIVATE secur32 userenv wtsapi32)
else()
  target_sources(alr_platform PRIVATE
    platform/account_linux.c platform/copy_linux.c platform/service_linux.c platform/uninstall_linux.c
    platform/terminal_run.c platform/terminal_run_linux.c)
endif()
# The update of the Target Tool.
target_sources(alr_platform PRIVATE platform/successor.c)
if(WIN32)
  target_sources(alr_platform PRIVATE platform/program_file_windows.c platform/successor_windows.c)
else()
  target_sources(alr_platform PRIVATE platform/program_file_linux.c platform/successor_linux.c)
endif()
# Who answers the questions for a password: only a person, or also the standard input of a test.
if(ALR_TEST_INPUT)
  target_sources(alr_platform PRIVATE platform/terminal_with_tests.c)
else()
  target_sources(alr_platform PRIVATE platform/terminal_no_tests.c)
endif()
target_include_directories(alr_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(alr_platform PUBLIC alr_options)

add_library(alr_common STATIC common/address.c common/fields.c common/known_targets.c common/program.c
  common/setup_options.c)
target_sources(alr_common PRIVATE common/release.c common/release_version.c)
target_sources(alr_common PRIVATE common/safe_text.c)
target_include_directories(alr_common PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(alr_common PUBLIC alr_platform)

# Packets and streams, and the local connection. It has no TLS, so the CLI stays small.
add_library(alr_link STATIC link/compress.c link/link.c link/local.c link/packet.c)
target_link_libraries(alr_link PUBLIC alr_common PRIVATE alr_lz4)

# Both sides of a copy of files and folders.
add_library(alr_copy STATIC copy/receiver.c copy/report.c copy/sender.c)
target_link_libraries(alr_copy PUBLIC alr_link)

# The only code that uses TLS. The Broker and the Target Tool share it.
add_library(alr_tls STATIC tls/tls.c)
target_include_directories(alr_tls PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(alr_tls PUBLIC alr_options alr_openssl)

# The connection between two PCs, and the keys that have access.
add_library(alr_secure STATIC
  access/identity.c access/login.c access/password.c access/scram.c link/secure.c)
target_sources(alr_secure PRIVATE access/file_hash.c access/trust_list.c)
target_link_libraries(alr_secure PUBLIC alr_link alr_tls)

add_executable(alr
  cli/client.c cli/cmd_compression.c cli/cmd_connect.c cli/cmd_copy.c cli/cmd_delete.c cli/cmd_edit.c
  cli/cmd_find.c cli/cmd_job.c cli/cmd_kit.c cli/cmd_name.c cli/cmd_ping.c cli/cmd_read.c
  cli/cmd_run.c cli/cmd_setup.c cli/cmd_stop.c cli/cmd_write.c cli/json.c cli/log.c cli/main.c cli/output.c
  cli/run_arguments.c)
target_sources(alr PRIVATE cli/broker_check.c)
target_sources(alr PRIVATE cli/cmd_access.c cli/job_record.c)
target_sources(alr PRIVATE cli/cmd_system.c cli/table.c)
target_sources(alr PRIVATE cli/cmd_script.c)
target_link_libraries(alr PRIVATE alr_copy)

add_executable(alr-broker broker/broker.c broker/login.c broker/main.c broker/operations.c broker/relays.c broker/setup.c broker/targets.c)
target_sources(alr-broker PRIVATE broker/updates.c)
# The window for a new Tools Password sends its request as the CLI does.
target_sources(alr-broker PRIVATE broker/new_password.c cli/client.c)
target_link_libraries(alr-broker PRIVATE alr_secure)

add_executable(alr-target
  target/commands.c target/holder.c target/holder_start.c target/job_output.c target/jobs.c target/op_job.c target/run_options.c
  target/check.c target/login_delay.c target/logins.c target/main.c target/op_copy.c target/op_delete.c target/op_edit.c target/op_find.c
  target/op_compression.c target/op_ping.c target/op_read.c target/op_run.c target/op_search.c target/op_write.c target/operations.c
  target/pattern.c target/replace.c target/requests.c target/server.c
  target/set_password.c target/text.c target/version.c target/visit.c)
target_sources(alr-target PRIVATE target/op_update.c target/update_run.c)
target_sources(alr-target PRIVATE target/controllers.c target/op_access.c target/op_removed_jobs.c)
target_sources(alr-target PRIVATE target/op_system.c target/system_helper.c)
target_sources(alr-target PRIVATE target/file_process.c target/files.c)
target_link_libraries(alr-target PRIVATE alr_copy alr_secure)

# "alr script" uses this folder.
file(GLOB script_files CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/script/*")
add_custom_target(alr-script ALL
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:alr>/script"
  COMMAND "${CMAKE_COMMAND}" -E copy ${script_files} "$<TARGET_FILE_DIR:alr>/script"
  DEPENDS ${script_files} VERBATIM)

# The licenses of everything that is in the programs. A release has them.
add_custom_target(alr-licenses ALL
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:alr>/licenses"
  COMMAND "${CMAKE_COMMAND}" -E copy "${PROJECT_SOURCE_DIR}/licenses/GPL-3.0.txt"
    "${PROJECT_SOURCE_DIR}/licenses/musl.txt" "$<TARGET_FILE_DIR:alr>/licenses"
  COMMAND "${CMAKE_COMMAND}" -E copy "${PROJECT_SOURCE_DIR}/LICENSE" "$<TARGET_FILE_DIR:alr>/licenses/LGPL-3.0.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy "${openssl_dir}/LICENSE.txt" "$<TARGET_FILE_DIR:alr>/licenses/OpenSSL.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy "${lz4_dir}/LICENSE.txt" "$<TARGET_FILE_DIR:alr>/licenses/LZ4.txt"
  DEPENDS openssl_build VERBATIM)

# "alr kit" copies this folder. A release adds the programs for the other systems.
if(WIN32)
  set(kit_system windows-x64)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
  set(kit_system linux-arm64)
else()
  set(kit_system linux-x64)
endif()
file(GLOB kit_files CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/kit/*")
add_custom_target(alr-kit ALL
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:alr>/kit/${kit_system}"
  COMMAND "${CMAKE_COMMAND}" -E copy ${kit_files} "$<TARGET_FILE_DIR:alr>/kit"
  COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:alr-target>" "$<TARGET_FILE_DIR:alr>/kit/${kit_system}"
  DEPENDS alr-target ${kit_files} VERBATIM)
