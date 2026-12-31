#ifndef ALR_TARGET_JOB_OUTPUT_H
#define ALR_TARGET_JOB_OUTPUT_H

/* The saved output of a Job. The holder writes it, and the Target Tool reads it at the same time.
 *
 * The output is a list of records: channel (1 byte, 1 = stdout, 2 = stderr), zero (1), size (2), data.
 * The records are in parts, and each part is a file in the folder of the Job with its number as the name.
 * A record is always in one part. When there are too many parts, the oldest part that is not one of the
 * first ALR_JOB_START_PARTS is deleted.
 *
 * A position is <part> * ALR_JOB_PART_BYTES + <place in the part>. A newer version must keep this format,
 * because a holder of an old version can still run. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/store.h"

struct alr_output_writer {
    const char *folder;
    struct alr_store file;
    uint32_t part;
    bool open;
    bool failed;       /* A write was not possible. All later output is lost. */
    uint64_t position; /* The end of the saved output. */
};

/* <size> is 1 to ALR_BLOCK_BYTES. */
void alr_output_add(struct alr_output_writer *writer, uint8_t channel, const uint8_t *data, size_t size);
void alr_output_close(struct alr_output_writer *writer);

enum alr_output_status {
    ALR_OUTPUT_DATA,
    /* The parts at this place were deleted. */
    ALR_OUTPUT_GAP,
    /* No more output is there now. */
    ALR_OUTPUT_END,
    /* There is no record at this position. */
    ALR_OUTPUT_WRONG
};

struct alr_output {
    uint8_t channel;
    const uint8_t *data; /* Valid until the next call. */
    size_t size;         /* After a gap: 0. */
    uint64_t missing;    /* Only after a gap: the approximate number of bytes. */
    uint64_t next;       /* The position after this part of the output. */
};

/* Reads the record at <position>. <end> is the end of the saved output. */
enum alr_output_status alr_output_read(const char *folder, uint64_t position, uint64_t end,
                                       struct alr_output *output);

/* A position after all output, for a Job that did not save its end. */
uint64_t alr_output_find_end(const char *folder);

#endif
