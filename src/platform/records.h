#ifndef ALR_PLATFORM_RECORDS_H
#define ALR_PLATFORM_RECORDS_H

/* Files that grow: the log and the saved output. Only the user account that made a file can use it. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { ALR_TIME_BYTES = 32 };

struct alr_record {
    void *handle;
    int descriptor;
};

/* Makes a new file. An existing file is an error. */
bool alr_record_create(const char *path, struct alr_record *record);
/* Adds one block to the end of a file, and makes the file if it is missing. Blocks that many processes
 * add at the same time do not mix. */
bool alr_record_append(const char *path, const uint8_t *data, size_t size);
bool alr_record_write(struct alr_record *record, const uint8_t *data, size_t size);
/* Returns false if the system did not save all data. */
bool alr_record_close(struct alr_record *record);

/* Deletes each normal file in <folder> that did not change for this time. It does not look into other
 * folders. A file that cannot be deleted stays until the next call. */
void alr_records_remove_old(const char *folder, uint32_t seconds);

/* The time in UTC, for example 2026-01-31T23:59:59Z. */
bool alr_record_time(char *text, size_t size);
/* No other process has this number while this process runs. */
uint32_t alr_record_process(void);

#endif
