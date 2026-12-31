#include <string.h>

#include "common/bytes.h"
#include "platform/disk.h"
#include "platform/files.h"
#include "platform/memory.h"
#include "target/operations_list.h"
#include "target/text.h"
#include "target/version.h"

/* Sends a range of lines as UTF-8.
 * Arguments: first line (4 bytes), last line (4 bytes, 0 = the end of the file), path.
 * Result: the text is the version of the file, and the code is its number of lines. A file that is too
 * large for an edit has no version and no number of lines. */

enum { RANGE_BYTES = 8 };

struct reading {
    struct alr_version version;
    uint64_t line;  /* The line of the next character. The first one is 1. */
    uint64_t bytes; /* From the file. */
    size_t start;   /* The part of <text> that must go out. */
    size_t end;
    struct alr_decoder decoder;
    struct alr_disk_file file;
    uint32_t first;
    uint32_t last;
    bool line_is_open; /* The last line has no line end. */
    bool large;
    bool finished;
    uint8_t text[ALR_DECODED_BYTES(ALR_BLOCK_BYTES)];
};

static struct reading *readings; /* ALR_MAX_REQUESTS entries. */

bool alr_read_open(void)
{
    readings = alr_start_memory(ALR_MAX_REQUESTS, sizeof *readings);
    return readings != NULL;
}

bool alr_request_path(struct alr_request *request, const uint8_t *data, size_t size,
                      char path[ALR_MAX_FILE_PATH_BYTES])
{
    if (size == 0 || size >= ALR_MAX_FILE_PATH_BYTES || memchr(data, '\0', size) != NULL) {
        alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0, alr_disk_text(ALR_DISK_BAD_PATH));
        return false;
    }
    alr_copy(path, data, size);
    path[size] = '\0';
    if (!alr_path_absolute(path)) {
        alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0, "The path of the file must be a full path.");
        return false;
    }
    return true;
}

bool alr_read_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    char path[ALR_MAX_FILE_PATH_BYTES];
    struct reading *reading = &readings[request->slot];
    if (size < RANGE_BYTES) {
        return false;
    }
    const uint32_t first = alr_get_u32(arguments);
    const uint32_t last = alr_get_u32(arguments + 4);
    if (first == 0 || (last != 0 && last < first) ||
        !alr_request_path(request, arguments + RANGE_BYTES, size - RANGE_BYTES, path)) {
        return false;
    }
    const enum alr_disk_status status = alr_disk_open(path, &reading->file);
    if (status != ALR_DISK_OK) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_disk_text(status));
        return false;
    }
    reading->decoder = (struct alr_decoder){0};
    reading->first = first;
    reading->last = last == 0 ? UINT32_MAX : last;
    reading->line = 1;
    reading->bytes = 0;
    reading->line_is_open = false;
    reading->large = reading->file.stamp.size > ALR_MAX_EDIT_FILE_BYTES;
    reading->finished = false;
    reading->start = 0;
    reading->end = 0;
    if (!alr_version_start(&reading->version)) {
        alr_read_stop(request);
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The version of the file cannot be calculated.");
        return false;
    }
    return true;
}

/* Finds the part of the text that is in the range. The lines of the range are always together. */
static void select_lines(struct reading *reading, size_t size)
{
    size_t position = 0;
    reading->start = size;
    reading->end = size;
    while (position < size) {
        if (reading->line >= reading->first && reading->start == size) {
            reading->start = position;
        }
        if (reading->line > reading->last) {
            reading->end = position < reading->end ? position : reading->end;
        }
        const uint8_t *line_end = memchr(reading->text + position, '\n', size - position);
        reading->line_is_open = line_end == NULL;
        position = line_end == NULL ? size : (size_t)(line_end - reading->text) + 1;
        reading->line += line_end == NULL ? 0 : 1;
    }
    if (reading->start > reading->end) {
        reading->start = reading->end;
    }
}

static void finish(struct alr_request *request, struct reading *reading)
{
    char version[ALR_FILE_VERSION_CHARS + 1] = "";
    if (reading->large) {
        alr_request_finish(request, ALR_STATUS_OK, 0, "");
    } else if (alr_version_text(&reading->version, version)) {
        const uint64_t lines = reading->line - (reading->line_is_open ? 0 : 1);
        alr_request_finish(request, ALR_STATUS_OK, (uint32_t)lines, version);
    } else {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The version of the file cannot be calculated.");
    }
}

static void read_block(struct alr_request *request, struct reading *reading)
{
    uint8_t block[ALR_BLOCK_BYTES];
    size_t used = 0;
    size_t done = 1;
    enum alr_disk_status status = ALR_DISK_OK;
    while (status == ALR_DISK_OK && done > 0 && used < sizeof block) {
        status = alr_disk_read(&reading->file, block + used, sizeof block - used, &done);
        used += done;
    }
    if (status != ALR_DISK_OK) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_disk_text(status));
        return;
    }
    reading->bytes += used;
    reading->large = reading->large || reading->bytes > ALR_MAX_EDIT_FILE_BYTES;
    if (!reading->large && !alr_version_add(&reading->version, block, used)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The version of the file cannot be calculated.");
        return;
    }
    select_lines(reading, alr_text_decode(&reading->decoder, block, used, done == 0, reading->text));
    /* The version needs the full file. */
    reading->finished = done == 0 || (reading->large && reading->line > reading->last);
}

bool alr_read_step(struct alr_request *request)
{
    struct reading *reading = &readings[request->slot];
    if (reading->start < reading->end) {
        const size_t sent = alr_stream_send(request->stream, 0, reading->text + reading->start,
                                            reading->end - reading->start);
        reading->start += sent;
        return sent > 0;
    }
    if (reading->finished) {
        finish(request, reading);
    } else {
        read_block(request, reading);
    }
    return true;
}

void alr_read_stop(struct alr_request *request)
{
    struct reading *reading = &readings[request->slot];
    alr_disk_close(&reading->file);
    alr_version_stop(&reading->version);
}
