#ifndef ALR_TARGET_OPERATIONS_LIST_H
#define ALR_TARGET_OPERATIONS_LIST_H

/* The functions in the table of operations.c. */

#include "target/operations.h"

/* op_ping.c */
bool alr_ping_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_ping_step(struct alr_request *request);

/* op_run.c */
bool alr_run_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_run_step(struct alr_request *request);
void alr_run_stop(struct alr_request *request);

/* op_system.c, for all operations of common/system.h */
bool alr_system_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_system_step(struct alr_request *request);
void alr_system_stop(struct alr_request *request);

#endif
