#ifndef ALR_TARGET_OPERATIONS_LIST_H
#define ALR_TARGET_OPERATIONS_LIST_H

/* The functions in the table of operations.c. */

#include "access/identity.h"
#include "platform/disk.h"
#include "target/operations.h"
#include "target/pattern.h"
#include "target/version.h"

/* The memory of an operation. alr_operations_open calls each of them at the start. False: there is no memory. */
bool alr_copy_open(void);
bool alr_edit_open(void);
bool alr_find_open(void);
bool alr_read_open(void);
bool alr_search_open(void);
bool alr_system_open(void);
bool alr_write_open(void);

/* op_ping.c */
bool alr_ping_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_ping_step(struct alr_request *request);

/* op_compression.c */
bool alr_compression_start(struct alr_request *request, const uint8_t *arguments, size_t size);

/* op_access.c */
bool alr_introduce_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_controllers_op_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_controllers_op_step(struct alr_request *request);
bool alr_remove_controller_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_set_password_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_leave_start(struct alr_request *request, const uint8_t *arguments, size_t size);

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
struct alr_job;
/* Sends the record of a Job: see common/job.h. False: there is no space now. */
bool alr_job_send_record(struct alr_request *request, const struct alr_job *job);

/* op_removed_jobs.c. For the operations that remove a Controller, after the removal of its key. It finishes the request
 * with <code>. */
void alr_removed_jobs_start(struct alr_request *request, const uint8_t controller[ALR_TLS_KEY_ID_BYTES], bool stop_jobs,
                            uint32_t code);
bool alr_removed_jobs_step(struct alr_request *request);
void alr_removed_jobs_stop(struct alr_request *request);

/* op_read.c */
bool alr_read_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_read_step(struct alr_request *request);
void alr_read_stop(struct alr_request *request);

/* op_copy.c */
bool alr_put_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_put_step(struct alr_request *request);
bool alr_get_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_get_step(struct alr_request *request);
void alr_copy_stop(struct alr_request *request);

/* op_edit.c */
bool alr_edit_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_edit_step(struct alr_request *request);
void alr_edit_stop(struct alr_request *request);

/* op_write.c */
bool alr_write_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_write_step(struct alr_request *request);
void alr_write_stop(struct alr_request *request);
/* For each operation that makes a new version of a file: puts it in place and finishes the request. The
 * text of the result is the version. After false, call it again in the next turn. <end> starts with 0. */
bool alr_replace_finish(struct alr_request *request, struct alr_disk_replace *replace, struct alr_version *version,
                        uint32_t code, uint64_t *end);

/* op_find.c */
bool alr_list_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_find_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_find_step(struct alr_request *request);
void alr_find_stop(struct alr_request *request);
/* Reads the size of a pattern (2 bytes) and the pattern, and moves <data> after it. After false, the request
 * can be finished with an error. */
bool alr_request_pattern(struct alr_request *request, const uint8_t **data, size_t *size, struct alr_pattern *pattern);

/* op_search.c */
bool alr_search_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_search_step(struct alr_request *request);
void alr_search_stop(struct alr_request *request);

/* op_delete.c */
bool alr_move_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_delete_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_delete_step(struct alr_request *request);
void alr_delete_stop(struct alr_request *request);

/* op_update.c */
bool alr_update_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_update_step(struct alr_request *request);
void alr_update_stop(struct alr_request *request);

/* op_read.c. For each operation that has a path: checks it and adds a null character. After false, the request is
 * finished with an error. */
bool alr_request_path(struct alr_request *request, const uint8_t *data, size_t size,
                      char path[ALR_MAX_FILE_PATH_BYTES]);

/* op_system.c, for all operations of common/system.h */
bool alr_system_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_system_step(struct alr_request *request);
void alr_system_stop(struct alr_request *request);

#endif
