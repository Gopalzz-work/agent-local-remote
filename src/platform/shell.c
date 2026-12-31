#include "platform/shell.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* Both slashes separate folders on Windows. No shell has a backslash in its name on Linux. */
static const char *file_name(const char *path)
{
    const char *name = path;
    for (const char *at = path; *at != '\0'; at++) {
        if (*at == '/' || *at == '\\') {
            name = at + 1;
        }
    }
    return name;
}

/* <small> has only small letters. */
static bool same_text(const char *text, const char *small)
{
    size_t i = 0;
    while (small[i] != '\0' && tolower((unsigned char)text[i]) == small[i]) {
        i++;
    }
    return small[i] == '\0' && text[i] == '\0';
}

enum alr_shell_kind alr_shell_kind(const char *shell)
{
    static const struct {
        const char *name;
        enum alr_shell_kind kind;
    } names[] = {
        {"cmd", ALR_SHELL_CMD},
        {"cmd.exe", ALR_SHELL_CMD},
        {"powershell", ALR_SHELL_POWERSHELL},
        {"powershell.exe", ALR_SHELL_POWERSHELL},
        {"pwsh", ALR_SHELL_POWERSHELL},
        {"pwsh.exe", ALR_SHELL_POWERSHELL},
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (same_text(file_name(shell), names[i].name)) {
            return names[i].kind;
        }
    }
    return ALR_SHELL_POSIX;
}

bool alr_shell_powershell(const char *command, char *text, size_t size)
{
    /* The line ends protect the text after a comment. */
    const int length = snprintf(text, size,
                                "%s\nif (-not $?) { if ($LASTEXITCODE) { exit $LASTEXITCODE }; exit 1 }\nexit 0",
                                command);
    return length > 0 && (size_t)length < size;
}
