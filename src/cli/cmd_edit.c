#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/bytes.h"
#include "common/program.h"
#include "platform/disk.h"

enum { FIXED_BYTES = 2, FLAG_ALL = 1, OLD_CHANNEL = 1, NEW_CHANNEL = 2, ANSWER_BYTES = 128, ERROR_BYTES = 512 };

/* A text from an argument or from a file on this PC. */
struct source {
    const char *text;
    const char *file;
    const uint8_t *data;
    size_t size;
};

struct options {
    const char *version;
    struct source old_text;
    struct source new_text;
    bool all;
};

static bool set_once(const char **place, const char *value)
{
    const bool first = *place == NULL;
    *place = value;
    return first;
}

static bool read_options(const struct alr_arguments *arguments, struct options *options)
{
    *options = (struct options){0};
    for (int i = 2; i < arguments->count; i++) {
        const char *name = arguments->values[i];
        if (strcmp(name, "--all") == 0) {
            options->all = true;
            continue;
        }
        if (alr_client_root_option(name)) {
            continue;
        }
        const char **place = NULL;
        if (strcmp(name, "--version") == 0) {
            place = &options->version;
        } else if (strcmp(name, "--old") == 0) {
            place = &options->old_text.text;
        } else if (strcmp(name, "--old-file") == 0) {
            place = &options->old_text.file;
        } else if (strcmp(name, "--new") == 0) {
            place = &options->new_text.text;
        } else if (strcmp(name, "--new-file") == 0) {
            place = &options->new_text.file;
        }
        i++;
        if (place == NULL || i >= arguments->count || !set_once(place, arguments->values[i])) {
            return false;
        }
    }
    return (options->old_text.text == NULL) != (options->old_text.file == NULL) &&
           (options->new_text.text == NULL) != (options->new_text.file == NULL);
}

static int too_large(void)
{
    return alr_program_error("The old text and the new text are together larger than 128 KB.");
}

/* Finds the bytes of the text. A file goes into <memory>. Returns the exit code. */
static int load(struct source *source, uint8_t *memory, size_t space)
{
    if (source->text != NULL) {
        source->data = (const uint8_t *)source->text;
        source->size = strlen(source->text);
        return source->size <= space ? EXIT_SUCCESS : too_large();
    }
    struct alr_disk_file file;
    size_t done = 0;
    enum alr_disk_status status = alr_disk_open(source->file, &file);
    source->data = memory;
    if (status == ALR_DISK_OK && file.stamp.size > space) {
        alr_disk_close(&file);
        return too_large();
    }
    while (status == ALR_DISK_OK && source->size < space) {
        status = alr_disk_read(&file, memory + source->size, space - source->size, &done);
        source->size += done;
        if (done == 0) {
            break;
        }
    }
    alr_disk_close(&file);
    if (status != ALR_DISK_OK) {
        char text[ERROR_BYTES];
        /* A path that is too long is cut. */
        (void)snprintf(text, sizeof text, "%s This is a file on this PC: %s", alr_disk_text(status), source->file);
        return alr_program_error(text);
    }
    return EXIT_SUCCESS;
}

/* Sends the next block of the two texts. Returns true if something moved. */
static bool send_texts(struct alr_stream *stream, const struct options *options, size_t *sent, bool *ended)
{
    const size_t old_size = options->old_text.size;
    size_t done = 0;
    if (*sent < old_size) {
        done = alr_stream_send(stream, OLD_CHANNEL, options->old_text.data + *sent, old_size - *sent);
    } else if (*sent < old_size + options->new_text.size) {
        const size_t position = *sent - old_size;
        done = alr_stream_send(stream, NEW_CHANNEL, options->new_text.data + position,
                               options->new_text.size - position);
    } else if (!*ended) {
        *ended = alr_stream_end(stream);
        return *ended;
    }
    *sent += done;
    return done > 0;
}

static struct alr_stream *open_stream(const char *target, const char *path, const struct options *options)
{
    uint8_t arguments[FIXED_BYTES + ALR_FILE_VERSION_CHARS + ALR_MAX_FILE_PATH_BYTES];
    const size_t version = options->version == NULL ? 0 : strlen(options->version);
    const size_t length = strlen(path);
    if (version != 0 && version != ALR_FILE_VERSION_CHARS) {
        (void)alr_program_error("The version of the file is not correct."); /* The caller gives the exit code. */
        return NULL;
    }
    if (length >= ALR_MAX_FILE_PATH_BYTES) {
        (void)alr_program_error("The path is too long."); /* The caller gives the exit code. */
        return NULL;
    }
    arguments[0] = options->all ? FLAG_ALL : 0;
    arguments[1] = (uint8_t)version;
    alr_copy(arguments + FIXED_BYTES, options->version, version);
    alr_copy(arguments + FIXED_BYTES + version, path, length);
    return alr_client_request(ALR_OPERATION_EDIT, target, arguments, FIXED_BYTES + version + length);
}

static int edit_file(const char *target, const char *path, const struct options *options)
{
    size_t sent = 0;
    bool ended = false;
    struct alr_stream *stream = open_stream(target, path, options);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        if (!alr_client_turn(send_texts(stream, options, &sent, &ended))) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    if (result->status != ALR_STATUS_OK) {
        return alr_client_report(result);
    }
    char text[ANSWER_BYTES];
    /* A text that is too long is cut. */
    (void)snprintf(text, sizeof text, "replaced %" PRIu32 ", version %.*s\n", result->code,
                   (int)ALR_FILE_VERSION_CHARS, result->text);
    alr_output_data_number("replacements", result->code);
    alr_output_data_text("version", result->text);
    return alr_output_text(text);
}

int alr_command_edit(const struct alr_arguments *arguments)
{
    static uint8_t memory[ALR_MAX_EDIT_TEXT_BYTES];
    struct options options;
    if (arguments->count < 2 || arguments->values[0][0] == '\0' || !read_options(arguments, &options)) {
        return ALR_EXIT_USAGE;
    }
    int code = load(&options.old_text, memory, sizeof memory);
    if (code == EXIT_SUCCESS) {
        /* The memory after the old text. A text from an argument does not use it, but the limit is the same. */
        code = load(&options.new_text, memory + options.old_text.size, sizeof memory - options.old_text.size);
    }
    if (code == EXIT_SUCCESS) {
        code = alr_client_open() ? edit_file(arguments->values[0], arguments->values[1], &options) : ALR_EXIT_ERROR;
        alr_client_close();
    }
    return code;
}
