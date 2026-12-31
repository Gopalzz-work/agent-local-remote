#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/remote.h"
#include "common/bytes.h"
#include "common/fields.h"
#include "common/job.h"
#include "common/program.h"
#include "common/run.h"
#include "platform/io.h"

static const char usage[] =
    "alr job start <target> [<options>] <command>\n"
    "       alr job start <target> [<options>] --exec <program> [<argument>...]\n"
    "       alr job list <target>\n"
    "       alr job read <target> <job> [--from <position>] [--follow]\n"
    "       alr job wait <target> <job> [--limit <seconds>]\n"
    "       alr job send <target> <job> [<line>] [--stdin] [--end]\n"
    "       alr job stop <target> <job>\n"
    "\n"
    "A Job is a command that continues when the connection stops. \"start\" has the options of\n"
    "\"alr run\", but not --stdin, and prints the number of the Job.\n"
    "\n"
    "  read    prints the saved output. The last line on stderr has the state and the position for\n"
    "          the next --from. With --follow, it waits for more output until the Job ends\n"
    "  wait    waits for the end. It is an error if the Job still runs after --limit\n"
    "  send    sends one line, or the standard input of alr with --stdin. --end closes the input\n"
    "          of the Job after that. A Job that reads its input waits until then\n"
    "  stop    stops the Job and its child processes\n"
    "\n"
    "The exit code of \"wait\" and of \"read --follow\" is the exit code of the Job, with the same rules\n"
    "as \"alr run\". The other ones return 0. 255 is an error of alr.";

enum { ARGUMENT_BYTES = 13, FLAGS_AT = 4, SECOND_AT = 4, POSITION_AT = 5, MS_IN_SECOND = 1000, MAX_LIMIT_SECONDS = 4000000 };
enum { MEGABYTE = 1048576, GAP_BYTES = 8, FIRST_OPTION = 2 };

struct record {
    bool known;
    uint64_t number;
    uint64_t state;
    uint32_t code;
    uint64_t seconds;
    uint64_t position;
    bool own;
    bool output_failed;
    char command[ALR_MAX_JOB_COMMAND_BYTES + 1];
    char controller[ALR_MAX_ADDRESS_BYTES];
    uint8_t controller_id[4]; /* The first bytes. They are sufficient to see a difference. */
};

/* One request, and what this program does with the data in both directions. */
struct exchange {
    struct alr_stream *stream;
    bool list;
    struct record record; /* The last one. */
    struct alr_remote_output output;
    size_t records;
    /* The input for the Job. */
    struct alr_io *input;
    size_t input_size;
    bool input_ended;
    uint8_t input_data[ALR_BLOCK_BYTES];
};

static struct exchange exchange;

/* The records. */

static void read_field(struct record *record, const struct alr_field *field)
{
    const uint64_t number = alr_field_number(field);
    switch (field->tag) {
    case ALR_JOB_NUMBER:
        record->number = number;
        break;
    case ALR_JOB_STATE:
        record->state = number;
        break;
    case ALR_JOB_CODE:
        record->code = (uint32_t)number;
        break;
    case ALR_JOB_SECONDS:
        record->seconds = number;
        break;
    case ALR_JOB_POSITION:
        record->position = number;
        break;
    case ALR_JOB_OWN:
        record->own = number != 0;
        break;
    case ALR_JOB_OUTPUT_FAILED:
        record->output_failed = number != 0;
        break;
    case ALR_JOB_COMMAND:
        alr_field_text(field, record->command, sizeof record->command);
        break;
    case ALR_JOB_CONTROLLER_NAME:
        alr_field_text(field, record->controller, sizeof record->controller);
        break;
    case ALR_JOB_CONTROLLER_ID:
        alr_copy(record->controller_id, field->value,
                 field->size < sizeof record->controller_id ? 0 : sizeof record->controller_id);
        break;
    default:
        break; /* A newer Target Tool can send more. */
    }
}

static void read_record(const struct alr_chunk *chunk)
{
    struct alr_field field;
    size_t at = 0;
    exchange.record = (struct record){.known = true};
    while (alr_fields_next(chunk->data, chunk->size, &at, &field)) {
        read_field(&exchange.record, &field);
    }
}

/* Each Job has one line, and a text from another PC cannot control this terminal. */
static void clean(char *text)
{
    for (size_t i = 0; text[i] != '\0'; i++) {
        const unsigned char character = (unsigned char)text[i];
        if (character < ' ' || character == 0x7F) {
            text[i] = ' ';
        }
    }
}

