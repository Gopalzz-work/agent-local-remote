#ifndef ALR_TARGET_OPERATIONS_LIST_H
#define ALR_TARGET_OPERATIONS_LIST_H

/* The functions in the table of operations.c. */

#include "target/operations.h"

/* op_ping.c */
bool alr_ping_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_ping_step(struct alr_request *request);

/* op_read.c */
bool alr_read_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_read_step(struct alr_request *request);
void alr_read_stop(struct alr_request *request);
/* For each operation that has a path: checks it and adds a null character. After false, the request is
 * finished with an error. */
bool alr_request_path(struct alr_request *request, const uint8_t *data, size_t size,
                      char path[ALR_MAX_FILE_PATH_BYTES]);

#endif
