#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/known_targets.h"
#include "common/program.h"
#include "platform/terminal.h"

/* The address of a Target that answered always fits. */
enum { ANSWER_BYTES = ALR_MAX_ADDRESS_BYTES + 128 };

/* Tries a normal connection with the key of this Controller. Returns false after an error of the Broker,
 * which is already printed. */
static bool try_key(const char *target, struct alr_result *answer)
{
    if (!alr_client_open()) {
        alr_client_close();
        return false;
    }
    bool ended = false;
    struct alr_stream *stream = alr_client_request(ALR_OPERATION_PING, target, NULL, 0);
    const struct alr_result *result = NULL;
    while (stream != NULL && result == NULL) {
        const bool moved = !ended && alr_stream_end(stream);
        ended = ended || moved;
        if (!alr_client_turn(moved)) {
            (void)alr_client_report_lost(); /* The caller gives the exit code. */
            break;
        }
        result = alr_stream_result(stream);
    }
    if (result != NULL) {
        *answer = *result;
    }
    alr_client_close();
    return result != NULL;
}

/* The person types the password in a window that the agent cannot read. */
static int log_in(const char *target, bool different)
{
    int code = ALR_EXIT_ERROR;
    const char *const command[] = {"alr-broker", different ? "login-different" : "login-window", target, NULL};
    switch (alr_terminal_window(command, ALR_ASK_PASSWORD_MS, &code)) {
    case ALR_WINDOW_ENDED:
        return code == EXIT_SUCCESS ? EXIT_SUCCESS : ALR_EXIT_ERROR; /* The window printed the error. */
    case ALR_WINDOW_TIMEOUT:
        return alr_program_error("Nobody typed the Tools Password in the window in time.");
    default:
        return alr_program_error(different ? "A different PC has this address now, and no window can open here. If it is "
                                             "correct, the person must run this command in a terminal: "
                                             "alr-broker login-different <address>"
                                           : "No window can open here. The person must run this command in a terminal: "
                                             "alr-broker login <target>");
    }
}

int alr_command_connect(const struct alr_arguments *arguments)
{
    if (arguments->count != 1 || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const char *target = arguments->values[0];
    struct alr_result result;
    if (!try_key(target, &result)) {
        return ALR_EXIT_ERROR;
    }
    const bool known = result.status == ALR_STATUS_OK;
    if (!known) {
        /* A name means one Target. Only its address can select a different PC. */
        const bool different =
            result.status == ALR_STATUS_DIFFERENT_TARGET && !alr_name_valid(target, strlen(target));
        if (!different && result.status != ALR_STATUS_ACCESS_REFUSED &&
            result.status != ALR_STATUS_UNKNOWN_TARGET) {
            return alr_client_report(&result);
        }
        const int code = log_in(target, different);
        if (code != EXIT_SUCCESS) {
            return code;
        }
        if (!try_key(target, &result)) {
            return ALR_EXIT_ERROR;
        }
        if (result.status != ALR_STATUS_OK) {
            return alr_client_report(&result);
        }
    }
    char text[ANSWER_BYTES];
    /* A text that is too long is cut. */
    (void)snprintf(text, sizeof text, "This Controller %s access to %s.\n", known ? "already has" : "has", target);
    return alr_output_text(text);
}
