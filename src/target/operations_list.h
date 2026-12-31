#ifndef ALR_TARGET_OPERATIONS_LIST_H
#define ALR_TARGET_OPERATIONS_LIST_H

/* The functions in the table of operations.c. */

#include "target/operations.h"

/* op_ping.c */
bool alr_ping_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_ping_step(struct alr_request *request);

#endif
