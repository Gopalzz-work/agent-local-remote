#include "cli/broker_check.h"

#include <stdio.h>
#include <stdlib.h>

#include "cli/client.h"
#include "common/program.h"

static bool print_line(const char *text)
{
    return printf("%s\n", text) > 0 && fflush(stdout) == 0;
}

/* False if the library does not need the second step. */
static bool read_line(void)
{
    int character = getchar();
    while (character != EOF && character != '\n') {
        character = getchar();
    }
    return character == '\n';
}

/* The Broker refuses this operation, but only a program that lives can refuse it. */
static bool broker_lives(void)
{
    struct alr_stream *stream = alr_client_request(ALR_OPERATION_PING, "", NULL, 0);
    if (stream == NULL) {
        return false;
    }
    while (alr_stream_result(stream) == NULL) {
        if (!alr_client_turn(false)) {
            return false;
        }
    }
    return true;
}

int alr_broker_check(void)
{
    char endpoint[ALR_MAX_PATH_BYTES];
    const bool same = alr_client_try(endpoint) && print_line(endpoint) && read_line() && broker_lives() &&
                      print_line("same");
    alr_client_close();
    return same ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}
