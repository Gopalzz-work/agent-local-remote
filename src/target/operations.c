#include "target/operations.h"

#include <assert.h>
#include <stdio.h>

#include "target/files.h"
#include "target/operations_list.h"
#include "target/visit.h"

/* In the process for the files. The value of <changes> is for the other table. GET changes data on the Controller. */
static const struct alr_operation file_operations[] = {
    {ALR_OPERATION_READ, false, alr_read_start, alr_read_step, alr_read_stop},
    {ALR_OPERATION_WRITE, true, alr_write_start, alr_write_step, alr_write_stop},
    {ALR_OPERATION_EDIT, true, alr_edit_start, alr_edit_step, alr_edit_stop},
    {ALR_OPERATION_LIST, false, alr_list_start, alr_find_step, alr_find_stop},
    {ALR_OPERATION_FIND, false, alr_find_start, alr_find_step, alr_find_stop},
    {ALR_OPERATION_SEARCH, false, alr_search_start, alr_search_step, alr_search_stop},
    {ALR_OPERATION_MOVE, true, alr_move_start, NULL, NULL}, /* It finishes at the start. */
    {ALR_OPERATION_DELETE, true, alr_delete_start, alr_delete_step, alr_delete_stop},
    {ALR_OPERATION_PUT, true, alr_put_start, alr_put_step, alr_copy_stop},
    {ALR_OPERATION_GET, true, alr_get_start, alr_get_step, alr_copy_stop},
};

/* INTRODUCE finishes at its start, and its result is not important. */
static const struct alr_operation operations[] = {
    {ALR_OPERATION_PING, false, alr_ping_start, alr_ping_step, NULL},
    {ALR_OPERATION_READ, false, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_WRITE, true, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_EDIT, true, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_LIST, false, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_FIND, false, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_SEARCH, false, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_MOVE, true, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_DELETE, true, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_PUT, true, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_GET, true, alr_files_start, alr_files_step, alr_files_stop},
    {ALR_OPERATION_COMPRESSION, true, alr_compression_start, NULL, NULL}, /* It finishes at the start. */
    {ALR_OPERATION_RUN, true, alr_run_start, alr_run_step, alr_run_stop},
    {ALR_OPERATION_JOB_START, true, alr_job_start_start, alr_job_start_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_LIST, false, alr_job_list_start, alr_job_list_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_READ, false, alr_job_read_start, alr_job_read_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_WAIT, false, alr_job_wait_start, alr_job_wait_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_SEND, true, alr_job_send_start, alr_job_send_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_STOP, true, alr_job_stop_start, alr_job_wait_step, alr_job_op_stop},
    {ALR_OPERATION_INTRODUCE, false, alr_introduce_start, NULL, NULL},
    {ALR_OPERATION_CONTROLLERS, false, alr_controllers_op_start, alr_controllers_op_step, NULL},
    {ALR_OPERATION_REMOVE_CONTROLLER, true, alr_remove_controller_start, alr_removed_jobs_step, alr_removed_jobs_stop},
    {ALR_OPERATION_SET_PASSWORD, true, alr_set_password_start, NULL, NULL},
    {ALR_OPERATION_LEAVE, true, alr_leave_start, alr_removed_jobs_step, alr_removed_jobs_stop},
    {ALR_OPERATION_SYSTEM_INFO, false, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_PROCESSES, false, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_STOP_PROCESS, true, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_SERVICES, false, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_SERVICE, true, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_UPDATE, false, alr_update_start, alr_update_step, alr_update_stop},
};

bool alr_operations_open(void)
{
    const bool files = alr_files_open();
    return alr_system_open() && files;
}

bool alr_file_operations_open(void)
{
    static bool (*const opens[])(void) = {alr_copy_open, alr_edit_open,   alr_find_open, alr_read_open,
                                          alr_search_open, alr_visit_open, alr_write_open};
    bool good = true;
    for (size_t i = 0; i < sizeof opens / sizeof opens[0]; i++) {
        good = opens[i]() && good;
    }
    return good;
}

static const struct alr_operation *find(const struct alr_operation *list, size_t count, uint16_t id)
{
    for (size_t i = 0; i < count; i++) {
        if (list[i].id == id) {
            return &list[i];
        }
    }
    return NULL;
}

const struct alr_operation *alr_operation_find(uint16_t id)
{
    return find(operations, sizeof operations / sizeof operations[0], id);
}

const struct alr_operation *alr_file_operation_find(uint16_t id)
{
    return find(file_operations, sizeof file_operations / sizeof file_operations[0], id);
}

void alr_request_finish(struct alr_request *request, enum alr_status status, uint32_t code, const char *text)
{
    assert(request != NULL && !request->finished && text != NULL);
    request->finished = true;
    request->result.status = (uint32_t)status;
    request->result.code = code;
    /* A text that is too long is cut. */
    (void)snprintf(request->result.text, sizeof request->result.text, "%s", text);
}
