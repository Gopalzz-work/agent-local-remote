#include <stdio.h>
#include <stdlib.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "common/program.h"

static int stop(void)
{
    struct alr_stream *stream = alr_client_request(ALR_OPERATION_STOP_BROKER, "", NULL, 0);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    /* A lost connection is not an error here. The check at the end shows if the Broker stopped. */
    while (alr_stream_result(stream) == NULL && alr_client_turn(false)) {
    }
    alr_client_close();
    return alr_client_wait_for_end() ? EXIT_SUCCESS : alr_program_error("The Broker did not stop.");
}

int alr_command_stop(const struct alr_arguments *arguments)
{
    if (arguments->count != 0) {
        return ALR_EXIT_USAGE;
    }
    bool running = false;
    int code = alr_client_open_existing(&running) ? EXIT_SUCCESS : ALR_EXIT_ERROR;
    if (code == EXIT_SUCCESS && running) {
        code = stop();
    } else {
        alr_client_close();
    }
    if (code != EXIT_SUCCESS) {
        return code;
    }
    const char *text = running ? "The Broker stopped.\n" : "The Broker did not run.\n";
    return printf("%s", text) > 0 && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}
