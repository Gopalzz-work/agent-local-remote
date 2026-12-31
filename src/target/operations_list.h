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

/* op_job.c. All of these operations have the same stop function. */
bool alr_job_start_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_job_start_step(struct alr_request *request);
bool alr_job_list_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_job_list_step(struct alr_request *request);
bool alr_job_read_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_job_read_step(struct alr_request *request);
bool alr_job_wait_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_job_wait_step(struct alr_request *request);
bool alr_job_send_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_job_send_step(struct alr_request *request);
bool alr_job_stop_start(struct alr_request *request, const uint8_t *arguments, size_t size);
void alr_job_op_stop(struct alr_request *request);

#endif
