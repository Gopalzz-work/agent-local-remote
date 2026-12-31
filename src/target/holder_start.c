#include "target/holder_start.h"

#include <assert.h>
#include <string.h>

#include "platform/process.h"

bool alr_holder_start(struct alr_holder_start *start, const char *folder)
{
    const char *const arguments[] = {"hold", folder, NULL};
    start->size = 0;
    start->report = alr_process_detach(arguments);
    return start->report != NULL;
}

bool alr_holder_start_step(struct alr_holder_start *start, struct alr_io **io, const char **error)
{
    size_t done = 0;
    assert(start->report != NULL);
    const size_t space = sizeof start->endpoint - start->size;
    const enum alr_io_status status =
        space == 0 ? ALR_IO_CLOSED
                   : alr_io_read(start->report, (uint8_t *)start->endpoint + start->size, space, &done);
    if (status == ALR_IO_WAIT) {
        return false;
    }
    if (status == ALR_IO_CLOSED) {
        alr_holder_start_stop(start);
        *error = "The Target cannot start a process for the command.";
        return true;
    }
    start->size += done;
    char *end = memchr(start->endpoint, '\n', start->size);
    if (end == NULL) {
        return true;
    }
    *end = '\0';
    /* First the connection: the holder ends if nobody reads its report and there is no connection. */
    *io = alr_io_connect_local(start->endpoint);
    alr_holder_start_stop(start);
    if (*io == NULL) {
        *error = "The Target cannot connect to the process of the command.";
    }
    return true;
}

void alr_holder_start_stop(struct alr_holder_start *start)
{
    if (start->report != NULL) {
        alr_io_close(start->report);
        start->report = NULL;
    }
}
