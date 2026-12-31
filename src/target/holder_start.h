#ifndef ALR_TARGET_HOLDER_START_H
#define ALR_TARGET_HOLDER_START_H

/* Starts a holder (target/holder.h) and connects to it. */

#include <stdbool.h>
#include <stddef.h>

#include "common/limits.h"
#include "platform/io.h"

struct alr_holder_start {
    struct alr_io *report; /* A new holder writes the name of its connection here. NULL: no start runs. */
    size_t size;
    char endpoint[ALR_MAX_PATH_BYTES];
};

/* <folder> exists and is empty. */
bool alr_holder_start(struct alr_holder_start *start, const char *folder);
/* Returns true if something moved. At the end it sets <io>, or <error> if the holder did not start. */
bool alr_holder_start_step(struct alr_holder_start *start, struct alr_io **io, const char **error);
void alr_holder_start_stop(struct alr_holder_start *start);

#endif
