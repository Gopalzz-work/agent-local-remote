#include "target/operations.h"

#include <assert.h>
#include <stdio.h>

#include "target/operations_list.h"
#include "target/visit.h"

static const struct alr_operation operations[] = {
    {ALR_OPERATION_PING, alr_ping_start, alr_ping_step, NULL},
    {ALR_OPERATION_READ, alr_read_start, alr_read_step, alr_read_stop},
    {ALR_OPERATION_WRITE, alr_write_start, alr_write_step, alr_write_stop},
    {ALR_OPERATION_EDIT, alr_edit_start, alr_edit_step, alr_edit_stop},
    {ALR_OPERATION_LIST, alr_list_start, alr_find_step, alr_find_stop},
    {ALR_OPERATION_FIND, alr_find_start, alr_find_step, alr_find_stop},
    {ALR_OPERATION_SEARCH, alr_search_start, alr_search_step, alr_search_stop},
    {ALR_OPERATION_MOVE, alr_move_start, NULL, NULL}, /* It finishes at the start. */
    {ALR_OPERATION_DELETE, alr_delete_start, alr_delete_step, alr_delete_stop},
    {ALR_OPERATION_PUT, alr_put_start, alr_put_step, alr_copy_stop},
    {ALR_OPERATION_GET, alr_get_start, alr_get_step, alr_copy_stop},
    {ALR_OPERATION_COMPRESSION, alr_compression_start, NULL, NULL}, /* It finishes at the start. */
    {ALR_OPERATION_RUN, alr_run_start, alr_run_step, alr_run_stop},
    {ALR_OPERATION_JOB_START, alr_job_start_start, alr_job_start_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_LIST, alr_job_list_start, alr_job_list_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_READ, alr_job_read_start, alr_job_read_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_WAIT, alr_job_wait_start, alr_job_wait_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_SEND, alr_job_send_start, alr_job_send_step, alr_job_op_stop},
    {ALR_OPERATION_JOB_STOP, alr_job_stop_start, alr_job_wait_step, alr_job_op_stop},
    {ALR_OPERATION_INTRODUCE, alr_introduce_start, NULL, NULL},
    {ALR_OPERATION_CONTROLLERS, alr_controllers_op_start, alr_controllers_op_step, NULL},
    {ALR_OPERATION_REMOVE_CONTROLLER, alr_remove_controller_start, NULL, NULL},
    {ALR_OPERATION_SET_PASSWORD, alr_set_password_start, NULL, NULL},
    {ALR_OPERATION_LEAVE, alr_leave_start, NULL, NULL},
    {ALR_OPERATION_SYSTEM_INFO, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_PROCESSES, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_STOP_PROCESS, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_SERVICES, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_SERVICE, alr_system_start, alr_system_step, alr_system_stop},
    {ALR_OPERATION_UPDATE, alr_update_start, alr_update_step, alr_update_stop},
};

bool alr_operations_open(void)
{
    static bool (*const opens[])(void) = {alr_copy_open,   alr_edit_open,  alr_find_open, alr_read_open,
                                          alr_search_open, alr_system_open, alr_visit_open,
                                          alr_write_open};
    bool good = true;
    for (size_t i = 0; i < sizeof opens / sizeof opens[0]; i++) {
        good = opens[i]() && good;
    }
    return good;
}

const struct alr_operation *alr_operation_find(uint16_t id)
{
    for (size_t i = 0; i < sizeof operations / sizeof operations[0]; i++) {
        if (operations[i].id == id) {
            return &operations[i];
        }
    }
    return NULL;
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
