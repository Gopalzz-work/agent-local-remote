#ifndef ALR_CLI_JOB_RECORD_H
#define ALR_CLI_JOB_RECORD_H

/* One Job in the answer of a Target (common/job.h), and its form in a list and in the JSON object. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "link/link.h"

enum { ALR_JOB_LINE_BYTES = 768 };

struct alr_job_record {
    uint64_t number;
    uint64_t state;
    uint32_t code;
    uint64_t seconds;
    uint64_t position;
    bool own;
    bool output_failed;
    bool controller_known; /* False: the next two members have no value. */
    char controller[ALR_MAX_ADDRESS_BYTES];
    uint8_t controller_id[4]; /* The first bytes. They are sufficient to see a difference. */
    char command[ALR_MAX_JOB_COMMAND_BYTES + 1];
};

/* The texts have no control characters after it. */
void alr_job_record_read(struct alr_job_record *record, const struct alr_chunk *chunk);

/* The short name for JSON. */
const char *alr_job_state_name(uint64_t state);
/* For example "ended with exit code 3". A text that is too long is cut. */
void alr_job_describe(const struct alr_job_record *record, char *text, size_t size);

/* Number, state, time, Controller, command, with two spaces between them, and a line end. */
void alr_job_record_line(const struct alr_job_record *record, char line[ALR_JOB_LINE_BYTES]);
/* The same Job as an object in the JSON list "jobs". */
void alr_job_record_row(const struct alr_job_record *record);

#endif
