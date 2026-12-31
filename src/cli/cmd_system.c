#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/bytes.h"
#include "common/program.h"
#include "common/system.h"

/* System data, processes and services. The Target sends the finished text: see common/system.h. A short
 * answer also gives values for the JSON object. A list does not, because its text is already a table. */

enum { DECIMAL = 10 };

struct request {
    uint16_t operation;
    const char *target;
    const uint8_t *data;
    size_t size;
};

/* The start of the answer. A short answer always fits. */
struct answer {
    size_t used;
    char text[ALR_BLOCK_BYTES];
};

static bool print_output(struct alr_stream *stream, struct answer *answer, bool *failed)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(stream, &chunk)) {
        return false;
    }
    const size_t space = sizeof answer->text - 1 - answer->used;
    const size_t kept = chunk.size < space ? chunk.size : space;
    alr_copy(answer->text + answer->used, chunk.data, kept);
    answer->used += kept;
    *failed = !alr_output_write(ALR_OUTPUT_STDOUT, chunk.data, chunk.size);
    alr_stream_consume(stream, chunk.size);
    return true;
}

/* Cuts <text> at the first <end>. Returns the text after it, or NULL if there is none. */
static char *cut(char *text, char end)
{
    char *at = strchr(text, end);
    if (at == NULL) {
        return NULL;
    }
    *at = '\0';
    return at + 1;
}

static void add_value(const char *name, const char *value)
{
    char *end = NULL;
    errno = 0;
    const unsigned long long number = strtoull(value, &end, DECIMAL);
    /* strtoull also accepts a sign and spaces. */
    if (value[0] >= '0' && value[0] <= '9' && *end == '\0' && errno == 0) {
        alr_output_data_number(name, number);
    } else {
        alr_output_data_text(name, value);
    }
}

/* Each line of the first table of info has a name and a value. */
static void add_facts(char *text)
{
    char *line = cut(text, '\n');
    for (size_t i = 0; i < ALR_MAX_OUTPUT_DATA && line != NULL && line[0] != '\n'; i++) {
        char *next = cut(line, '\n');
        const char *value = cut(line, '\t');
        if (value != NULL) {
            add_value(line, value);
        }
        line = next;
    }
}

/* The table of service has one line. */
static void add_row(char *text)
{
    char *name = text;
    char *value = cut(text, '\n');
    if (value == NULL) {
        return;
    }
    (void)cut(value, '\n'); /* It only removes the line end. */
    for (size_t i = 0; i < ALR_MAX_OUTPUT_DATA && name != NULL && value != NULL; i++) {
        char *next_name = cut(name, '\t');
        char *next_value = cut(value, '\t');
        add_value(name, value);
        name = next_name;
        value = next_value;
    }
}

static void add_data(const struct request *request, struct answer *answer)
{
    answer->text[answer->used] = '\0';
    if (request->operation == ALR_OPERATION_SYSTEM_INFO) {
        add_facts(answer->text);
    } else if (request->operation == ALR_OPERATION_SERVICE) {
        add_row(answer->text);
    } else if (request->operation == ALR_OPERATION_STOP_PROCESS) {
        alr_output_data_number("process", alr_get_u32(request->data));
    }
}

static int print_answer(const struct request *request)
{
    static struct answer answer; /* The names of the JSON values stay here. */
    bool failed = false;
    struct alr_stream *stream =
        alr_client_request(request->operation, request->target, request->data, request->size);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        const bool moved = print_output(stream, &answer, &failed);
        if (failed) {
            return alr_program_error("The output cannot be written.");
        }
        if (!alr_client_turn(moved)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    if (result->status != ALR_STATUS_OK) {
        return alr_client_report(result);
    }
    add_data(request, &answer);
    return EXIT_SUCCESS;
}

static int send_request(uint16_t operation, const char *target, const uint8_t *data, size_t size)
{
    const struct request request = {.operation = operation, .target = target, .data = data, .size = size};
    if (target[0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const int code = alr_client_open() ? print_answer(&request) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}

static int request_list(uint16_t operation, const struct alr_arguments *arguments)
{
    return arguments->count == 1 ? send_request(operation, arguments->values[0], NULL, 0) : ALR_EXIT_USAGE;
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
    return send_request(ALR_OPERATION_STOP_PROCESS, arguments->values[0], data, sizeof data);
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
    return send_request(ALR_OPERATION_SERVICE, arguments->values[0], data, length + 1);
}
