#ifndef ALR_PLATFORM_STORE_H
#define ALR_PLATFORM_STORE_H

/* Folders with numbers as names, and files that grow. One process writes such a file while another one
 * reads it. files.h has the small state files. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/files.h"

struct alr_store {
    void *handle;
    int descriptor;
};

/* Makes a new file. An old file with this name is replaced. */
bool alr_store_create(const char *path, struct alr_store *store);
/* Adds bytes to the end. It is not forced to the disk. */
bool alr_store_add(struct alr_store *store, const uint8_t *data, size_t size);
void alr_store_close(struct alr_store *store);

/* Reads a part of a file. <done> is less than <size> only at the end of the file. */
enum alr_file_status alr_store_read(const char *path, uint32_t offset, uint8_t *data, size_t size,
                                    size_t *done);

/* Reads a name that is a number, with no zero before it. */
bool alr_store_number(const char *name, uint32_t *number);
/* Finds the files and folders whose name is a number. Returns how many are in <numbers>. */
size_t alr_folder_numbers(const char *path, uint32_t *numbers, size_t limit);
/* Deletes a folder and the files in it, but no folder in it. A missing folder is not an error. */
bool alr_folder_remove(const char *path);

#endif
