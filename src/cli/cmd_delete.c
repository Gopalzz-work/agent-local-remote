#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/bytes.h"
#include "common/found.h"
#include "common/program.h"

/* alr delete and alr move. */

enum { ANSWER_BYTES = 64, MOVE_HEADER_BYTES = 3 };

/* Waits for the result. NULL after an error that was reported. */
static const struct alr_result *ask(uint16_t operation, const char *target, const uint8_t *arguments, size_t size)
{
    if (!alr_client_open()) {
        return NULL;
    }
    struct alr_stream *stream = alr_client_request(operation, target, arguments, size);
    if (stream == NULL) {
        return NULL;
    }
    const struct alr_result *result = alr_client_wait(stream);
    if (result == NULL) {
        (void)alr_client_report_lost(); /* The caller returns the same code. */
        return NULL;
    }
    if (result->status != ALR_STATUS_OK) {
        (void)alr_client_report(result); /* The caller returns the same code. */
        return NULL;
    }
    return result;
}

/* After <count> arguments, <option> and --root can follow. Returns false if the arguments are wrong. */
static bool read_flag(const struct alr_arguments *arguments, int count, const char *option, uint8_t value, uint8_t *flags)
{
    *flags = 0;
    for (int i = count; i < arguments->count; i++) {
        if (strcmp(arguments->values[i], option) == 0) {
            *flags = value;
        } else if (!alr_client_root_option(arguments->values[i])) {
            return false;
        }
    }
    return arguments->count >= count && arguments->values[0][0] != '\0';
}

int alr_command_delete(const struct alr_arguments *arguments)
{
    uint8_t request[1 + ALR_MAX_FILE_PATH_BYTES];
    char text[ANSWER_BYTES];
    if (!read_flag(arguments, 2, "--folder", ALR_DELETE_FOLDER, request)) {
        return ALR_EXIT_USAGE;
    }
    const char *path = arguments->values[1];
    const size_t length = strlen(path);
    if (length >= ALR_MAX_FILE_PATH_BYTES) {
        return alr_program_error("The path is too long.");
    }
    alr_copy(request + 1, path, length);
    const struct alr_result *result = ask(ALR_OPERATION_DELETE, arguments->values[0], request, 1 + length);
    int code = ALR_EXIT_ERROR;
    if (result != NULL) {
        alr_output_data_number("count", result->code);
        /* A text that is too long is cut. */
        (void)snprintf(text, sizeof text, "deleted %" PRIu32 "\n", result->code);
        code = alr_output_text(text);
    }
    alr_client_close();
    return code;
}

int alr_command_move(const struct alr_arguments *arguments)
{
    uint8_t request[MOVE_HEADER_BYTES + 2 * ALR_MAX_FILE_PATH_BYTES];
    if (!read_flag(arguments, 3, "--replace", ALR_MOVE_REPLACE, request)) {
        return ALR_EXIT_USAGE;
    }
    const size_t from = strlen(arguments->values[1]);
    const size_t to = strlen(arguments->values[2]);
    if (from >= ALR_MAX_FILE_PATH_BYTES || to >= ALR_MAX_FILE_PATH_BYTES) {
        return alr_program_error("The path is too long.");
    }
    alr_put_u16(request + 1, (uint16_t)from);
    alr_copy(request + MOVE_HEADER_BYTES, arguments->values[1], from);
    alr_copy(request + MOVE_HEADER_BYTES + from, arguments->values[2], to);
    const struct alr_result *result =
        ask(ALR_OPERATION_MOVE, arguments->values[0], request, MOVE_HEADER_BYTES + from + to);
    const int code = result == NULL ? ALR_EXIT_ERROR : alr_output_text("moved\n");
    alr_client_close();
    return code;
}
