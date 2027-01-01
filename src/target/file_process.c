#include <stdlib.h>

#include "link/local.h"
#include "platform/account.h"
#include "platform/memory.h"
#include "target/files.h"
#include "target/requests.h"

int alr_file_process_run(void)
{
    static struct alr_local tool;
    struct alr_io *in = NULL;
    struct alr_io *out = NULL;
    struct alr_stream *streams = alr_start_memory(ALR_MAX_REQUESTS, sizeof *streams);
    if (!alr_account_limit() || streams == NULL || !alr_file_operations_open() || !alr_io_start_small() ||
        !alr_io_open_standard(&in, &out)) {
        return EXIT_FAILURE;
    }
    alr_requests_from_tool(alr_account_refuse_links()
                               ? NULL
                               : "This version of Windows cannot refuse the junctions of other programs, so operations on "
                                 "files of an administrator are not safe. Install the updates of Windows, or use alr run.");
    alr_local_open_two(&tool, in, out, false, streams, ALR_MAX_REQUESTS);
    alr_link_use_pool(&tool.link);
    /* The Target Tool closes the input when this process is not necessary any more. */
    while (!alr_local_failed(&tool)) {
        bool moved = alr_local_step(&tool);
        moved = alr_requests_accept(&tool.link) || moved;
        moved = alr_requests_step() || moved;
        alr_io_wait(moved ? 0 : ALR_LOOP_MS);
    }
    /* It deletes the files that are not complete. */
    alr_requests_drop(&tool.link);
    alr_local_close(&tool);
    alr_io_stop();
    return EXIT_SUCCESS;
}
