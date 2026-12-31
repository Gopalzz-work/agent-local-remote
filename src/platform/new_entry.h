#ifndef ALR_PLATFORM_NEW_ENTRY_H
#define ALR_PLATFORM_NEW_ENTRY_H

/* New files and folders of the person, with a name from another PC. */

#include <stdbool.h>
#include <stdint.h>

#include "common/limits.h"
#include "platform/disk.h"
#include "platform/folder.h"

/* The path of an entry directly in <folder>. <name> comes from another PC, so it can be hostile. The result
 * is OK only if <name> is one normal name that this system uses with no change, so never "..", a path, a
 * drive, an alternate stream or a device. An entry that exists must have exactly this name and must not be a
 * link. <exists> tells if it is there now, and then <kind> is correct.
 *
 * It is a check before the use. A program on this PC that can write in <folder> can still put a link there
 * between the check and the use. */
enum alr_disk_status alr_new_entry(const char *folder, const char *name, char path[ALR_MAX_FILE_PATH_BYTES],
                                   bool *exists, enum alr_entry_kind *kind);

/* Makes a folder and the folders above it. An existing folder is correct too, and it does not change. <made>
 * tells if it is new. A new one has <mode>, but its owner can always write until alr_new_folder_finish. */
enum alr_disk_status alr_new_folder(const char *path, uint32_t mode, bool *made);
/* Gives a new folder its permissions. Call it after all its entries are there. */
enum alr_disk_status alr_new_folder_finish(const char *path, uint32_t mode);

#endif
