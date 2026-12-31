#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "cli/run_arguments.h"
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
    "\"note: The command returned\". Options for all commands, such as --json, go before \"run\".";

/* The transfer between the remote command and this program. */
struct transfer {
    struct alr_stream *stream;
    struct alr_io *input; /* NULL: no more input. */
    bool end_sent;
    bool output_failed;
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

static bool print_output(struct transfer *transfer)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(transfer->stream, &chunk)) {
        return false;
    }
    const enum alr_output_channel channel =
        chunk.channel == ALR_RUN_STDERR ? ALR_OUTPUT_STDERR : ALR_OUTPUT_STDOUT;
    transfer->output_failed = !alr_output_write(channel, chunk.data, chunk.size);
    alr_stream_consume(transfer->stream, chunk.size);
    return true;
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
    return result->status == ALR_STATUS_OK ? alr_output_remote_code(result->code) : alr_client_report(result);
}

int alr_command_run(const struct alr_arguments *arguments)
{
    static struct alr_run_fields fields;
    bool input = false;
    if (!alr_run_arguments(arguments, &fields, &input)) {
        return alr_program_usage(usage);
    }
    if (fields.full) {
        return alr_program_error("The command is too long. Send a long script with --stdin.");
    }
    const int code = alr_client_open() ? run(arguments->values[0], &fields, input) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}
