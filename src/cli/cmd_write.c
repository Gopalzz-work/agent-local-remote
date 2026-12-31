#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "common/program.h"
#include "platform/disk.h"

/* The content on its way to the Target. */
struct content {
    struct alr_disk_file input;
    uint64_t bytes;
    size_t waiting; /* The part of <block> that did not go out. */
    bool ended;     /* The input. */
    bool sent;      /* The end of the content. */
    uint8_t block[ALR_BLOCK_BYTES];
};

/* False after an error of the input. Then no END goes out, so the old file stays. */
static bool send_content(struct alr_stream *stream, struct content *content, bool *moved)
{
    *moved = false;
    if (content->waiting == 0 && !content->ended) {
        if (alr_disk_read(&content->input, content->block, sizeof content->block, &content->waiting) != ALR_DISK_OK) {
            return false;
        }
        content->ended = content->waiting == 0;
        content->bytes += content->waiting;
    }
    if (content->waiting > 0) {
        /* The stream takes the full block or nothing. */
        *moved = alr_stream_send(stream, 0, content->block, content->waiting) > 0;
        content->waiting = *moved ? 0 : content->waiting;
    } else if (!content->sent) {
        content->sent = alr_stream_end(stream);
        *moved = content->sent;
    }
    return true;
}

static int write_file(const char *target, const char *path)
{
    static struct content content;
    if (alr_disk_open_input(&content.input) != ALR_DISK_OK) {
        return alr_program_error("There is no standard input.");
    }
    struct alr_stream *stream =
        alr_client_request(ALR_OPERATION_WRITE, target, (const uint8_t *)path, strlen(path));
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        bool moved = false;
        if (!send_content(stream, &content, &moved)) {
            return alr_program_error("The standard input cannot be read.");
        }
        if (!alr_client_turn(moved)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    if (result->status != ALR_STATUS_OK) {
        return alr_client_report(result);
    }
    const int printed = printf("wrote %" PRIu64 " bytes, version %s\n", content.bytes, result->text);
    return printed > 0 && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}

int alr_command_write(const struct alr_arguments *arguments)
{
    if (arguments->count != 2 || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const int code = alr_client_open() ? write_file(arguments->values[0], arguments->values[1]) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}
