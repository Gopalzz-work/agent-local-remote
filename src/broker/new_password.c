#include "broker/new_password.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "access/password.h"
#include "cli/client.h"
#include "common/bytes.h"
#include "common/operations.h"
#include "common/program.h"
#include "platform/terminal.h"
#include "tls/tls.h"

enum { TRIES = 3, VERIFIER_BYTES = 4 + ALR_SALT_BYTES + (2 * ALR_SCRAM_KEY_BYTES) };

static const char no_broker[] = "The connection to the Broker was lost.";

/* Returns NULL, or the problem. */
static const char *ask(char password[ALR_PASSWORD_TEXT_BYTES])
{
    const char *problem = alr_password_ask_new(password);
    for (int i = 1; i < TRIES && problem != NULL && password[0] != '\0'; i++) {
        alr_terminal_tell(problem);
        alr_terminal_tell("\n");
        const char *next = alr_password_ask_new(password);
        if (next == NULL || password[0] != '\0') {
            problem = next;
        } /* The person stopped. The text of the last try stays. */
    }
    return problem;
}

static void write_arguments(const struct alr_verifier *verifier, uint8_t arguments[VERIFIER_BYTES])
{
    uint8_t *at = arguments + 4;
    alr_put_u32(arguments, verifier->iterations);
    alr_copy(at, verifier->salt, sizeof verifier->salt);
    at += sizeof verifier->salt;
    alr_copy(at, verifier->stored, sizeof verifier->stored);
    at += sizeof verifier->stored;
    alr_copy(at, verifier->server, sizeof verifier->server);
}

/* Sends the request through the Broker, which knows the Target. Returns NULL, or the problem. */
static const char *send(const char *target, const struct alr_verifier *verifier)
{
    static char text[ALR_MAX_RESULT_TEXT_BYTES + 1];
    uint8_t arguments[VERIFIER_BYTES];
    write_arguments(verifier, arguments);
    struct alr_stream *stream =
        alr_client_request(ALR_OPERATION_SET_PASSWORD, target, arguments, sizeof arguments);
    alr_tls_clear(arguments, sizeof arguments);
    const struct alr_result *result = NULL;
    while (stream != NULL && result == NULL) {
        if (!alr_client_turn(false)) {
            return no_broker;
        }
        result = alr_stream_result(stream);
    }
    if (result == NULL) {
        return no_broker;
    }
    if (result->status == ALR_STATUS_OK) {
        return NULL;
    }
    (void)snprintf(text, sizeof text, "%s", result->text); /* The two buffers have the same size. */
    return text[0] == '\0' ? "The request failed." : text;
}

static const char *change(const char *target)
{
    char password[ALR_PASSWORD_TEXT_BYTES] = "";
    struct alr_verifier verifier = {0};
    const char *problem = ask(password);
    if (problem == NULL && !alr_password_derive(password, &verifier)) {
        problem = "The password cannot be used.";
    }
    alr_tls_clear(password, sizeof password);
    if (problem == NULL) {
        /* alr_client_open prints its own error too. */
        problem = alr_client_open() ? send(target, &verifier) : "The Broker cannot be used.";
        alr_client_close();
    }
    alr_tls_clear(&verifier, sizeof verifier);
    return problem;
}

int alr_new_password_run(const char *target, bool window)
{
    assert(target != NULL);
    if (!alr_terminal_open()) {
        return alr_program_error("A person must run this command in a terminal.");
    }
    alr_terminal_tell("alr changes the Tools Password of the Target ");
    alr_terminal_tell(target);
    alr_terminal_tell(".\nThe AI agent cannot see what you type here. Controllers that have access keep it.\n\n");
    const char *problem = change(target);
    if (problem != NULL && window) {
        char enter[2];
        alr_terminal_tell(problem);
        /* The answer has no meaning. The person can read the text before the window closes. */
        (void)alr_terminal_ask("\nPress Enter to close this window.", enter, sizeof enter);
    }
    alr_terminal_close();
    return problem == NULL ? EXIT_SUCCESS : alr_program_error(problem);
}
