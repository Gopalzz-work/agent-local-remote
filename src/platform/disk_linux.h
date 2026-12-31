#ifndef ALR_PLATFORM_DISK_LINUX_H
#define ALR_PLATFORM_DISK_LINUX_H

/* Only for the Linux files of this folder. The functions are in disk_linux.c. */

#include <sys/stat.h>

#include "platform/disk.h"

/* The meaning of errno. */
enum alr_disk_status alr_linux_disk_reason(int error);

/* Makes each folder above the file. */
enum alr_disk_status alr_linux_create_folders(const char *path);

/* Takes an open descriptor. It closes the descriptor if it is not a normal file. */
enum alr_disk_status alr_linux_disk_take(int descriptor, struct alr_disk_file *file);

#endif
