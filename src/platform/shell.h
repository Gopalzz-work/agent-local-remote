#ifndef ALR_PLATFORM_SHELL_H
#define ALR_PLATFORM_SHELL_H

/* Only for the files of this folder: how a shell gets the text of a command. */

#include <stdbool.h>
#include <stddef.h>

enum alr_shell_kind {
    /* <shell> -c <text> */
    ALR_SHELL_POSIX,
    /* <shell> -NoProfile -NonInteractive -Command <text of alr_shell_powershell> */
    ALR_SHELL_POWERSHELL,
    /* cmd /d /s /c "<text>", with no change of the text */
    ALR_SHELL_CMD
};

/* The kind follows from the file name. */
enum alr_shell_kind alr_shell_kind(const char *shell);

/* PowerShell returns 1 for each error of a program. This text returns the exit code of the program. */
bool alr_shell_powershell(const char *command, char *text, size_t size);

#endif
