#ifndef ALR_COMMON_FOUND_H
#define ALR_COMMON_FOUND_H

/* The operations for folders: LIST, FIND, SEARCH, MOVE and DELETE. Numbers have the highest byte first. Each
 * path in the arguments is a full path in UTF-8.
 *
 * Arguments:
 *   LIST    path of the folder
 *   FIND    size of the pattern (2), pattern, path of the folder
 *   SEARCH  flags (1), size of the text (2), text, size of the pattern (2, 0 = all files), pattern,
 *           path of a folder or a file
 *   MOVE    flags (1), size of the old path (2), old path, new path
 *   DELETE  flags (1), path
 *
 * LIST, FIND and SEARCH send records on channel 0. A record can continue in the next packet:
 *   size of the rest (2), then
 *   LIST    kind (1), bytes (8), time of the last change (8, seconds since 1970), name
 *   FIND    kind (1), path
 *   SEARCH  flags (1), number of the line (4), size of the path (2), path, the line without its end
 * A path starts at the folder of the arguments and has "/" between the names on each system. The numbers
 * of the kinds are in platform/folder.h.
 *
 * Result: the code is the number of records or of deleted entries. If something was not read, the status is
 * OK and the text tells it. If something was not deleted, the status is FAILED.
 *
 * Pattern: "*" and "?" and "[a-z]" do not match "/". A part "**" between "/" is each number of folders.
 * {a,b} is one of these texts. A pattern with no "/" is for the name, at each depth. Upper and lower case
 * are the same on Windows, for A to Z. */

enum {
    ALR_SEARCH_IGNORE_CASE = 1, /* For A to Z. */

    ALR_MOVE_REPLACE = 1, /* A file can replace a file. */

    ALR_DELETE_FOLDER = 1, /* A folder with everything in it. */

    /* A long line: text is missing before or after the part in the record. */
    ALR_FOUND_CUT_START = 1,
    ALR_FOUND_CUT_END = 2
};

enum {
    ALR_FOUND_SIZE_BYTES = 2,
    ALR_LIST_HEADER_BYTES = 17,
    ALR_FIND_HEADER_BYTES = 1,
    ALR_SEARCH_HEADER_BYTES = 7,
    /* A path, a line and the numbers. */
    ALR_MAX_RECORD_BYTES = 4096 + 512 + 32
};

#endif
