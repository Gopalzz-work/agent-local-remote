#ifndef ALR_PLATFORM_WINDOWS_COMMON_H
#define ALR_PLATFORM_WINDOWS_COMMON_H

/* Only for the Windows files of this folder. */

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>

#include <windows.h>

#include <stdbool.h>

#include "common/limits.h"
#include "platform/disk.h"
#include "platform/io.h"

/* UTF-8 to UTF-16. Returns false if the text is not correct UTF-8 or does not fit. */
bool alr_windows_wide(const char *text, wchar_t *wide, size_t count);

/* UTF-16 to UTF-8. Returns false if the text is not correct UTF-16 or does not fit. */
bool alr_windows_narrow(const wchar_t *wide, char *text, size_t size);

/* Security attributes that give access to this user account only. The caller frees
 * lpSecurityDescriptor with LocalFree. */
bool alr_windows_private(SECURITY_ATTRIBUTES *attributes);

/* A pipe for one direction. The caller gives <other> to another process, and closes it. */
struct alr_io *alr_windows_pipe(bool to_other, HANDLE *other);
/* Ends the current or the next alr_io_wait. Each thread can call it. */
void alr_windows_wake(void);

/* True if the token has the same user account as this process. */
bool alr_windows_same_user(HANDLE token);

/* disk_windows.c */
enum { ALR_WINDOWS_PATH_CHARS = ALR_MAX_FILE_PATH_BYTES + 8 };
enum alr_disk_status alr_windows_disk_reason(DWORD error);
/* Makes a full path with the prefix that permits more than 260 characters. <result> has
 * ALR_WINDOWS_PATH_CHARS characters. */
enum alr_disk_status alr_windows_disk_path(const char *path, wchar_t *result);
/* Makes each folder above the file. The rights come from the folder above. */
enum alr_disk_status alr_windows_create_folders(wchar_t *path);

#endif