static void describe(const struct record *record, char *text, size_t size)
{
    int length = 0;
    switch (record->state) {
    case ALR_JOB_RUNS:
        length = snprintf(text, size, "runs");
        break;
    case ALR_JOB_ENDED:
        length = snprintf(text, size, "ended with exit code %" PRIu32, record->code);
        break;
    case ALR_JOB_STOPPED:
        length = snprintf(text, size, "was stopped");
        break;
    default:
        length = snprintf(text, size, "is lost");
        break;
    }
    if (length < 0) {
        text[0] = '\0';
    }
}

static bool print_line(void)
{
    struct record *record = &exchange.record;
    char state[ALR_MAX_ADDRESS_BYTES];
    describe(record, state, sizeof state);
    clean(record->command);
    clean(record->controller);
    if (printf("%" PRIu64 "  %s  ", record->number, state) < 0 ||
        (record->state != ALR_JOB_LOST && printf("%" PRIu64 " s  ", record->seconds) < 0)) {
        return false;
    }
    const int printed = record->own ? printf("this Controller")
                                    : printf("%s (%08" PRIx32 ")", record->controller,
                                             alr_get_u32(record->controller_id));
    return printed > 0 && printf("  %s\n", record->command) > 0;
}

/* The transfer. */

static void receive_chunk(const struct alr_chunk *chunk)
{
    if (chunk->channel == ALR_JOB_RECORD) {
        read_record(chunk);
        exchange.records++;
        exchange.output.failed = exchange.output.failed || (exchange.list && !print_line());
    } else if (chunk->channel == ALR_JOB_GAP) {
        const uint64_t missing = chunk->size == GAP_BYTES ? alr_get_u64(chunk->data) : 0;
        alr_remote_start_line(&exchange.output);
        (void)fprintf(stderr, "note: About %" PRIu64 " MB of the output are missing here.\n",
                      (missing + MEGABYTE - 1) / MEGABYTE); /* A closed stderr changes nothing. */
    } else {
        alr_remote_print(&exchange.output, chunk);
    }
}

static bool receive(void)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(exchange.stream, &chunk)) {
        return false;
    }
    receive_chunk(&chunk);
    alr_stream_consume(exchange.stream, chunk.size);
    return true;
}

static bool send_input(void)
{
    if (exchange.input_size == 0 && exchange.input != NULL &&
        alr_io_read(exchange.input, exchange.input_data, sizeof exchange.input_data, &exchange.input_size) ==
            ALR_IO_CLOSED) {
        alr_io_close(exchange.input);
        exchange.input = NULL;
    }
    if (exchange.input_size > 0) {
        const size_t sent = alr_stream_send(exchange.stream, 0, exchange.input_data, exchange.input_size);
        exchange.input_size = sent > 0 ? 0 : exchange.input_size;
        return sent > 0;
    }
    if (exchange.input == NULL && !exchange.input_ended) {
        exchange.input_ended = alr_stream_end(exchange.stream);
        return exchange.input_ended;
    }
    return false;
}

/* The commands check their arguments first, so that a wrong one never starts the Broker. */
static bool connect_broker(void)
{
    static bool connected;
    connected = connected || alr_client_open();
    return connected;
}

/* NULL: an error was printed. */
static const struct alr_result *request(uint16_t operation, const char *target, const uint8_t *arguments,
                                        size_t size)
{
    if (!connect_broker()) {
        return NULL;
    }
    exchange.stream = alr_client_request(operation, target, arguments, size);
    if (exchange.stream == NULL) {
        return NULL;
    }
    const struct alr_result *result = alr_stream_result(exchange.stream);
    while (result == NULL) {
        const bool sent = send_input();
        const bool received = receive();
        if (exchange.output.failed) {
            (void)alr_program_error("The output cannot be written."); /* The caller gives the exit code. */
            return NULL;
        }
        if (!alr_client_turn(sent || received)) {
            alr_remote_start_line(&exchange.output);
            (void)alr_client_report_lost(); /* The caller gives the exit code. */
            return NULL;
        }
        result = alr_stream_result(exchange.stream);
    }
    if (result->status != ALR_STATUS_OK) {
        alr_remote_start_line(&exchange.output);
        (void)alr_client_report(result); /* The caller gives the exit code. */
        return NULL;
    }
    return result;
}

