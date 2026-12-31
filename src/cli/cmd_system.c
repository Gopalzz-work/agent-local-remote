#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "common/bytes.h"
#include "common/program.h"
#include "common/system.h"

/* System data, processes and services. The Target sends the finished text: see common/system.h. */

static bool print_output(struct alr_stream *stream, bool *failed)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(stream, &chunk)) {
        return false;
    }
    *failed = fwrite(chunk.data, 1, chunk.size, stdout) != chunk.size;
    alr_stream_consume(stream, chunk.size);
    return true;
}

static int print_answer(uint16_t operation, const char *target, const uint8_t *data, size_t size)
{
    bool failed = false;
    struct alr_stream *stream = alr_client_request(operation, target, data, size);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        const bool moved = print_output(stream, &failed);
        if (failed) {
            return alr_program_error("The output cannot be written.");
        }
        if (!alr_client_turn(moved)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    if (fflush(stdout) != 0) {
        return alr_program_error("The output cannot be written.");
    }
    return result->status == ALR_STATUS_OK ? EXIT_SUCCESS : alr_client_report(result);
}

static int request(uint16_t operation, const char *target, const uint8_t *data, size_t size)
{
    if (target[0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const int code = alr_client_open() ? print_answer(operation, target, data, size) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}

static int request_list(uint16_t operation, const struct alr_arguments *arguments)
{
    return arguments->count == 1 ? request(operation, arguments->values[0], NULL, 0) : ALR_EXIT_USAGE;
}

int alr_command_info(const struct alr_arguments *arguments)
{
    return request_list(ALR_OPERATION_SYSTEM_INFO, arguments);
}

int alr_command_ps(const struct alr_arguments *arguments)
{
    return request_list(ALR_OPERATION_PROCESSES, arguments);
}

int alr_command_services(const struct alr_arguments *arguments)
{
    return request_list(ALR_OPERATION_SERVICES, arguments);
}

int alr_command_kill(const struct alr_arguments *arguments)
{
    uint32_t id = 0;
    uint8_t data[sizeof id];
    if (arguments->count != 2 || !alr_parse_number(arguments->values[1], 1, ALR_MAX_PROCESS_ID, &id)) {
        return ALR_EXIT_USAGE;
    }
    alr_put_u32(data, id);
    return request(ALR_OPERATION_STOP_PROCESS, arguments->values[0], data, sizeof data);
}

static uint8_t read_action(const char *word)
{
    if (strcmp(word, "start") == 0) {
        return ALR_SERVICE_START;
    }
    if (strcmp(word, "stop") == 0) {
        return ALR_SERVICE_STOP;
    }
    return strcmp(word, "restart") == 0 ? ALR_SERVICE_RESTART : 0;
}

int alr_command_service(const struct alr_arguments *arguments)
{
    uint8_t data[ALR_MAX_SERVICE_NAME_BYTES];
    const size_t length = arguments->count == 3 ? strlen(arguments->values[2]) : 0;
    if (length == 0 || length >= sizeof data || read_action(arguments->values[1]) == 0) {
        return ALR_EXIT_USAGE;
    }
    data[0] = read_action(arguments->values[1]);
    alr_copy(data + 1, arguments->values[2], length);
    return request(ALR_OPERATION_SERVICE, arguments->values[0], data, length + 1);
}
