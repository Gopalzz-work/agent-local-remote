#ifndef ALR_COMMON_COPY_H
#define ALR_COMMON_COPY_H

/* The format of a copy of one file or one folder with all its content. The direction gives the operation:
 *
 *   PUT  Controller to Target. Arguments: the destination path. The Controller sends the entries, then END.
 *   GET  Target to Controller. Arguments: the source path. The Target sends the entries.
 *
 * The two channels:
 *   ENTRY    Records with this header: kind (1), size of the value (2). Then the value.
 *   CONTENT  The bytes of the open file.
 *
 * The first entry is the source itself, with an empty name. Each other entry goes into the open folder, and
 * its name is one name with no path. A file is open from FILE to FILE_END. */

#include <stdint.h>

#include "common/limits.h"

enum alr_copy_channel { ALR_COPY_ENTRY = 0, ALR_COPY_CONTENT = 1 };

enum alr_copy_kind {
    /* Value: permissions (4), name. See ALR_DISK_MODE_DEFAULT in platform/disk.h. */
    ALR_COPY_FOLDER = 1,
    ALR_COPY_FILE = 2,
    /* No value. It closes the open folder. */
    ALR_COPY_FOLDER_END = 3,
    /* Value: number of bytes of the file (8). Only now the file gets its name. */
    ALR_COPY_FILE_END = 4,
    /* The source has these, but a copy leaves them out. Value: path below the source. */
    ALR_COPY_LINK = 5,
    ALR_COPY_SPECIAL = 6
};

#define ALR_COPY_HEADER_BYTES 3U
#define ALR_COPY_MODE_BYTES 4U
#define ALR_COPY_RECORD_BYTES (ALR_COPY_HEADER_BYTES + ALR_COPY_MODE_BYTES + ALR_MAX_FILE_PATH_BYTES)

#endif
