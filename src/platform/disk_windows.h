#ifndef ALR_PLATFORM_DISK_WINDOWS_H
#define ALR_PLATFORM_DISK_WINDOWS_H

/* Only for the Windows files of this folder. The functions are in disk_windows.c. */

#include "platform/windows_common.h"

#include "platform/disk.h"

enum { ALR_WIDE_PATH_CHARS = ALR_MAX_FILE_PATH_BYTES + 8 };

/* The meaning of a system error. */
enum alr_disk_status alr_windows_disk_reason(DWORD error);

/* Makes a full path with the prefix that permits more than 260 characters. */
enum alr_disk_status alr_windows_disk_path(const char *path, wchar_t result[ALR_WIDE_PATH_CHARS]);

/* Makes each folder above the file. The rights come from the folder above. */
enum alr_disk_status alr_windows_create_folders(wchar_t *path);

/* Takes an open handle to a normal file. It closes the handle after an error. */
enum alr_disk_status alr_windows_disk_take(HANDLE handle, struct alr_disk_file *file);

#endif
