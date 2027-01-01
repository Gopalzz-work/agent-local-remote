#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/program.h"
#include "copy/copy.h"

enum { ANSWER_BYTES = 192, LINE_BYTES = ALR_MAX_RESULT_TEXT_BYTES + 32 };

/* An error of the files on this PC. */
static int fail_here(const struct alr_copy_report *report)
{
    char text[LINE_BYTES];
    (void)snprintf(text, sizeof text, "%s (on this PC)", report->error); /* It always fits. */
    return alr_program_error(text);
}

static bool print_note(struct alr_copy_report *report)
{
    char text[LINE_BYTES];
    if (!report->has_note) {
        return true;
    }
    report->has_note = false;
    const int length = snprintf(text, sizeof text, "%s\n", report->note);
    return length > 0 && alr_output_write(ALR_OUTPUT_STDERR, (const uint8_t *)text, (size_t)length);
}

static int print_report(const struct alr_copy_report *report)
{
    char text[ANSWER_BYTES];
    alr_output_data_number("files", report->files);
    alr_output_data_number("folders", report->folders);
    alr_output_data_number("bytes", report->bytes);
    alr_output_data_number("skipped", report->skipped);
    int length = snprintf(text, sizeof text, "copied %" PRIu64 " files, %" PRIu64 " folders, %" PRIu64 " bytes",
                          report->files, report->folders, report->bytes);
    if (report->skipped > 0 && length > 0) {
        length += snprintf(text + length, sizeof text - (size_t)length, ", not copied: %" PRIu64, report->skipped);
    }
    if (length > 0) {
        (void)snprintf(text + length, sizeof text - (size_t)length, "\n"); /* It always fits. */
    }
    return alr_output_text(text);
}

static struct alr_stream *request(uint16_t operation, const char *target, const char *path)
{
    return alr_client_request(operation, target, (const uint8_t *)path, strlen(path));
}

/* The caller stops the sender. */
static int push(const char *target, struct alr_sender *sender, const char *destination)
{
    struct alr_stream *stream = request(ALR_OPERATION_PUT, target, destination);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    enum alr_copy_state state = ALR_COPY_MORE;
    bool ended = false;
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        bool moved = false;
        if (state == ALR_COPY_MORE) {
            state = alr_sender_step(sender, stream, &moved);
        } else if (!ended) {
            ended = alr_stream_end(stream);
            moved = ended;
        }
        /* No END goes out, so the Target deletes the file that is not complete. */
        if (state == ALR_COPY_FAILED) {
            return fail_here(&sender->report);
        }
        if (!print_note(&sender->report)) {
            return ALR_EXIT_ERROR;
        }
        if (!alr_client_turn(moved)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    return result->status == ALR_STATUS_OK ? print_report(&sender->report) : alr_client_report(result);
}

/* The caller stops the receiver. */
static int pull(const char *target, const char *source, struct alr_receiver *receiver)
{
    struct alr_stream *stream = request(ALR_OPERATION_GET, target, source);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = NULL;
    while (result == NULL || receiver->commit_end != 0) {
        bool moved = false;
        if (alr_receiver_step(receiver, stream, &moved) == ALR_COPY_FAILED) {
            return fail_here(&receiver->report);
        }
        if (!print_note(&receiver->report)) {
            return ALR_EXIT_ERROR;
        }
        if (!alr_client_turn(moved)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    if (result->status != ALR_STATUS_OK) {
        return alr_client_report(result);
    }
    return receiver->done ? print_report(&receiver->report) : alr_program_error("The copy is not complete.");
}

static bool read_patterns(const struct alr_arguments *arguments, struct alr_copy_patterns *patterns)
{
    for (int i = 3; i < arguments->count; i += 2) {
        if (alr_client_root_option(arguments->values[i])) {
            i--; /* It has no value. */
            continue;
        }
        if (strcmp(arguments->values[i], "--executable") != 0 || i + 1 == arguments->count ||
            arguments->values[i + 1][0] == '\0' || patterns->count == ALR_MAX_EXECUTABLE_PATTERNS) {
            return false;
        }
        patterns->values[patterns->count] = arguments->values[i + 1];
        patterns->count++;
    }
    return true;
}

static bool paths_are_present(const struct alr_arguments *arguments)
{
    return arguments->count >= 3 && arguments->values[0][0] != '\0' && arguments->values[1][0] != '\0' &&
           arguments->values[2][0] != '\0';
}

int alr_command_push(const struct alr_arguments *arguments)
{
    static struct alr_sender sender;
    static struct alr_copy_patterns patterns;
    if (!paths_are_present(arguments) || !read_patterns(arguments, &patterns)) {
        return ALR_EXIT_USAGE;
    }
    int code = ALR_EXIT_ERROR;
    if (!alr_sender_start(&sender, arguments->values[1], &patterns)) {
        code = fail_here(&sender.report);
    } else if (alr_client_open()) {
        code = push(arguments->values[0], &sender, arguments->values[2]);
    }
    alr_sender_stop(&sender);
    alr_client_close();
    return code;
}

int alr_command_pull(const struct alr_arguments *arguments)
{
    static struct alr_receiver receiver;
    if (!paths_are_present(arguments) || !alr_client_only_root(arguments, 3)) {
        return ALR_EXIT_USAGE;
    }
    if (strlen(arguments->values[2]) >= ALR_MAX_FILE_PATH_BYTES) {
        return alr_program_error(alr_disk_text(ALR_DISK_BAD_PATH));
    }
    alr_receiver_start(&receiver, arguments->values[2]);
    const int code =
        alr_client_open() ? pull(arguments->values[0], arguments->values[1], &receiver) : ALR_EXIT_ERROR;
    alr_receiver_stop(&receiver);
    alr_client_close();
    return code;
}
