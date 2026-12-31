#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "common/bytes.h"
#include "common/program.h"
#include "common/run.h"
#include "platform/io.h"

static const char usage[] =
    "alr run <target> [<options>] <command>\n"
    "       alr run <target> [<options>] --exec <program> [<argument>...]\n"
    "\n"
    "<command> is one argument: the text for the shell. The default shell is PowerShell on\n"
    "Windows and bash on Linux (sh if there is no bash). --exec uses no shell, and the program gets\n"
    "each argument with no change. --exec must be the last option.\n"
    "\n"
    "  --shell <shell>     another shell: a name or a path, for example cmd, pwsh or sh\n"
    "  --cwd <folder>      the working folder. The default is the home folder\n"
    "  --env <NAME=VALUE>  an environment variable. It can occur many times\n"
    "  --root              run as root, and not as the person who did the setup (only Linux)\n"
    "  --stdin             send the standard input of alr. Without it, the input is empty\n"
    "\n"
    "The exit code is the exit code of the command. 255 is an error of alr. If the command itself\n"
    "returns 255 or a larger number, the last line on stderr starts with\n"
    "\"note: The command returned\".";

/* The options for the Target Tool, in the format of common/run.h. */
struct fields {
    size_t used;
    bool full;
    uint8_t data[ALR_BLOCK_BYTES];
};

/* The transfer between the remote command and this program. */
struct transfer {
    struct alr_stream *stream;
    struct alr_io *input; /* NULL: no more input. */
    bool end_sent;
    bool output_failed;
    bool line_open; /* The last output did not end with a line end. */
    size_t size;    /* Input that waits for the network. */
    uint8_t data[ALR_BLOCK_BYTES];
};

static void put_field(struct fields *fields, enum alr_run_tag tag, const char *value)
{
    const size_t length = strlen(value);
    if (length > UINT16_MAX || ALR_RUN_FIELD_BYTES + length > sizeof fields->data - fields->used) {
        fields->full = true;
        return;
    }
    uint8_t *at = fields->data + fields->used;
    at[0] = (uint8_t)tag;
    alr_put_u16(at + 1, (uint16_t)length);
    alr_copy(at + ALR_RUN_FIELD_BYTES, value, length);
    fields->used += ALR_RUN_FIELD_BYTES + length;
}

/* An option with a value. Returns false for an unknown name or a wrong value. */
static bool put_option(struct fields *fields, const char *name, const char *value)
{
    const char *equals = strchr(value, '=');
    if (value[0] == '\0') {
        return false;
    }
    if (strcmp(name, "--shell") == 0) {
        put_field(fields, ALR_RUN_SHELL, value);
        return true;
    }
    if (strcmp(name, "--cwd") == 0) {
        put_field(fields, ALR_RUN_FOLDER, value);
        return true;
    }
    if (strcmp(name, "--env") == 0 && equals != NULL && equals != value) {
        put_field(fields, ALR_RUN_ENVIRONMENT, value);
        return true;
    }
    return false;
}

static bool read_arguments(const struct alr_arguments *arguments, struct fields *fields, bool *input)
{
    const char *const *values = arguments->values;
    int i = 1;
    bool shell = false;
    while (i < arguments->count && strncmp(values[i], "--", 2) == 0 && strcmp(values[i], "--exec") != 0) {
        if (strcmp(values[i], "--stdin") == 0) {
            *input = true;
            i++;
            continue;
        }
        if (strcmp(values[i], "--root") == 0) {
            put_field(fields, ALR_RUN_ROOT, "");
            i++;
            continue;
        }
        if (i + 1 >= arguments->count || !put_option(fields, values[i], values[i + 1])) {
            return false;
        }
        shell = shell || strcmp(values[i], "--shell") == 0;
        i += 2;
    }
    if (arguments->count < 2 || values[0][0] == '\0' || i >= arguments->count) {
        return false;
    }
    if (strcmp(values[i], "--exec") != 0) {
        put_field(fields, ALR_RUN_COMMAND, values[i]);
        return i + 1 == arguments->count;
    }
    for (int j = i + 1; j < arguments->count; j++) {
        put_field(fields, ALR_RUN_ARGUMENT, values[j]);
    }
    return !shell && i + 1 < arguments->count && values[i + 1][0] != '\0';
}

static bool send_input(struct transfer *transfer)
{
    if (transfer->size == 0 && transfer->input != NULL) {
        const enum alr_io_status status =
            alr_io_read(transfer->input, transfer->data, sizeof transfer->data, &transfer->size);
        if (status == ALR_IO_CLOSED) {
            alr_io_close(transfer->input);
            transfer->input = NULL;
        }
    }
    if (transfer->size > 0) {
        const bool sent = alr_stream_send(transfer->stream, ALR_RUN_STDIN, transfer->data, transfer->size) > 0;
        transfer->size = sent ? 0 : transfer->size;
        return sent;
    }
    if (transfer->input == NULL && !transfer->end_sent) {
        transfer->end_sent = alr_stream_end(transfer->stream);
        return transfer->end_sent;
    }
    return false;
}

static bool print_output(struct transfer *transfer)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(transfer->stream, &chunk)) {
        return false;
    }
    FILE *file = chunk.channel == ALR_RUN_STDERR ? stderr : stdout;
    transfer->output_failed = fwrite(chunk.data, 1, chunk.size, file) != chunk.size || fflush(file) != 0;
    transfer->line_open = chunk.data[chunk.size - 1] != '\n';
    alr_stream_consume(transfer->stream, chunk.size);
    return true;
}

/* A message of alr after the output of the command must be on its own line. */
static void start_line(const struct transfer *transfer)
{
    if (transfer->line_open) {
        (void)fputc('\n', stderr); /* The exit code reports the error, also when stderr is closed. */
    }
}

static int finish(const struct transfer *transfer, const struct alr_result *result)
{
    if (result->status != ALR_STATUS_OK) {
        start_line(transfer);
        return alr_client_report(result);
    }
    /* Some systems and shells keep only the lowest 8 bits. Then a larger code can look like an error of
     * alr, or like a success. */
    if (result->code >= ALR_EXIT_ERROR) {
        start_line(transfer);
        (void)fprintf(stderr, "note: The command returned exit code %" PRIu32 " (0x%" PRIX32 ").\n",
                      result->code, result->code); /* A closed stderr changes nothing. */
    }
    return (int)result->code;
}

static int run(const char *target, const struct fields *fields, bool input)
{
    static struct transfer transfer;
    if (input) {
        transfer.input = alr_io_open_stdin();
        if (transfer.input == NULL) {
            return alr_program_error("The standard input cannot be read.");
        }
    }
    transfer.stream = alr_client_request(ALR_OPERATION_RUN, target, fields->data, fields->used);
    if (transfer.stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = alr_stream_result(transfer.stream);
    while (result == NULL) {
        const bool sent = send_input(&transfer);
        const bool received = print_output(&transfer);
        if (transfer.output_failed) {
            return alr_program_error("The output of the command cannot be written.");
        }
        if (!alr_client_turn(sent || received)) {
            start_line(&transfer);
            return alr_client_report_lost();
        }
        result = alr_stream_result(transfer.stream);
    }
    return finish(&transfer, result);
}

int alr_command_run(const struct alr_arguments *arguments)
{
    static struct fields fields;
    bool input = false;
    if (!read_arguments(arguments, &fields, &input)) {
        return alr_program_usage(usage);
    }
    if (fields.full) {
        return alr_program_error("The command is too long. Send a long script with --stdin.");
    }
    const int code = alr_client_open() ? run(arguments->values[0], &fields, input) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}
