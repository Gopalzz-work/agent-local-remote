/* Takes the place of target/files.c: each operation on files runs here and not in another process. So the fuzz test
 * reaches the arguments and the data of each operation. fuzz_link tests the packets between the two processes. */

#include "target/files.h"
#include "target/server.h"

bool alr_files_open(void)
{
    return alr_file_operations_open();
}

bool alr_files_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    request->operation = alr_file_operation_find(request->operation->id);
    request->controller = alr_server_place(request->stream->link);
    return request->operation->start(request, arguments, size);
}

/* The operation that alr_files_start selected has its own functions for these two. */
bool alr_files_step(struct alr_request *request)
{
    (void)request;
    return false;
}

void alr_files_stop(struct alr_request *request)
{
    (void)request;
}

bool alr_files_turn(void)
{
    return false;
}

void alr_files_close(void)
{
}
