#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/bytes.h"
#include "common/program.h"

enum { RANGE_BYTES = 8, NOTE_BYTES = 128 };

struct range {
    uint32_t first;
    uint32_t last; /* 0: the end of the file. */
};

/* Reads "5", "5-9" or "5-". */
static bool parse_range(const char *text, struct range *range)
{
    char first[ALR_MAX_ADDRESS_BYTES];
    const char *dash = strchr(text, '-');
    if (dash == NULL) {
        const bool correct = alr_parse_number(text, 1, UINT32_MAX - 1, &range->first);
        range->last = range->first;
        return correct;
    }
    const size_t length = (size_t)(dash - text);
    if (length >= sizeof first) {
        return false;
    }
    alr_copy(first, text, length);
    first[length] = '\0';
    range->last = 0;
    return alr_parse_number(first, 1, UINT32_MAX - 1, &range->first) &&
           (dash[1] == '\0' || alr_parse_number(dash + 1, range->first, UINT32_MAX - 1, &range->last));
}

/* Prints the data that is here. */
static bool print_data(struct alr_stream *stream, bool *written)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(stream, &chunk)) {
        return false;
    }
    *written = alr_output_write(ALR_OUTPUT_STDOUT, chunk.data, chunk.size);
    alr_stream_consume(stream, chunk.size);
    return true;
}

/* stdout has only the text of the file, so the version goes to stderr. */
static int print_version(const struct alr_result *result)
{
    char note[NOTE_BYTES];
    if (result->text[0] == '\0') {
        /* A text that is too long is cut. */
        (void)snprintf(note, sizeof note, "no version: the file is larger than 16 MB, so alr cannot edit it\n");
    } else {
        /* A text that is too long is cut. */
        (void)snprintf(note, sizeof note, "version %.*s, %" PRIu32 " lines\n", (int)ALR_FILE_VERSION_CHARS,
                       result->text, result->code);
        alr_output_data_text("version", result->text);
        alr_output_data_number("lines", result->code);
    }
    return alr_output_write(ALR_OUTPUT_STDERR, (const uint8_t *)note, strlen(note)) ? 0 : ALR_EXIT_ERROR;
}

static int read_file(const char *target, const char *path, const struct range *range)
{
    uint8_t arguments[RANGE_BYTES + ALR_MAX_FILE_PATH_BYTES];
    const size_t length = strlen(path);
    if (length >= ALR_MAX_FILE_PATH_BYTES) {
        return alr_program_error("The path is too long.");
    }
    alr_put_u32(arguments, range->first);
    alr_put_u32(arguments + 4, range->last);
    alr_copy(arguments + RANGE_BYTES, path, length);
    struct alr_stream *stream = alr_client_request(ALR_OPERATION_READ, target, arguments, RANGE_BYTES + length);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    bool written = true;
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL && written) {
        const bool moved = print_data(stream, &written);
        if (!alr_client_turn(moved)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    if (!written) {
        return alr_program_error("The output cannot be written.");
    }
    return result->status == ALR_STATUS_OK ? print_version(result) : alr_client_report(result);
}

int alr_command_read(const struct alr_arguments *arguments)
{
    struct range range = {.first = 1, .last = 0};
    if (arguments->count < 2 || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    for (int i = 2; i < arguments->count; i++) {
        if (alr_client_root_option(arguments->values[i])) {
            continue;
        }
        i++;
        if (i >= arguments->count || strcmp(arguments->values[i - 1], "--lines") != 0 ||
            !parse_range(arguments->values[i], &range)) {
            return ALR_EXIT_USAGE;
        }
    }
    const int code = alr_client_open() ? read_file(arguments->values[0], arguments->values[1], &range) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}
