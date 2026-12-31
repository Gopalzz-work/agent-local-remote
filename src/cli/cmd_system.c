#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "cli/table.h"
#include "common/bytes.h"
#include "common/program.h"
#include "common/safe_text.h"
#include "common/system.h"

/* System data, processes and services. The Target sends the finished text: see common/system.h. Its
 * values also go into the JSON object. */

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

/* The names of the values for the JSON object. A Target cannot add another name. */
static const char *const fact_names[] = {"host", "system", "version", "architecture", "processor", "processors",
                                         "memory_bytes", "memory_free_bytes", "uptime_seconds", NULL};
static const char *const service_names[] = {"name", "state", "start", "process", "title", NULL};

static const struct alr_table_column process_columns[] = {{"id", true},          {"parent", true},
                                                          {"user", false},       {"memory_bytes", true},
                                                          {"cpu_seconds", true}, {"name", false},
                                                          {"command", false},    {NULL, false}};
static const struct alr_table_column service_columns[] = {{"name", false},   {"state", false}, {"start", false},
                                                          {"process", true}, {"title", false}, {NULL, false}};

/* The answer is a list, and not a short text. */
static bool lists;

/* The part of the answer that is printed next. A character can come in two parts. */
static struct {
    size_t used;
    uint8_t data[ALR_BLOCK_BYTES];
} part;

/* Prints the part, and keeps its text for the JSON object. */
static bool print_part(struct answer *answer, bool last)
{
    const size_t kept = last ? 0 : alr_unfinished_bytes(part.data, part.used);
    const size_t ready = part.used - kept;
    uint8_t rest[sizeof(uint32_t)];
    alr_copy(rest, part.data + ready, kept);
    const size_t size = alr_safe_bytes(part.data, ready, ALR_SAFE_TABLE);
    const size_t space = sizeof answer->text - 1 - answer->used;
    alr_copy(answer->text + answer->used, part.data, size < space ? size : space);
    answer->used += size < space ? size : space;
    if (lists) {
        alr_table_add(part.data, size);
    }
    const bool printed = size == 0 || alr_output_write(ALR_OUTPUT_STDOUT, part.data, size);
    alr_copy(part.data, rest, kept);
    part.used = kept;
    return printed;
}

static bool print_output(struct alr_stream *stream, struct answer *answer, bool *failed)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(stream, &chunk)) {
        return false;
    }
    const size_t space = sizeof part.data - part.used;
    const size_t size = chunk.size < space ? chunk.size : space;
    alr_copy(part.data + part.used, chunk.data, size);
    part.used += size;
    *failed = !print_part(answer, false);
    alr_stream_consume(stream, size);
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

/* Two equal names in an object are not correct JSON for each program, so <used> has one bit for each name. */
static void add_value(const char *const *names, uint32_t *used, const char *received, const char *value)
{
    size_t i = 0;
    while (names[i] != NULL && strcmp(names[i], received) != 0) {
        i++;
    }
    const char *name = names[i];
    if (name == NULL || ((*used >> i) & 1U) != 0) {
        return;
    }
    *used |= UINT32_C(1) << i;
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
    uint32_t used = 0;
    char *line = cut(text, '\n');
    for (size_t i = 0; i < ALR_MAX_OUTPUT_DATA && line != NULL && line[0] != '\n'; i++) {
        char *next = cut(line, '\n');
        const char *value = cut(line, '\t');
        if (value != NULL) {
            add_value(fact_names, &used, line, value);
        }
        line = next;
    }
}

/* The table of service has one line. */
static void add_row(char *text)
{
    uint32_t used = 0;
    char *name = text;
    char *value = cut(text, '\n');
    if (value == NULL) {
        return;
    }
    (void)cut(value, '\n'); /* It only removes the line end. */
    for (size_t i = 0; i < ALR_MAX_OUTPUT_DATA && name != NULL && value != NULL; i++) {
        char *next_name = cut(name, '\t');
        char *next_value = cut(value, '\t');
        add_value(service_names, &used, name, value);
        name = next_name;
        value = next_value;
    }
}

static void add_data(const struct request *request, struct answer *answer)
{
    answer->text[answer->used] = '\0';
    if (lists) {
        alr_table_finish();
    } else if (request->operation == ALR_OPERATION_SYSTEM_INFO) {
        add_facts(answer->text);
    } else if (request->operation == ALR_OPERATION_SERVICE) {
        add_row(answer->text);
    } else if (request->operation == ALR_OPERATION_STOP_PROCESS) {
        alr_output_data_number("process", alr_get_u32(request->data));
    }
}

static int print_answer(const struct request *request)
{
    static struct answer answer;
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
    if (!print_part(&answer, true)) {
        return alr_program_error("The output cannot be written.");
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

static int request_text(uint16_t operation, const struct alr_arguments *arguments)
{
    return arguments->count == 1 ? send_request(operation, arguments->values[0], NULL, 0) : ALR_EXIT_USAGE;
}

static int request_list(uint16_t operation, const struct alr_arguments *arguments, const char *name,
                        const struct alr_table_column *columns)
{
    lists = true;
    alr_table_start(name, columns);
    return request_text(operation, arguments);
}

int alr_command_info(const struct alr_arguments *arguments)
{
    return request_text(ALR_OPERATION_SYSTEM_INFO, arguments);
}

int alr_command_ps(const struct alr_arguments *arguments)
{
    return request_list(ALR_OPERATION_PROCESSES, arguments, "processes", process_columns);
}

int alr_command_services(const struct alr_arguments *arguments)
{
    return request_list(ALR_OPERATION_SERVICES, arguments, "services", service_columns);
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