/* After WAIT and READ --follow. */
static int exit_code_of_job(void)
{
    const struct record *record = &exchange.record;
    alr_remote_start_line(&exchange.output);
    if (record->state == ALR_JOB_LOST) {
        return alr_program_error("The Job did not end normally, so it has no exit code. "
                                 "The Target was possibly restarted.");
    }
    if (record->state == ALR_JOB_STOPPED) {
        (void)fprintf(stderr, "note: Job %" PRIu64 " was stopped.\n", record->number);
    }
    return alr_remote_exit_code(&exchange.output, record->code);
}

static void warn_output(void)
{
    if (exchange.record.output_failed) {
        alr_remote_start_line(&exchange.output);
        (void)fprintf(stderr, "note: The Target could not save all output. Its disk is possibly full.\n");
    }
}

/* The commands. Each one gets the target, the number of the Job (not for start and list), and options. */

static int start_job(const struct alr_arguments *arguments)
{
    static struct alr_remote_fields fields;
    static uint8_t content[1 + ALR_MAX_ADDRESS_BYTES + ALR_BLOCK_BYTES];
    char name[ALR_MAX_ADDRESS_BYTES];
    if (!alr_remote_command(arguments, 1, &fields, NULL)) {
        return alr_program_usage(usage);
    }
    if (!alr_platform_computer_name(name, sizeof name)) {
        name[0] = '\0'; /* The list then shows only the ID of the key. */
    }
    const size_t length = strlen(name);
    if (fields.full) {
        return alr_program_error("The command is too long. Send a long script to a shell with \"job send\".");
    }
    content[0] = (uint8_t)length;
    alr_copy(content + 1, name, length);
    alr_copy(content + 1 + length, fields.data, fields.used);
    const struct alr_result *result =
        request(ALR_OPERATION_JOB_START, arguments->values[0], content, 1 + length + fields.used);
    if (result == NULL) {
        return ALR_EXIT_ERROR;
    }
    return printf("%" PRIu32 "\n", result->code) > 0 && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}

static int list_jobs(const struct alr_arguments *arguments)
{
    if (arguments->count != 1) {
        return alr_program_usage(usage);
    }
    exchange.list = true;
    if (request(ALR_OPERATION_JOB_LIST, arguments->values[0], NULL, 0) == NULL) {
        return ALR_EXIT_ERROR;
    }
    if (exchange.records == 0) {
        (void)fprintf(stderr, "note: The Target has no Jobs.\n"); /* A closed stderr changes nothing. */
    }
    return fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}

static bool parse_position(const char *text, uint64_t *position)
{
    char *end = NULL;
    if (text[0] < '0' || text[0] > '9') {
        return false;
    }
    errno = 0;
    const unsigned long long value = strtoull(text, &end, 10);
    *position = value;
    return errno == 0 && *end == '\0';
}

static int read_job(const struct alr_arguments *arguments, uint8_t *content)
{
    uint64_t position = 0;
    bool follow = false;
    for (int i = FIRST_OPTION; i < arguments->count; i++) {
        const char *name = arguments->values[i];
        if (strcmp(name, "--follow") == 0) {
            follow = true;
        } else if (strcmp(name, "--from") == 0 && i + 1 < arguments->count &&
                   parse_position(arguments->values[i + 1], &position)) {
            i++;
        } else {
            return alr_program_usage(usage);
        }
    }
    content[FLAGS_AT] = follow ? ALR_JOB_READ_FOLLOW : 0;
    alr_put_u64(content + POSITION_AT, position);
    if (request(ALR_OPERATION_JOB_READ, arguments->values[0], content, ARGUMENT_BYTES) == NULL) {
        return ALR_EXIT_ERROR;
    }
    warn_output();
    if (follow) {
        return exit_code_of_job();
    }
    char state[ALR_MAX_ADDRESS_BYTES];
    describe(&exchange.record, state, sizeof state);
    alr_remote_start_line(&exchange.output);
    (void)fprintf(stderr, "note: Job %" PRIu64 " %s. The next position is %" PRIu64 ".\n",
                  exchange.record.number, state, exchange.record.position);
    return EXIT_SUCCESS;
}

