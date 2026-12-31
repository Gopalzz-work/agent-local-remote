#ifndef ALR_PLATFORM_WINDOWS_TERMINAL_H
#define ALR_PLATFORM_WINDOWS_TERMINAL_H

/* Only for the Windows files of this folder. */

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

/* Makes a command line. Each argument gets quotes. Returns false if it does not fit, or if an argument has
 * a double quote or a backslash at its end. NULL is after the last argument. */
bool alr_windows_quoted_line(const char *const *arguments, wchar_t *line, size_t count);

#endif
