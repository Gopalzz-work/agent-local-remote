#ifndef ALR_PLATFORM_WINDOWS_COMMON_H
#define ALR_PLATFORM_WINDOWS_COMMON_H

/* Only for the Windows files of this folder. */

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>

#include <windows.h>

#include <stdbool.h>

#include "common/limits.h"
#include "platform/io.h"

/* UTF-8 to UTF-16. Returns false if the text is not correct UTF-8 or does not fit. */
bool alr_windows_wide(const char *text, wchar_t *wide, size_t count);

/* UTF-16 to UTF-8. A text that is too long is cut, and a wrong character is replaced. */
void alr_windows_text(const wchar_t *wide, char *text, size_t size);
/* UTF-16 to UTF-8. Returns false if the text is not correct UTF-16 or does not fit. */
bool alr_windows_narrow(const wchar_t *wide, char *text, size_t size);

/* From now on, alr_windows_private gives access to the system and the administrators, and not to one
 * person. It is always so for a process of the system. */
void alr_windows_share_with_system(void);

/* Security attributes that give access to this user account only. The caller frees
 * lpSecurityDescriptor with LocalFree. */
bool alr_windows_private(SECURITY_ATTRIBUTES *attributes);
/* The same, and this user account is the owner. Without it, the owner of an object of an administrator is the group
 * of the administrators. So the other side of a pipe can use alr_windows_own_object. */
bool alr_windows_private_pipe(SECURITY_ATTRIBUTES *attributes);
/* True if the owner is this user account. Another account cannot make such an object, except with rights that
 * permit everything. */
bool alr_windows_own_object(HANDLE object);

/* A pipe for one direction. The caller gives <other> to another process, and closes it. */
struct alr_io *alr_windows_pipe(bool to_other, HANDLE *other);
/* The same for a process of this program, which takes its end with alr_io_open_standard. Another program cannot use it. */
struct alr_io *alr_windows_pipe_to_self(bool to_other, HANDLE *other);
/* Ends the current or the next alr_io_wait. Each thread can call it. */
void alr_windows_wake(void);

/* The command line of a program with its arguments, for CreateProcessW. <line> has ALR_MAX_COMMAND_LINE_CHARS.
 * The list of the arguments ends with NULL. */
bool alr_windows_line(const char *program, const char *const *arguments, wchar_t *line);

/* successor_windows.c: ends the second Target Tool of an update, if there is one. A service calls it before it
 * reports its end, so that the port is free for the next start. */
void alr_windows_end_successor(void);

/* The result of GetTokenInformation for TokenUser, with space for the SID. */
union alr_token_user {
    TOKEN_USER user;
    BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
};

/* A group for processes. When this process ends, Windows closes the last handle of the group and stops them. <more> is 0,
 * or more flags for the limits. NULL after an error. */
HANDLE alr_windows_new_group(DWORD more);

/* True if the token has the same user account as this process. */
bool alr_windows_same_user(HANDLE token);

#endif