static int wait_for_job(const struct alr_arguments *arguments, uint8_t *content)
{
    uint32_t seconds = 0;
    const bool with_limit = arguments->count == FIRST_OPTION + 2 &&
                            strcmp(arguments->values[FIRST_OPTION], "--limit") == 0 &&
                            alr_parse_number(arguments->values[FIRST_OPTION + 1], 1, MAX_LIMIT_SECONDS, &seconds);
    if (arguments->count != FIRST_OPTION && !with_limit) {
        return alr_program_usage(usage);
    }
    alr_put_u32(content + SECOND_AT, seconds * MS_IN_SECOND);
    if (request(ALR_OPERATION_JOB_WAIT, arguments->values[0], content, SECOND_AT + sizeof seconds) == NULL) {
        return ALR_EXIT_ERROR;
    }
    return exit_code_of_job();
}

static int send_to_job(const struct alr_arguments *arguments, uint8_t *content)
{
    const char *line = NULL;
    bool input = false;
    bool end = false;
    for (int i = FIRST_OPTION; i < arguments->count; i++) {
        const char *value = arguments->values[i];
        if (strcmp(value, "--stdin") == 0) {
            input = true;
        } else if (strcmp(value, "--end") == 0) {
            end = true;
        } else if (line == NULL) {
            line = value;
        } else {
            return alr_program_usage(usage);
        }
    }
    if ((line != NULL && input) || (line == NULL && !input && !end)) {
        return alr_program_usage(usage);
    }
    if (line != NULL) {
        const int length = snprintf((char *)exchange.input_data, sizeof exchange.input_data, "%s\n", line);
        if (length < 0 || (size_t)length >= sizeof exchange.input_data) {
            return alr_program_error("The line is too long. Send it with --stdin.");
        }
        exchange.input_size = (size_t)length;
    }
    if (!connect_broker()) {
        return ALR_EXIT_ERROR;
    }
    exchange.input = input ? alr_io_open_stdin() : NULL;
    if (input && exchange.input == NULL) {
        return alr_program_error("The standard input cannot be read.");
    }
    content[FLAGS_AT] = end ? ALR_JOB_SEND_CLOSE : 0;
    return request(ALR_OPERATION_JOB_SEND, arguments->values[0], content, FLAGS_AT + 1) == NULL ? ALR_EXIT_ERROR
                                                                                              : EXIT_SUCCESS;
}

static int stop_job(const struct alr_arguments *arguments, uint8_t *content)
{
    if (arguments->count != FIRST_OPTION) {
        return alr_program_usage(usage);
    }
    if (request(ALR_OPERATION_JOB_STOP, arguments->values[0], content, SECOND_AT) == NULL) {
        return ALR_EXIT_ERROR;
    }
    char state[ALR_MAX_ADDRESS_BYTES];
    describe(&exchange.record, state, sizeof state);
    (void)fprintf(stderr, "note: Job %" PRIu64 " %s.\n", exchange.record.number, state);
    return EXIT_SUCCESS;
}

struct job_command {
    const char *name;
    int (*run)(const struct alr_arguments *arguments, uint8_t *content);
};

static const struct job_command job_commands[] = {
    {"read", read_job},
    {"wait", wait_for_job},
    {"send", send_to_job},
    {"stop", stop_job},
};

/* The first bytes of the content are the number of the Job. */
static int run_with_number(const char *name, const struct alr_arguments *arguments)
{
    uint8_t content[ARGUMENT_BYTES] = {0};
    uint32_t number = 0;
    if (arguments->count < FIRST_OPTION || !alr_parse_number(arguments->values[1], 1, UINT32_MAX, &number)) {
        return alr_program_usage(usage);
    }
    alr_put_u32(content, number);
    for (size_t i = 0; i < sizeof job_commands / sizeof job_commands[0]; i++) {
        if (strcmp(name, job_commands[i].name) == 0) {
            return job_commands[i].run(arguments, content);
        }
    }
    return alr_program_usage(usage);
}

int alr_command_job(const struct alr_arguments *arguments)
{
    if (arguments->count < 2 || arguments->values[1][0] == '\0') {
        return alr_program_usage(usage);
    }
    const char *name = arguments->values[0];
    const struct alr_arguments own = {.count = arguments->count - 1, .values = arguments->values + 1};
    const int code = strcmp(name, "start") == 0  ? start_job(&own)
                     : strcmp(name, "list") == 0 ? list_jobs(&own)
                                                 : run_with_number(name, &own);
    alr_client_close();
    return code;
}
