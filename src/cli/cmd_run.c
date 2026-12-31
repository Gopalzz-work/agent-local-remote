#include <assert.h>
#include <inttypes.h>
#include <stdio.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "cli/run_arguments.h"
#include "common/fields.h"
#include "common/job.h"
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
    "  --env <NAME=VALUE>  an environment variable. It can occur many times. Other accounts of the Target\n"
    "                      cannot read it, but they can possibly read the command and its arguments\n"
    "  --root              run as root, and not as the person who did the setup (only Linux)\n"
    "  --stdin             send the standard input of alr. Without it, the input is empty\n"
    "  --limit <seconds>   the time until the command becomes a Job. The default is 120\n"
    "\n"
    "A command that runs longer than its limit is not stopped. It becomes a Job, and alr ends with an\n"
    "error that has the number of the Job and the command that reads the next output. See \"alr job\".\n"
    "If it cannot become one now, because 32 Jobs run or its input continues, a note on stderr says it.\n"
    "\n"
    "The exit code is the exit code of the command. 255 is an error of alr. If the command itself\n"
    "returns 255 or a larger number, the last line on stderr starts with\n"
    "\"note: The command returned\". Options for all commands, such as --json, go before \"run\".";

/* Space for the command that reads the next output. */
enum { NEXT_BYTES = 128, NOTE_BYTES = 320 };

/* The transfer between the remote command and this program. */
struct transfer {
    struct alr_stream *stream;
    struct alr_io *input; /* NULL: no more input. */
    bool end_sent;
    bool output_failed;
    bool line_open; /* The last output did not end with a line end. */
    bool has_position;
    uint64_t position; /* In the output of the Job, if the command became one. */
    size_t size; /* Input that waits for the network. */
    uint8_t data[ALR_BLOCK_BYTES];
};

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

static void print(struct transfer *transfer, enum alr_output_channel channel, const uint8_t *data, size_t size)
{
    transfer->output_failed = !alr_output_write(channel, data, size) || transfer->output_failed;
    transfer->line_open = data[size - 1] != '\n';
}

/* The person or the agent must know that a lost connection stops the command. */
static void print_refusal(struct transfer *transfer, uint64_t reason)
{
    char text[NOTE_BYTES];
    const bool input = reason == ALR_JOB_HAS_INPUT;
    const int length = snprintf(
        text, sizeof text,
        "%snote: The command runs longer than its limit, but it cannot become a Job, because %s. It stops if alr or the "
        "connection stops. It becomes a Job when %s.\n",
        transfer->line_open ? "\n" : "", input ? "its input continues" : "too many Jobs run on the Target",
        input ? "its input ends or stops for 5 s" : "another Job ends");
    assert(length > 0 && (size_t)length < sizeof text);
    print(transfer, ALR_OUTPUT_STDERR, (const uint8_t *)text, (size_t)length);
}

/* The record comes if the command became a Job, or if it cannot become one. */
static void read_record(struct transfer *transfer, const struct alr_chunk *chunk)
{
    struct alr_field field;
    size_t at = 0;
    while (alr_fields_next(chunk->data, chunk->size, &at, &field)) {
        if (field.tag == ALR_JOB_POSITION) {
            transfer->position = alr_field_number(&field);
            transfer->has_position = true;
        } else if (field.tag == ALR_JOB_NOT_POSSIBLE) {
            print_refusal(transfer, alr_field_number(&field));
        }
    }
}

static bool print_output(struct transfer *transfer)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(transfer->stream, &chunk)) {
        return false;
    }
    if (chunk.channel == ALR_JOB_RECORD) {
        read_record(transfer, &chunk);
        alr_stream_consume(transfer->stream, chunk.size);
        return true;
    }
    const enum alr_output_channel channel =
        chunk.channel == ALR_RUN_STDERR ? ALR_OUTPUT_STDERR : ALR_OUTPUT_STDOUT;
    print(transfer, channel, chunk.data, chunk.size);
    alr_stream_consume(transfer->stream, chunk.size);
    return true;
}

/* It is an error, because the command did not end: it has no exit code. */
static int report_job(const char *target, const struct alr_result *result, const struct transfer *transfer)
{
    char text[ALR_MAX_RESULT_TEXT_BYTES + ALR_MAX_ADDRESS_BYTES + NEXT_BYTES];
    alr_output_data_number("job", result->code);
    alr_output_data_text("state", "runs");
    if (!transfer->has_position) {
        return alr_client_report(result);
    }
    alr_output_data_number("position", transfer->position);
    /* A text that is too long is cut. */
    (void)snprintf(text, sizeof text, "%s Continue with: alr job read %s %" PRIu32 " --from %" PRIu64 " --follow",
                   result->text, target, result->code, transfer->position);
    return alr_program_error(text);
}

static int run(const char *target, const struct alr_run_fields *fields, bool input)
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
            return alr_client_report_lost();
        }
        result = alr_stream_result(transfer.stream);
    }
    if (result->status == ALR_STATUS_BECAME_JOB) {
        return report_job(target, result, &transfer);
    }
    return result->status == ALR_STATUS_OK ? alr_output_remote_code(result->code) : alr_client_report(result);
}

int alr_command_run(const struct alr_arguments *arguments)
{
    static struct alr_run_fields fields;
    bool input = false;
    if (!alr_run_arguments(arguments, &fields, &input)) {
        return alr_program_usage(usage);
    }
    char name[ALR_MAX_ADDRESS_BYTES];
    if (alr_platform_computer_name(name, sizeof name)) {
        alr_run_put(&fields, ALR_RUN_CONTROLLER, name); /* For the list of the Jobs. */
    }
    if (fields.full) {
        return alr_program_error("The command is too long. Send a long script with --stdin.");
    }
    const int code = alr_client_open() ? run(arguments->values[0], &fields, input) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}
