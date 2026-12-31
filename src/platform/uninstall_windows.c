#include "platform/uninstall.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "platform/copy.h"
#include "platform/windows_common.h"

enum { COMMAND_CHARS = 3 * ALR_MAX_PATH_BYTES };

/* The script stops the service of this process. Windows does not stop the other processes of a service, so
 * the script continues. */
static bool start(const char *script)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    wchar_t folder[ALR_MAX_PATH_BYTES];
    wchar_t program[ALR_MAX_PATH_BYTES];
    wchar_t command[COMMAND_CHARS];
    const UINT length = GetSystemDirectoryW(folder, ALR_MAX_PATH_BYTES);
    if (length == 0 || length >= ALR_MAX_PATH_BYTES || !alr_windows_wide(script, wide, ALR_MAX_PATH_BYTES) ||
        swprintf(program, ALR_MAX_PATH_BYTES, L"%ls\\WindowsPowerShell\\v1.0\\powershell.exe", folder) < 0 ||
        swprintf(command, COMMAND_CHARS,
                 L"\"%ls\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"%ls\" -Remove -DelaySeconds %u",
                 program, wide, ALR_UNINSTALL_DELAY_SECONDS) < 0) {
        return false;
    }
    STARTUPINFOW options = {.cb = sizeof options};
    PROCESS_INFORMATION process = {0};
    /* The current folder is not the program folder, because an open folder cannot be deleted. */
    if (!CreateProcessW(program, command, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, NULL, folder,
                        &options, &process)) {
        return false;
    }
    (void)CloseHandle(process.hThread); /* The new process continues without these handles. */
    (void)CloseHandle(process.hProcess);
    return true;
}

enum alr_uninstall_status alr_uninstall_start(const char *state_folder)
{
    char state[ALR_MAX_PATH_BYTES];
    char script[ALR_MAX_PATH_BYTES];
    if (!alr_copy_source("state", state, sizeof state) || strcmp(state, state_folder) != 0 ||
        !alr_copy_source("setup.ps1", script, sizeof script) || !alr_copy_exists(script)) {
        return ALR_UNINSTALL_NOT_INSTALLED;
    }
    return start(script) ? ALR_UNINSTALL_STARTED : ALR_UNINSTALL_FAILED;
}
